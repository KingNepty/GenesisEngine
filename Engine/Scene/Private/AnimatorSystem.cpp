/// @file AnimatorSystem.cpp
/// @brief Animator state machine and blend tree evaluation.

#include <Genesis/Scene/AnimatorSystem.h>

#include <Genesis/Core/Log/Log.h>
#include <Genesis/ECS/CommandBuffer.h>
#include <Genesis/ECS/Query.h>
#include <Genesis/Scene/SkeletalAnimationComponent.h>

#include <algorithm>
#include <cmath>
#include <limits>

namespace Genesis::Scene
{

namespace
{
static constexpr auto kLogCategory = Core::Log::Category::Core;

struct EvaluatedState
{
    const AnimationClip* clipA = nullptr;
    const AnimationClip* clipB = nullptr;
    f32                  alpha = 0.0f;
    bool                 manualBlend = false;
    f32                  speedMultiplier = 1.0f;
    bool                 loop = true;
};

[[nodiscard]] static i32 ClampStateIndex(i32 index, i32 count)
{
    if (count <= 0)
    {
        return -1;
    }
    return std::clamp(index, 0, count - 1);
}

[[nodiscard]] static const AnimatorParameter* FindParameter(const AnimatorComponent& animator, const std::string& name)
{
    for (const AnimatorParameter& parameter : animator.parameters)
    {
        if (parameter.name == name)
        {
            return &parameter;
        }
    }
    return nullptr;
}

[[nodiscard]] static AnimatorParameter* FindParameter(AnimatorComponent& animator, const std::string& name)
{
    for (AnimatorParameter& parameter : animator.parameters)
    {
        if (parameter.name == name)
        {
            return &parameter;
        }
    }
    return nullptr;
}

[[nodiscard]] static f32 ResolveNumericParameter(const AnimatorComponent& animator, const std::string& name)
{
    const AnimatorParameter* parameter = FindParameter(animator, name);
    if (parameter == nullptr)
    {
        return 0.0f;
    }

    switch (parameter->type)
    {
        case AnimatorParameterType::Float:
            return parameter->floatValue;
        case AnimatorParameterType::Int:
            return static_cast<f32>(parameter->intValue);
        case AnimatorParameterType::Bool:
        case AnimatorParameterType::Trigger:
            return parameter->boolValue ? 1.0f : 0.0f;
        default:
            return 0.0f;
    }
}

[[nodiscard]] static bool ResolveBoolParameter(const AnimatorComponent& animator, const std::string& name)
{
    const AnimatorParameter* parameter = FindParameter(animator, name);
    if (parameter == nullptr)
    {
        return false;
    }

    switch (parameter->type)
    {
        case AnimatorParameterType::Bool:
            return parameter->boolValue;
        case AnimatorParameterType::Trigger:
            return parameter->triggerArmed;
        case AnimatorParameterType::Float:
            return std::abs(parameter->floatValue) > 1e-4f;
        case AnimatorParameterType::Int:
            return parameter->intValue != 0;
        default:
            return false;
    }
}

[[nodiscard]] static bool EvaluateCondition(const AnimatorComponent& animator, const AnimatorCondition& condition)
{
    const AnimatorParameter* parameter = FindParameter(animator, condition.parameter);
    if (parameter == nullptr)
    {
        return false;
    }

    switch (condition.op)
    {
        case AnimatorConditionOp::Greater:
            return ResolveNumericParameter(animator, condition.parameter) > condition.floatValue;
        case AnimatorConditionOp::Less:
            return ResolveNumericParameter(animator, condition.parameter) < condition.floatValue;
        case AnimatorConditionOp::Equal:
            switch (parameter->type)
            {
                case AnimatorParameterType::Float:
                    return std::abs(parameter->floatValue - condition.floatValue) <= 1e-4f;
                case AnimatorParameterType::Int:
                    return parameter->intValue == condition.intValue;
                case AnimatorParameterType::Bool:
                case AnimatorParameterType::Trigger:
                    return ResolveBoolParameter(animator, condition.parameter) == condition.boolValue;
                default:
                    return false;
            }
        case AnimatorConditionOp::NotEqual:
            switch (parameter->type)
            {
                case AnimatorParameterType::Float:
                    return std::abs(parameter->floatValue - condition.floatValue) > 1e-4f;
                case AnimatorParameterType::Int:
                    return parameter->intValue != condition.intValue;
                case AnimatorParameterType::Bool:
                case AnimatorParameterType::Trigger:
                    return ResolveBoolParameter(animator, condition.parameter) != condition.boolValue;
                default:
                    return false;
            }
        case AnimatorConditionOp::True:
            return ResolveBoolParameter(animator, condition.parameter);
        case AnimatorConditionOp::False:
            return !ResolveBoolParameter(animator, condition.parameter);
        default:
            return false;
    }
}

static void ConsumeTriggerParameters(AnimatorComponent& animator, const AnimatorTransition& transition)
{
    for (const AnimatorCondition& condition : transition.conditions)
    {
        AnimatorParameter* parameter = FindParameter(animator, condition.parameter);
        if (parameter != nullptr && parameter->type == AnimatorParameterType::Trigger)
        {
            parameter->triggerArmed = false;
        }
    }
}

[[nodiscard]] static const AnimationClip* ResolveClipByIndex(const AnimatorComponent& animator, i32 clipIndex)
{
    if (clipIndex < 0 || static_cast<usize>(clipIndex) >= animator.clipLibrary.size())
    {
        return nullptr;
    }

    return animator.clipLibrary[static_cast<usize>(clipIndex)];
}

[[nodiscard]] static i32 ResolveClipIndexByPointer(const AnimatorComponent& animator, const AnimationClip* clip)
{
    if (clip == nullptr)
    {
        return -1;
    }

    for (usize i = 0; i < animator.clipLibrary.size(); ++i)
    {
        if (animator.clipLibrary[i] == clip)
        {
            return static_cast<i32>(i);
        }
    }

    return -1;
}

[[nodiscard]] static i32 DominantClipIndex(i32 clipA, i32 clipB, f32 alpha)
{
    if (clipA < 0)
    {
        return clipB;
    }
    if (clipB < 0)
    {
        return clipA;
    }
    return alpha >= 0.5f ? clipB : clipA;
}

[[nodiscard]] static EvaluatedState EvaluateState(const AnimatorComponent& animator, i32 stateIndex)
{
    EvaluatedState result{};
    const i32 stateCount = static_cast<i32>(animator.stateMachine.states.size());
    if (stateCount <= 0)
    {
        return result;
    }

    const i32 clampedStateIndex = ClampStateIndex(stateIndex, stateCount);
    if (clampedStateIndex < 0)
    {
        return result;
    }

    const AnimatorState& state = animator.stateMachine.states[static_cast<usize>(clampedStateIndex)];
    result.speedMultiplier = std::max(state.speedMultiplier, 0.0f);
    result.loop = state.loop;

    const AnimatorBlendTree& tree = state.blendTree;
    switch (tree.type)
    {
        case AnimatorBlendTreeType::DirectClip:
        {
            result.clipA = ResolveClipByIndex(animator, tree.clipIndex);
            return result;
        }
        case AnimatorBlendTreeType::Blend1D:
        {
            if (tree.points1D.empty())
            {
                return result;
            }

            if (tree.points1D.size() == 1)
            {
                result.clipA = ResolveClipByIndex(animator, tree.points1D[0].clipIndex);
                return result;
            }

            const f32 x = ResolveNumericParameter(animator, tree.parameterX);
            const AnimatorBlendTree1DPoint* lower = &tree.points1D.front();
            const AnimatorBlendTree1DPoint* upper = &tree.points1D.back();

            if (x <= lower->threshold)
            {
                result.clipA = ResolveClipByIndex(animator, lower->clipIndex);
                return result;
            }
            if (x >= upper->threshold)
            {
                result.clipA = ResolveClipByIndex(animator, upper->clipIndex);
                return result;
            }

            for (usize i = 0; i + 1 < tree.points1D.size(); ++i)
            {
                const AnimatorBlendTree1DPoint& a = tree.points1D[i];
                const AnimatorBlendTree1DPoint& b = tree.points1D[i + 1];
                if (x >= a.threshold && x <= b.threshold)
                {
                    lower = &a;
                    upper = &b;
                    break;
                }
            }

            const f32 denom = std::max(upper->threshold - lower->threshold, 1e-6f);
            result.alpha = std::clamp((x - lower->threshold) / denom, 0.0f, 1.0f);
            result.clipA = ResolveClipByIndex(animator, lower->clipIndex);
            result.clipB = ResolveClipByIndex(animator, upper->clipIndex);
            result.manualBlend = (result.clipA != nullptr && result.clipB != nullptr && result.clipA != result.clipB);
            if (!result.manualBlend)
            {
                result.clipA = (result.clipA != nullptr) ? result.clipA : result.clipB;
                result.clipB = nullptr;
                result.alpha = 0.0f;
            }
            return result;
        }
        case AnimatorBlendTreeType::Blend2D:
        {
            if (tree.points2D.empty())
            {
                return result;
            }

            if (tree.points2D.size() == 1)
            {
                result.clipA = ResolveClipByIndex(animator, tree.points2D[0].clipIndex);
                return result;
            }

            const Vec2 sample(ResolveNumericParameter(animator, tree.parameterX),
                              ResolveNumericParameter(animator, tree.parameterY));

            usize nearestA = 0;
            usize nearestB = 1;
            f32 distA = std::numeric_limits<f32>::max();
            f32 distB = std::numeric_limits<f32>::max();

            for (usize i = 0; i < tree.points2D.size(); ++i)
            {
                const f32 d = sample.DistanceSquared(tree.points2D[i].position);
                if (d < distA)
                {
                    distB = distA;
                    nearestB = nearestA;
                    distA = d;
                    nearestA = i;
                }
                else if (d < distB)
                {
                    distB = d;
                    nearestB = i;
                }
            }

            const AnimatorBlendTree2DPoint& a = tree.points2D[nearestA];
            const AnimatorBlendTree2DPoint& b = tree.points2D[nearestB];
            result.clipA = ResolveClipByIndex(animator, a.clipIndex);
            result.clipB = ResolveClipByIndex(animator, b.clipIndex);

            const f32 dA = std::sqrt(std::max(distA, 0.0f));
            const f32 dB = std::sqrt(std::max(distB, 0.0f));
            const f32 denom = std::max(dA + dB, 1e-6f);
            result.alpha = std::clamp(dA / denom, 0.0f, 1.0f);
            result.manualBlend = (result.clipA != nullptr && result.clipB != nullptr && result.clipA != result.clipB);
            if (!result.manualBlend)
            {
                result.clipA = (result.clipA != nullptr) ? result.clipA : result.clipB;
                result.clipB = nullptr;
                result.alpha = 0.0f;
            }
            return result;
        }
        default:
            return result;
    }
}

[[nodiscard]] static f32 ComputeExitNormalizedTime(const AnimationPlayerComponent& player, const EvaluatedState& activeState)
{
    if (player.currentClip == nullptr)
    {
        return 0.0f;
    }

    const f32 duration = std::max(player.currentClip->duration, 0.0f);
    if (duration <= 1e-6f)
    {
        return 0.0f;
    }

    if (activeState.loop)
    {
        const f32 wrapped = std::fmod(std::max(player.currentTime, 0.0f), duration);
        return wrapped / duration;
    }

    return std::clamp(std::max(player.currentTime, 0.0f) / duration, 0.0f, 1.0f);
}

} // namespace

AnimatorSystem::AnimatorSystem()
{
    SetName("AnimatorSystem");

    DeclareWrite<AnimatorComponent>();
    DeclareWrite<AnimationPlayerComponent>();
}

void AnimatorSystem::Initialize()
{
    GEN_LOG_INFO(kLogCategory, "[AnimatorSystem] Initialized");
}

void AnimatorSystem::Shutdown()
{
    GEN_LOG_INFO(kLogCategory, "[AnimatorSystem] Shutdown");
}

void AnimatorSystem::Update(
    f32 deltaTime,
    ECS::Registry& registry,
    [[maybe_unused]] ECS::CommandBuffer& commandBuffer)
{
    ECS::Query<
        ECS::Write<AnimatorComponent>,
        ECS::Write<AnimationPlayerComponent>> query(registry);

    query.ForEach([deltaTime](AnimatorComponent& animator, AnimationPlayerComponent& player)
    {
        if (animator.stateMachine.states.empty())
        {
            animator.initialized = false;
            return;
        }

        if (!animator.initialized)
        {
            animator.currentStateIndex = ClampStateIndex(
                animator.stateMachine.defaultStateIndex,
                static_cast<i32>(animator.stateMachine.states.size()));
            if (animator.currentStateIndex < 0)
            {
                animator.currentStateIndex = 0;
            }

            animator.stateTime = 0.0f;
            animator.transitioning = false;
            animator.transitionTime = 0.0f;
            animator.transitionDuration = 0.0f;
            animator.sourceStateIndex = animator.currentStateIndex;
            animator.targetStateIndex = animator.currentStateIndex;
            animator.initialized = true;
        }

        const i32 stateCount = static_cast<i32>(animator.stateMachine.states.size());
        animator.currentStateIndex = ClampStateIndex(animator.currentStateIndex, stateCount);
        if (animator.currentStateIndex < 0)
        {
            return;
        }

        const EvaluatedState activeState = EvaluateState(animator, animator.currentStateIndex);

        if (!animator.transitioning)
        {
            for (const AnimatorTransition& transition : animator.stateMachine.transitions)
            {
                if (transition.fromStateIndex != -1 && transition.fromStateIndex != animator.currentStateIndex)
                {
                    continue;
                }

                const i32 toIndex = ClampStateIndex(transition.toStateIndex, stateCount);
                if (toIndex < 0)
                {
                    continue;
                }

                if (transition.hasExitTime)
                {
                    const f32 normalizedTime = ComputeExitNormalizedTime(player, activeState);
                    if (normalizedTime < std::clamp(transition.exitTime, 0.0f, 1.0f))
                    {
                        continue;
                    }
                }

                bool conditionsPassed = true;
                for (const AnimatorCondition& condition : transition.conditions)
                {
                    if (!EvaluateCondition(animator, condition))
                    {
                        conditionsPassed = false;
                        break;
                    }
                }

                if (!conditionsPassed)
                {
                    continue;
                }

                if (transition.duration <= 0.0f)
                {
                    animator.currentStateIndex = toIndex;
                    animator.stateTime = 0.0f;
                    animator.transitioning = false;
                    animator.transitionTime = 0.0f;
                    animator.transitionDuration = 0.0f;
                    animator.sourceStateIndex = animator.currentStateIndex;
                    animator.targetStateIndex = animator.currentStateIndex;
                }
                else
                {
                    animator.sourceStateIndex = animator.currentStateIndex;
                    animator.targetStateIndex = toIndex;
                    animator.transitionDuration = transition.duration;
                    animator.transitionTime = 0.0f;
                    animator.transitioning = true;
                }

                ConsumeTriggerParameters(animator, transition);
                break;
            }
        }

        const f32 speedMultiplier = std::max(activeState.speedMultiplier, 0.0f);
        animator.stateTime += deltaTime * speedMultiplier;

        if (animator.transitioning)
        {
            animator.transitionTime += deltaTime;
            if (animator.transitionTime >= animator.transitionDuration)
            {
                animator.currentStateIndex = ClampStateIndex(animator.targetStateIndex, stateCount);
                if (animator.currentStateIndex < 0)
                {
                    animator.currentStateIndex = 0;
                }
                animator.stateTime = 0.0f;
                animator.transitioning = false;
                animator.transitionTime = 0.0f;
                animator.transitionDuration = 0.0f;
                animator.sourceStateIndex = animator.currentStateIndex;
                animator.targetStateIndex = animator.currentStateIndex;
            }
        }

        if (animator.transitioning)
        {
            const EvaluatedState sourceState = EvaluateState(animator, animator.sourceStateIndex);
            const EvaluatedState targetState = EvaluateState(animator, animator.targetStateIndex);

            const i32 sourcePrimary = DominantClipIndex(
                ResolveClipIndexByPointer(animator, sourceState.clipA),
                ResolveClipIndexByPointer(animator, sourceState.clipB),
                sourceState.alpha);
            const i32 targetPrimary = DominantClipIndex(
                ResolveClipIndexByPointer(animator, targetState.clipA),
                ResolveClipIndexByPointer(animator, targetState.clipB),
                targetState.alpha);

            const AnimationClip* sourceClip = ResolveClipByIndex(animator, sourcePrimary);
            const AnimationClip* targetClip = ResolveClipByIndex(animator, targetPrimary);
            if (sourceClip == nullptr)
            {
                sourceClip = targetClip;
            }

            player.manualBlend = false;
            player.currentClip = sourceClip;
            player.nextClip = (sourceClip != targetClip) ? targetClip : nullptr;
            player.blendDuration = std::max(animator.transitionDuration, 1e-6f);
            player.blendTime = std::clamp(animator.transitionTime, 0.0f, player.blendDuration);
            player.selectedClipIndex = std::max(sourcePrimary, 0);
            return;
        }

        const EvaluatedState evaluated = EvaluateState(animator, animator.currentStateIndex);
        if (evaluated.clipA == nullptr)
        {
            player.currentClip = nullptr;
            player.nextClip = nullptr;
            player.blendDuration = 0.0f;
            player.blendTime = 0.0f;
            player.manualBlend = false;
            return;
        }

        player.speed = std::max(evaluated.speedMultiplier, 0.0f);

        if (evaluated.manualBlend && evaluated.clipB != nullptr)
        {
            player.currentClip = evaluated.clipA;
            player.nextClip = evaluated.clipB;
            player.blendDuration = 1.0f;
            player.blendTime = std::clamp(evaluated.alpha, 0.0f, 1.0f);
            player.manualBlend = true;
            player.selectedClipIndex = std::max(ResolveClipIndexByPointer(animator, evaluated.clipA), 0);
            return;
        }

        player.currentClip = evaluated.clipA;
        player.nextClip = nullptr;
        player.blendDuration = 0.0f;
        player.blendTime = 0.0f;
        player.manualBlend = false;
        player.selectedClipIndex = std::max(ResolveClipIndexByPointer(animator, evaluated.clipA), 0);
    });
}

} // namespace Genesis::Scene
