/// @file VisualScriptSystem.cpp
/// @brief Runtime execution engine for Flow Graph visual scripts.

#include <Genesis/Runtime/VisualScriptSystem.h>

#include <Genesis/Core/Log/Log.h>
#include <Genesis/Core/String/StringView.h>
#include <Genesis/ECS/Registry.h>
#include <Genesis/Gameplay/GameplayWorld.h>
#include <Genesis/Gameplay/GameplayComponents.h>
#include <Genesis/Gameplay/InputActionRuntime.h>
#include <Genesis/Gameplay/GameplayTag.h>
#include <Genesis/ECS/Query.h>
#include <Genesis/Core/Math/Quat.h>
#include <Genesis/Core/Math/MathCommon.h>
#include <Genesis/Scene/ActiveComponent.h>
#include <Genesis/Scene/TransformSystem.h>
#include <Genesis/Scene/NameComponent.h>
#include <Genesis/Scene/SkeletalAnimationComponent.h>
#include <Genesis/Scene/VisualScriptComponent.h>
#include <Genesis/Scene/FlowScriptGraphIO.h>
#include <Genesis/Physics/PhysicsComponents.h>
#include <Genesis/Scene/ParticleSystemComponent.h>
#include <Genesis/Scene/LightComponent.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <vector>

namespace Genesis::Runtime
{

namespace
{

static constexpr auto kLogCategory = Core::Log::Category::Scene;
static constexpr u32 kMinExecStepsPerDispatch = 64u;
static constexpr u32 kMaxExecStepsPerDispatch = 8192u;

[[nodiscard]] bool StringEqualsIgnoreCase(const char* a, const char* b)
{
    if (a == nullptr || b == nullptr)
    {
        return a == b;
    }

    while (*a != '\0' && *b != '\0')
    {
        char ca = *a;
        char cb = *b;
        if (ca >= 'A' && ca <= 'Z') { ca = static_cast<char>(ca + 32); }
        if (cb >= 'A' && cb <= 'Z') { cb = static_cast<char>(cb + 32); }
        if (ca != cb)
        {
            return false;
        }
        ++a;
        ++b;
    }

    return *a == *b;
}

[[nodiscard]] f32 ParseFloat(const char* text, f32 fallback)
{
    if (text == nullptr || text[0] == '\0')
    {
        return fallback;
    }

    char* endPtr = nullptr;
    const f32 value = std::strtof(text, &endPtr);
    if (endPtr == text)
    {
        return fallback;
    }

    return value;
}

[[nodiscard]] bool ParseBool(const char* text, bool fallback)
{
    if (text == nullptr || text[0] == '\0')
    {
        return fallback;
    }

    return StringEqualsIgnoreCase(text, "true");
}

[[nodiscard]] Vec3 QuatToEulerVec3(const Quat& q)
{
    f32 pitch = 0.0f;
    f32 yaw = 0.0f;
    f32 roll = 0.0f;
    q.ToEuler(pitch, yaw, roll);
    return Vec3(RadToDeg(pitch), RadToDeg(yaw), RadToDeg(roll));
}

[[nodiscard]] Quat EulerVec3ToQuat(const Vec3& euler)
{
    return Quat::FromEuler(DegToRad(euler.x), DegToRad(euler.y), DegToRad(euler.z)).Normalized();
}

[[nodiscard]] Quat NormalizeRotationSafe(Quat rotation)
{
    if (rotation.LengthSquared() < kSmallEpsilon)
    {
        return Quat::Identity();
    }

    return rotation.Normalized();
}

[[nodiscard]] Quat AxisAngleDegreesToQuat(Vec3 axis, f32 angleDegrees)
{
    Vec3 normalizedAxis = axis.NormalizedSafe();
    if (normalizedAxis.LengthSquared() < kSmallEpsilon)
    {
        normalizedAxis = Vec3::Up();
    }

    return NormalizeRotationSafe(Quat::FromAxisAngle(normalizedAxis, DegToRad(angleDegrees)));
}

[[nodiscard]] Quat GetWorldRotation(ECS::Registry& registry, ECS::Entity entity, u32 depth = 0)
{
    if (!entity.IsValid() || depth > 256u)
    {
        return Quat::Identity();
    }

    const Scene::TransformComponent* transform = registry.TryGetComponent<Scene::TransformComponent>(entity);
    if (transform == nullptr)
    {
        return Quat::Identity();
    }

    const Quat localRotation = NormalizeRotationSafe(transform->localRotation);
    if (!transform->parent.IsValid())
    {
        return localRotation;
    }

    return NormalizeRotationSafe(GetWorldRotation(registry, transform->parent, depth + 1u) * localRotation);
}

void SetWorldRotation(ECS::Registry& registry, ECS::Entity entity, Quat worldRotation)
{
    Scene::TransformComponent* transform = registry.TryGetComponent<Scene::TransformComponent>(entity);
    if (transform == nullptr)
    {
        return;
    }

    const Quat normalizedWorld = NormalizeRotationSafe(worldRotation);
    if (transform->parent.IsValid())
    {
        const Quat parentWorld = GetWorldRotation(registry, transform->parent);
        transform->localRotation = NormalizeRotationSafe(parentWorld.Inverse() * normalizedWorld);
    }
    else
    {
        transform->localRotation = normalizedWorld;
    }

    transform->dirty = true;
}

void AddLocalRotation(ECS::Registry& registry, ECS::Entity entity, Quat delta)
{
    Scene::TransformComponent* transform = registry.TryGetComponent<Scene::TransformComponent>(entity);
    if (transform == nullptr)
    {
        return;
    }

    transform->localRotation = NormalizeRotationSafe(transform->localRotation * NormalizeRotationSafe(delta));
    transform->dirty = true;
}

void AddWorldRotation(ECS::Registry& registry, ECS::Entity entity, Quat delta)
{
    const Quat worldRotation = GetWorldRotation(registry, entity);
    SetWorldRotation(registry, entity, NormalizeRotationSafe(NormalizeRotationSafe(delta) * worldRotation));
}

[[nodiscard]] Quat MakeLookAtRotation(Vec3 from, Vec3 target, Vec3 up)
{
    const Vec3 direction = Vec3(target - from).NormalizedSafe();
    if (direction.LengthSquared() < kSmallEpsilon)
    {
        return Quat::Identity();
    }

    Vec3 safeUp = up.NormalizedSafe();
    if (safeUp.LengthSquared() < kSmallEpsilon || std::abs(direction.Dot(safeUp)) > 0.999f)
    {
        safeUp = (std::abs(direction.Dot(Vec3::Up())) < 0.999f) ? Vec3::Up() : Vec3::Right();
    }

    return NormalizeRotationSafe(Quat(glm::quatLookAtRH(direction.Glm(), safeUp.Glm())));
}

[[nodiscard]] u64 NodeRuntimeKey(Asset::AssetID id)
{
    return id.low ^ (id.high + 0x9E3779B97F4A7C15ull + (id.low << 6u) + (id.low >> 2u));
}

[[nodiscard]] Vec3 MoveTowards(Vec3 current, Vec3 target, f32 maxDelta)
{
    const Vec3 delta = target - current;
    const f32 distance = delta.Length();
    if (distance <= maxDelta || distance <= kSmallEpsilon)
    {
        return target;
    }

    return current + delta * (maxDelta / distance);
}

[[nodiscard]] Quat RotateTowards(Quat current, Quat target, f32 maxDegreesDelta)
{
    const Quat from = NormalizeRotationSafe(current);
    Quat to = NormalizeRotationSafe(target);
    if (maxDegreesDelta <= 0.0f)
    {
        return from;
    }

    if (from.Dot(to) < 0.0f)
    {
        to = Quat(-to.x, -to.y, -to.z, -to.w);
    }

    const f32 dot = Clamp(std::abs(from.Dot(to)), 0.0f, 1.0f);
    const f32 angleDegrees = RadToDeg(2.0f * std::acos(dot));
    if (angleDegrees <= maxDegreesDelta || angleDegrees <= kSmallEpsilon)
    {
        return to;
    }

    return NormalizeRotationSafe(Quat::Slerp(from, to, maxDegreesDelta / angleDegrees));
}

[[nodiscard]] Quat SlerpRotationSafe(Quat a, Quat b, f32 t)
{
    const Quat from = NormalizeRotationSafe(a);
    Quat to = NormalizeRotationSafe(b);
    if (from.Dot(to) < 0.0f)
    {
        to = Quat(-to.x, -to.y, -to.z, -to.w);
    }

    return NormalizeRotationSafe(Quat::Slerp(from, to, Clamp(t, 0.0f, 1.0f)));
}

} // namespace

void VisualScriptSystem::SetProjectRoot(const char* root)
{
    if (root != nullptr && root[0] != '\0')
    {
        std::snprintf(m_projectRoot, sizeof(m_projectRoot), "%s", root);
    }
}

u64 VisualScriptSystem::PackEntity(ECS::Entity entity)
{
    return (static_cast<u64>(entity.index) << 32u) | static_cast<u64>(entity.generation);
}

void VisualScriptSystem::BuildRuntimeCache(EntityRuntimeContext& ctx)
{
    ctx.nodesById.clear();
    ctx.nodeTypesById.clear();
    ctx.pinsById.clear();
    ctx.outputPinByInputPin.clear();
    ctx.inputPinByOutputPin.clear();
    ctx.startEventNodes.clear();
    ctx.updateEventNodes.clear();
    ctx.fixedUpdateEventNodes.clear();
    ctx.latentNodes.clear();
    ctx.remainingExecSteps = 0;
    ctx.execBudgetWarningLogged = false;

    if (ctx.graph == nullptr)
    {
        ctx.maxExecStepsPerDispatch = kMinExecStepsPerDispatch;
        return;
    }

    Scene::NodeGraph& nodeGraph = ctx.graph->graph;
    ctx.nodesById.reserve(nodeGraph.nodes.size());
    ctx.nodeTypesById.reserve(nodeGraph.nodes.size());
    ctx.pinsById.reserve(nodeGraph.nodes.size() * 4u);
    ctx.outputPinByInputPin.reserve(nodeGraph.links.size());
    ctx.inputPinByOutputPin.reserve(nodeGraph.links.size());

    for (Scene::GraphNode& node : nodeGraph.nodes)
    {
        const u64 nodeKey = NodeRuntimeKey(node.id);
        ctx.nodesById[nodeKey] = &node;
        const Scene::FlowScriptNodeType nodeType = Scene::ParseFlowScriptNodeType(node.type);
        ctx.nodeTypesById[nodeKey] = nodeType;

        for (Scene::GraphPin& input : node.inputs)
        {
            ctx.pinsById[NodeRuntimeKey(input.id)] = &input;
        }
        for (Scene::GraphPin& output : node.outputs)
        {
            ctx.pinsById[NodeRuntimeKey(output.id)] = &output;
        }

        switch (nodeType)
        {
            case Scene::FlowScriptNodeType::EventStart:
                ctx.startEventNodes.push_back(&node);
                break;
            case Scene::FlowScriptNodeType::EventUpdate:
                ctx.updateEventNodes.push_back(&node);
                break;
            case Scene::FlowScriptNodeType::EventFixedUpdate:
                ctx.fixedUpdateEventNodes.push_back(&node);
                break;
            case Scene::FlowScriptNodeType::Delay:
            case Scene::FlowScriptNodeType::Timer:
                ctx.latentNodes.push_back(&node);
                break;
            default:
                break;
        }
    }

    for (const Scene::GraphLink& link : nodeGraph.links)
    {
        ctx.outputPinByInputPin[NodeRuntimeKey(link.inputPinId)] = link.outputPinId;

        const u64 outputKey = NodeRuntimeKey(link.outputPinId);
        if (ctx.inputPinByOutputPin.find(outputKey) == ctx.inputPinByOutputPin.end())
        {
            ctx.inputPinByOutputPin[outputKey] = link.inputPinId;
        }
    }

    const u64 budget = 64ull
        + (static_cast<u64>(nodeGraph.nodes.size()) * 16ull)
        + (static_cast<u64>(nodeGraph.links.size()) * 4ull);
    ctx.maxExecStepsPerDispatch = static_cast<u32>(
        std::min<u64>(std::max<u64>(budget, kMinExecStepsPerDispatch), kMaxExecStepsPerDispatch));
}

void VisualScriptSystem::BeginExecDispatch(EntityRuntimeContext& ctx)
{
    ctx.remainingExecSteps = ctx.maxExecStepsPerDispatch;
}

bool VisualScriptSystem::ConsumeExecStep(EntityRuntimeContext& ctx, const Scene::GraphNode& node)
{
    if (ctx.remainingExecSteps == 0u)
    {
        if (!ctx.execBudgetWarningLogged)
        {
            GEN_LOG_WARN(
                kLogCategory,
                "[VisualScriptSystem] Aborted Flow Script exec chain after %u steps near node '%s'. Check for cyclic Event Update links.",
                ctx.maxExecStepsPerDispatch,
                node.name.c_str());
            ctx.execBudgetWarningLogged = true;
        }
        return false;
    }

    --ctx.remainingExecSteps;
    return true;
}

Scene::GraphNode* VisualScriptSystem::FindCachedNode(EntityRuntimeContext& ctx, Asset::AssetID nodeId)
{
    const auto it = ctx.nodesById.find(NodeRuntimeKey(nodeId));
    return (it != ctx.nodesById.end()) ? it->second : nullptr;
}

Scene::FlowScriptNodeType VisualScriptSystem::FindCachedNodeType(EntityRuntimeContext& ctx, const Scene::GraphNode& node)
{
    const auto it = ctx.nodeTypesById.find(NodeRuntimeKey(node.id));
    return (it != ctx.nodeTypesById.end()) ? it->second : Scene::ParseFlowScriptNodeType(node.type);
}

Scene::GraphPin* VisualScriptSystem::FindCachedPin(EntityRuntimeContext& ctx, Asset::AssetID pinId)
{
    const auto it = ctx.pinsById.find(NodeRuntimeKey(pinId));
    return (it != ctx.pinsById.end()) ? it->second : nullptr;
}

const Asset::AssetID* VisualScriptSystem::FindLinkedOutputPin(EntityRuntimeContext& ctx, Asset::AssetID inputPinId)
{
    const auto it = ctx.outputPinByInputPin.find(NodeRuntimeKey(inputPinId));
    return (it != ctx.outputPinByInputPin.end()) ? &it->second : nullptr;
}

const Asset::AssetID* VisualScriptSystem::FindLinkedInputPin(EntityRuntimeContext& ctx, Asset::AssetID outputPinId)
{
    const auto it = ctx.inputPinByOutputPin.find(NodeRuntimeKey(outputPinId));
    return (it != ctx.inputPinByOutputPin.end()) ? &it->second : nullptr;
}

bool VisualScriptSystem::HasIncomingLink(EntityRuntimeContext& ctx, Asset::AssetID inputPinId)
{
    return FindLinkedOutputPin(ctx, inputPinId) != nullptr;
}

bool VisualScriptSystem::InputPinNameEquals(EntityRuntimeContext& ctx, Asset::AssetID pinId, const char* name)
{
    Scene::GraphPin* pin = FindCachedPin(ctx, pinId);
    return pin != nullptr && pin->name == name;
}

void VisualScriptSystem::RegisterGraph(ECS::Entity entity, Scene::FlowScriptGraph* graph)
{
    if (!entity.IsValid() || graph == nullptr)
    {
        return;
    }

    const u64 key = PackEntity(entity);
    EntityRuntimeContext ctx{};
    ctx.graph = graph;
    ctx.hasFiredStart = false;

    // Initialize variable defaults from graph declarations
    for (const Scene::FlowScriptVariable& variable : graph->variables)
    {
        switch (variable.type)
        {
            case Scene::GraphPinType::Float:
                ctx.floatVariables[variable.name] = variable.defaultFloat;
                break;
            case Scene::GraphPinType::Bool:
                ctx.boolVariables[variable.name] = variable.defaultBool;
                break;
            default:
                break;
        }
    }

    BuildRuntimeCache(ctx);
    m_contexts[key] = static_cast<EntityRuntimeContext&&>(ctx);
}

void VisualScriptSystem::UnregisterGraph(ECS::Entity entity)
{
    if (!entity.IsValid())
    {
        return;
    }

    m_contexts.erase(PackEntity(entity));
}

void VisualScriptSystem::OnBeginPlay(Gameplay::GameplayWorld& world)
{
    m_world = &world;
    m_currentEvalDeltaTime = 0.0f;
    m_lastFixedDeltaTime = 1.0f / 60.0f;
    m_elapsedTime = 0.0f;
    m_frameCount = 0;
    m_fixedTickCount = 0;
    m_currentEvalIsFixed = false;

    ECS::Registry* registry = world.GetRegistry();
    if (registry == nullptr)
    {
        return;
    }

    m_contexts.clear();

    ECS::Query<ECS::Write<Scene::VisualScriptComponent>> query(*registry);
    query.ForEachWithEntity([&](ECS::Entity entity, Scene::VisualScriptComponent& component)
    {
        if (component.scriptAssetPath[0] == '\0')
        {
            return;
        }

        std::filesystem::path fullPath;
        if (m_projectRoot[0] != '\0')
        {
            fullPath = std::filesystem::path(m_projectRoot) / component.scriptAssetPath;
        }
        else
        {
            fullPath = std::filesystem::path(component.scriptAssetPath);
        }

        component.graph = Scene::FlowScriptGraph{};
        const std::string absPath = fullPath.lexically_normal().string();
        if (!Scene::LoadFlowScriptGraph(component.graph, absPath.c_str()))
        {
            GEN_LOG_WARN(kLogCategory, "[VisualScriptSystem] Failed to load .gscript: %s", absPath.c_str());
            return;
        }

        RegisterGraph(entity, &component.graph);
    });

    for (auto& pair : m_contexts)
    {
        pair.second.hasFiredStart = false;
    }
}

void VisualScriptSystem::OnEndPlay(Gameplay::GameplayWorld& world)
{
    (void)world;
    m_world = nullptr;
    m_contexts.clear();
    m_currentEvalDeltaTime = 0.0f;
    m_lastFixedDeltaTime = 1.0f / 60.0f;
    m_elapsedTime = 0.0f;
    m_frameCount = 0;
    m_fixedTickCount = 0;
    m_currentEvalIsFixed = false;
}

void VisualScriptSystem::OnFixedUpdate(Gameplay::GameplayWorld& world, f32 fixedDt)
{
    ECS::Registry* registry = world.GetRegistry();
    if (registry == nullptr)
    {
        return;
    }

    m_lastFixedDeltaTime = fixedDt;
    ++m_fixedTickCount;

    for (auto& pair : m_contexts)
    {
        EntityRuntimeContext& ctx = pair.second;
        if (ctx.graph == nullptr)
        {
            continue;
        }

        ECS::Entity entity;
        entity.index = static_cast<u32>(pair.first >> 32u);
        entity.generation = static_cast<u32>(pair.first & 0xFFFFFFFFu);

        if (!registry->IsAlive(entity))
        {
            continue;
        }

        if (!Scene::IsEntityActiveInHierarchy(entity, *registry))
        {
            continue;
        }

        ExecuteGraph(ctx, entity, *registry, fixedDt, true);
    }
}

void VisualScriptSystem::OnUpdate(Gameplay::GameplayWorld& world, f32 dt)
{
    ECS::Registry* registry = world.GetRegistry();
    if (registry == nullptr)
    {
        return;
    }

    m_elapsedTime += dt;
    ++m_frameCount;

    for (auto& pair : m_contexts)
    {
        EntityRuntimeContext& ctx = pair.second;
        if (ctx.graph == nullptr)
        {
            continue;
        }

        ECS::Entity entity;
        entity.index = static_cast<u32>(pair.first >> 32u);
        entity.generation = static_cast<u32>(pair.first & 0xFFFFFFFFu);

        if (!registry->IsAlive(entity))
        {
            continue;
        }

        if (!Scene::IsEntityActiveInHierarchy(entity, *registry))
        {
            continue;
        }

        ExecuteGraph(ctx, entity, *registry, dt, false);
    }
}

void VisualScriptSystem::ExecuteGraph(EntityRuntimeContext& ctx,
                                       ECS::Entity entity,
                                       ECS::Registry& registry,
                                       f32 dt,
                                       bool fixedUpdate)
{
    Scene::FlowScriptGraph& graph = *ctx.graph;
    m_currentEvalDeltaTime = dt;
    m_currentEvalIsFixed = fixedUpdate;

    if (fixedUpdate)
    {
        for (Scene::GraphNode* node : ctx.fixedUpdateEventNodes)
        {
            if (node != nullptr)
            {
                ExecuteEventNode(ctx, graph, *node, entity, registry, dt);
            }
        }
    }
    else
    {
        if (!ctx.hasFiredStart)
        {
            ctx.hasFiredStart = true;
            for (Scene::GraphNode* node : ctx.startEventNodes)
            {
                if (node != nullptr)
                {
                    ExecuteEventNode(ctx, graph, *node, entity, registry, dt);
                }
            }
        }

        for (Scene::GraphNode* node : ctx.updateEventNodes)
        {
            if (node != nullptr)
            {
                ExecuteEventNode(ctx, graph, *node, entity, registry, dt);
            }
        }
    }

    ProcessLatentNodes(ctx, graph, entity, registry, dt, fixedUpdate);

    m_currentEvalDeltaTime = 0.0f;
    m_currentEvalIsFixed = false;
}

void VisualScriptSystem::ExecuteEventNode(EntityRuntimeContext& ctx,
                                            Scene::FlowScriptGraph& graph,
                                            Scene::GraphNode& eventNode,
                                            ECS::Entity entity,
                                            ECS::Registry& registry,
                                            f32 dt)
{
    (void)dt;

    // Find the exec output pin and follow it
    for (Scene::GraphPin& outputPin : eventNode.outputs)
    {
        if (outputPin.type == Scene::GraphPinType::Exec)
        {
            Asset::AssetID inputPinId = Asset::AssetID::Invalid();
            Scene::GraphNode* nextNode = GetNextExecNode(ctx, graph, &eventNode, &inputPinId);
            if (nextNode != nullptr)
            {
                BeginExecDispatch(ctx);
                ExecuteExecChain(ctx, graph, nextNode, inputPinId, entity, registry, dt);
            }
            break;
        }
    }
}

void VisualScriptSystem::ExecuteExecChain(EntityRuntimeContext& ctx,
                                            Scene::FlowScriptGraph& graph,
                                            Scene::GraphNode* startNode,
                                            Asset::AssetID enteredInputPinId,
                                            ECS::Entity entity,
                                            ECS::Registry& registry,
                                            f32 dt)
{
    Scene::GraphNode* currentNode = startNode;
    Asset::AssetID currentInputPinId = enteredInputPinId;

    while (currentNode != nullptr)
    {
        if (!ConsumeExecStep(ctx, *currentNode))
        {
            return;
        }

        const Scene::FlowScriptNodeType type = FindCachedNodeType(ctx, *currentNode);

        switch (type)
        {
            case Scene::FlowScriptNodeType::Sequence:
            {
                // Execute each Then branch in order
                for (Scene::GraphPin& outputPin : currentNode->outputs)
                {
                    if (outputPin.type != Scene::GraphPinType::Exec)
                    {
                        continue;
                    }

                    const Asset::AssetID* inputPinId = FindLinkedInputPin(ctx, outputPin.id);
                    if (inputPinId == nullptr)
                    {
                        continue;
                    }

                    Scene::GraphPin* inputPin = FindCachedPin(ctx, *inputPinId);
                    if (inputPin == nullptr)
                    {
                        continue;
                    }

                    Scene::GraphNode* branchNode = FindCachedNode(ctx, inputPin->nodeId);
                    if (branchNode != nullptr)
                    {
                        ExecuteExecChain(ctx, graph, branchNode, inputPin->id, entity, registry, dt);
                    }
                }
                return;
            }

            case Scene::FlowScriptNodeType::If:
            {
                Scene::GraphPin* conditionPin = FindInputPin(*currentNode, "Condition");
                const bool condition = (conditionPin != nullptr)
                    ? EvaluateBoolInput(ctx, graph, conditionPin->id, entity, registry)
                    : false;

                const char* targetName = condition ? "True" : "False";
                Scene::GraphPin* targetOutput = FindOutputPin(*currentNode, targetName);
                if (targetOutput == nullptr)
                {
                    currentNode = nullptr;
                    break;
                }

                const Asset::AssetID* inputPinId = FindLinkedInputPin(ctx, targetOutput->id);
                if (inputPinId == nullptr)
                {
                    currentNode = nullptr;
                    break;
                }

                Scene::GraphPin* inputPin = FindCachedPin(ctx, *inputPinId);
                if (inputPin == nullptr)
                {
                    currentNode = nullptr;
                    break;
                }

                currentInputPinId = inputPin->id;
                currentNode = FindCachedNode(ctx, inputPin->nodeId);
                break;
            }

            case Scene::FlowScriptNodeType::Once:
            {
                EntityRuntimeContext::NodeRuntimeState& state = GetNodeState(ctx, currentNode->id);
                if (InputPinNameEquals(ctx, currentInputPinId, "Reset"))
                {
                    state.onceFired = false;
                    currentNode = nullptr;
                    break;
                }

                if (state.onceFired)
                {
                    currentNode = nullptr;
                    break;
                }

                state.onceFired = true;
                currentNode = GetExecTargetFromOutputName(ctx, graph, *currentNode, "Then", &currentInputPinId);
                break;
            }

            case Scene::FlowScriptNodeType::DoN:
            {
                EntityRuntimeContext::NodeRuntimeState& state = GetNodeState(ctx, currentNode->id);
                if (InputPinNameEquals(ctx, currentInputPinId, "Reset"))
                {
                    state.doCount = 0;
                    currentNode = nullptr;
                    break;
                }

                Scene::GraphPin* nPin = FindInputPin(*currentNode, "N");
                const i32 rawN = static_cast<i32>((nPin != nullptr)
                    ? EvaluateFloatInput(ctx, graph, nPin->id, entity, registry)
                    : 1.0f);
                const u32 maxCount = static_cast<u32>(std::max(rawN, 0));
                if (state.doCount < maxCount)
                {
                    ++state.doCount;
                    currentNode = GetExecTargetFromOutputName(ctx, graph, *currentNode, "Then", &currentInputPinId);
                }
                else
                {
                    currentNode = GetExecTargetFromOutputName(ctx, graph, *currentNode, "Completed", &currentInputPinId);
                }
                break;
            }

            case Scene::FlowScriptNodeType::Gate:
            {
                EntityRuntimeContext::NodeRuntimeState& state = GetNodeState(ctx, currentNode->id);
                if (!state.gateInitialized)
                {
                    Scene::GraphPin* startClosedPin = FindInputPin(*currentNode, "Start Closed");
                    state.gateOpen = (startClosedPin != nullptr)
                        ? !EvaluateBoolInput(ctx, graph, startClosedPin->id, entity, registry)
                        : true;
                    state.gateInitialized = true;
                }

                if (InputPinNameEquals(ctx, currentInputPinId, "Open"))
                {
                    state.gateOpen = true;
                    currentNode = nullptr;
                    break;
                }
                if (InputPinNameEquals(ctx, currentInputPinId, "Close"))
                {
                    state.gateOpen = false;
                    currentNode = nullptr;
                    break;
                }
                if (InputPinNameEquals(ctx, currentInputPinId, "Toggle"))
                {
                    state.gateOpen = !state.gateOpen;
                    currentNode = nullptr;
                    break;
                }

                currentNode = state.gateOpen
                    ? GetExecTargetFromOutputName(ctx, graph, *currentNode, "Exit", &currentInputPinId)
                    : nullptr;
                break;
            }

            case Scene::FlowScriptNodeType::Delay:
            {
                EntityRuntimeContext::NodeRuntimeState& state = GetNodeState(ctx, currentNode->id);
                if (InputPinNameEquals(ctx, currentInputPinId, "Reset"))
                {
                    state.delayPending = false;
                    state.delayRemaining = 0.0f;
                    currentNode = nullptr;
                    break;
                }

                Scene::GraphPin* durationPin = FindInputPin(*currentNode, "Duration");
                state.delayRemaining = std::max(
                    (durationPin != nullptr)
                        ? EvaluateFloatInput(ctx, graph, durationPin->id, entity, registry)
                        : 1.0f,
                    0.0f);
                state.delayFixedUpdate = m_currentEvalIsFixed;
                state.delayPending = true;
                currentNode = nullptr;
                break;
            }

            case Scene::FlowScriptNodeType::Timer:
            {
                EntityRuntimeContext::NodeRuntimeState& state = GetNodeState(ctx, currentNode->id);
                if (InputPinNameEquals(ctx, currentInputPinId, "Stop"))
                {
                    state.timerActive = false;
                    currentNode = nullptr;
                    break;
                }
                if (InputPinNameEquals(ctx, currentInputPinId, "Reset"))
                {
                    state.timerActive = false;
                    state.timerElapsed = 0.0f;
                    currentNode = nullptr;
                    break;
                }

                state.timerActive = true;
                state.timerFixedUpdate = m_currentEvalIsFixed;
                state.timerElapsed = 0.0f;
                currentNode = nullptr;
                break;
            }

            case Scene::FlowScriptNodeType::PrintString:
            {
                Scene::GraphPin* stringPin = FindInputPin(*currentNode, "String");
                const std::string text = (stringPin != nullptr)
                    ? EvaluateStringInput(ctx, graph, stringPin->id, entity, registry)
                    : std::string{};
                GEN_LOG_INFO(kLogCategory, "[FlowScript] %s", text.c_str());
                currentNode = GetNextExecNode(ctx, graph, currentNode, &currentInputPinId);
                break;
            }

            case Scene::FlowScriptNodeType::SetPosition:
            {
                Scene::GraphPin* entityPin = FindInputPin(*currentNode, "Entity");
                const ECS::Entity target = (entityPin != nullptr)
                    ? EvaluateObjectInput(ctx, graph, entityPin->id, entity, registry)
                    : entity;

                Scene::GraphPin* positionPin = FindInputPin(*currentNode, "Position");
                if (positionPin == nullptr) { currentNode = GetNextExecNode(ctx, graph, currentNode, &currentInputPinId); break; }
                const Vec3 position = EvaluateVec3Input(ctx, graph, positionPin->id, entity, registry);

                Scene::GraphPin* localPin = FindInputPin(*currentNode, "Local");
                const bool useLocal = (localPin == nullptr || !HasIncomingLink(ctx, localPin->id))
                    ? true
                    : EvaluateBoolInput(ctx, graph, localPin->id, entity, registry);

                Scene::TransformComponent* tx = registry.TryGetComponent<Scene::TransformComponent>(target);
                if (tx == nullptr) { currentNode = GetNextExecNode(ctx, graph, currentNode, &currentInputPinId); break; }

                if (useLocal)
                {
                    tx->localPosition = position;
                }
                else if (tx->parent.IsValid())
                {
                    Scene::TransformComponent* parentTx = registry.TryGetComponent<Scene::TransformComponent>(tx->parent);
                    if (parentTx != nullptr)
                    {
                        const Mat4x4 invParent = parentTx->worldMatrix.Inverse();
                        tx->localPosition = invParent.TransformPoint(position);
                    }
                    else
                    {
                        tx->localPosition = position;
                    }
                }
                else
                {
                    tx->localPosition = position;
                }

                tx->dirty = true;
                currentNode = GetNextExecNode(ctx, graph, currentNode, &currentInputPinId);
                break;
            }

            case Scene::FlowScriptNodeType::SetRotation:
            {
                Scene::GraphPin* entityPin = FindInputPin(*currentNode, "Entity");
                const ECS::Entity target = (entityPin != nullptr)
                    ? EvaluateObjectInput(ctx, graph, entityPin->id, entity, registry)
                    : entity;

                Scene::GraphPin* rotationPin = FindInputPin(*currentNode, "Rotation");
                if (rotationPin == nullptr) { currentNode = GetNextExecNode(ctx, graph, currentNode, &currentInputPinId); break; }
                const Vec3 rotation = EvaluateVec3Input(ctx, graph, rotationPin->id, entity, registry);

                Scene::GraphPin* localPin = FindInputPin(*currentNode, "Local");
                const bool useLocal = (localPin == nullptr || !HasIncomingLink(ctx, localPin->id))
                    ? true
                    : EvaluateBoolInput(ctx, graph, localPin->id, entity, registry);

                Scene::TransformComponent* tx = registry.TryGetComponent<Scene::TransformComponent>(target);
                if (tx == nullptr) { currentNode = GetNextExecNode(ctx, graph, currentNode, &currentInputPinId); break; }

                if (useLocal)
                {
                    tx->localRotation = EulerVec3ToQuat(rotation);
                    tx->dirty = true;
                }
                else
                {
                    SetWorldRotation(registry, target, EulerVec3ToQuat(rotation));
                }

                currentNode = GetNextExecNode(ctx, graph, currentNode, &currentInputPinId);
                break;
            }

            case Scene::FlowScriptNodeType::SetRotationQuaternion:
            {
                Scene::GraphPin* entityPin = FindInputPin(*currentNode, "Entity");
                const ECS::Entity target = (entityPin != nullptr)
                    ? EvaluateObjectInput(ctx, graph, entityPin->id, entity, registry)
                    : entity;

                Scene::GraphPin* rotationPin = FindInputPin(*currentNode, "Rotation");
                if (rotationPin == nullptr) { currentNode = GetNextExecNode(ctx, graph, currentNode, &currentInputPinId); break; }
                const Quat rotation = EvaluateRotationInput(ctx, graph, rotationPin->id, entity, registry);

                Scene::GraphPin* localPin = FindInputPin(*currentNode, "Local");
                const bool useLocal = (localPin == nullptr || !HasIncomingLink(ctx, localPin->id))
                    ? true
                    : EvaluateBoolInput(ctx, graph, localPin->id, entity, registry);

                Scene::TransformComponent* tx = registry.TryGetComponent<Scene::TransformComponent>(target);
                if (tx == nullptr) { currentNode = GetNextExecNode(ctx, graph, currentNode, &currentInputPinId); break; }

                if (useLocal)
                {
                    tx->localRotation = NormalizeRotationSafe(rotation);
                    tx->dirty = true;
                }
                else
                {
                    SetWorldRotation(registry, target, rotation);
                }

                currentNode = GetNextExecNode(ctx, graph, currentNode, &currentInputPinId);
                break;
            }

            case Scene::FlowScriptNodeType::RotateEntityAroundAxis:
            {
                Scene::GraphPin* entityPin = FindInputPin(*currentNode, "Entity");
                const ECS::Entity target = (entityPin != nullptr)
                    ? EvaluateObjectInput(ctx, graph, entityPin->id, entity, registry)
                    : entity;

                Scene::GraphPin* axisPin = FindInputPin(*currentNode, "Axis");
                const Vec3 axis = (axisPin != nullptr)
                    ? EvaluateVec3Input(ctx, graph, axisPin->id, entity, registry)
                    : Vec3::Up();

                Scene::GraphPin* anglePin = FindInputPin(*currentNode, "Angle Degrees");
                const f32 angleDegrees = (anglePin != nullptr)
                    ? EvaluateFloatInput(ctx, graph, anglePin->id, entity, registry)
                    : 0.0f;

                Scene::GraphPin* localPin = FindInputPin(*currentNode, "Local");
                const bool useLocal = (localPin == nullptr || !HasIncomingLink(ctx, localPin->id))
                    ? true
                    : EvaluateBoolInput(ctx, graph, localPin->id, entity, registry);

                const Quat delta = AxisAngleDegreesToQuat(axis, angleDegrees);
                if (useLocal)
                {
                    AddLocalRotation(registry, target, delta);
                }
                else
                {
                    AddWorldRotation(registry, target, delta);
                }

                currentNode = GetNextExecNode(ctx, graph, currentNode, &currentInputPinId);
                break;
            }

            case Scene::FlowScriptNodeType::AddLocalRotation:
            case Scene::FlowScriptNodeType::AddWorldRotation:
            {
                Scene::GraphPin* entityPin = FindInputPin(*currentNode, "Entity");
                const ECS::Entity target = (entityPin != nullptr)
                    ? EvaluateObjectInput(ctx, graph, entityPin->id, entity, registry)
                    : entity;

                Scene::GraphPin* deltaPin = FindInputPin(*currentNode, "Delta Rotation");
                const Quat delta = (deltaPin != nullptr)
                    ? EvaluateRotationInput(ctx, graph, deltaPin->id, entity, registry)
                    : Quat::Identity();

                if (type == Scene::FlowScriptNodeType::AddLocalRotation)
                {
                    AddLocalRotation(registry, target, delta);
                }
                else
                {
                    AddWorldRotation(registry, target, delta);
                }

                currentNode = GetNextExecNode(ctx, graph, currentNode, &currentInputPinId);
                break;
            }

            case Scene::FlowScriptNodeType::SetScale:
            {
                Scene::GraphPin* entityPin = FindInputPin(*currentNode, "Entity");
                const ECS::Entity target = (entityPin != nullptr)
                    ? EvaluateObjectInput(ctx, graph, entityPin->id, entity, registry)
                    : entity;

                Scene::GraphPin* scalePin = FindInputPin(*currentNode, "Scale");
                if (scalePin == nullptr) { currentNode = GetNextExecNode(ctx, graph, currentNode, &currentInputPinId); break; }
                const Vec3 scale = EvaluateVec3Input(ctx, graph, scalePin->id, entity, registry);

                Scene::GraphPin* localPin = FindInputPin(*currentNode, "Local");
                const bool useLocal = (localPin == nullptr || !HasIncomingLink(ctx, localPin->id))
                    ? true
                    : EvaluateBoolInput(ctx, graph, localPin->id, entity, registry);

                if (useLocal)
                {
                    Scene::TransformComponent* tx = registry.TryGetComponent<Scene::TransformComponent>(target);
                    if (tx != nullptr)
                    {
                        tx->localScale = scale;
                        tx->dirty = true;
                    }
                }
                else
                {
                    Scene::TransformComponent* tx = registry.TryGetComponent<Scene::TransformComponent>(target);
                    if (tx != nullptr && tx->parent.IsValid())
                    {
                        Scene::TransformComponent* parentTx = registry.TryGetComponent<Scene::TransformComponent>(tx->parent);
                        if (parentTx != nullptr)
                        {
                            const Vec3 parentWorldScale = parentTx->worldMatrix.GetScale();
                            const Vec3 localScale(
                                parentWorldScale.x > 1e-6f ? scale.x / parentWorldScale.x : scale.x,
                                parentWorldScale.y > 1e-6f ? scale.y / parentWorldScale.y : scale.y,
                                parentWorldScale.z > 1e-6f ? scale.z / parentWorldScale.z : scale.z);
                            tx->localScale = localScale;
                            tx->dirty = true;
                        }
                    }
                    else if (tx != nullptr)
                    {
                        tx->localScale = scale;
                        tx->dirty = true;
                    }
                }

                currentNode = GetNextExecNode(ctx, graph, currentNode, &currentInputPinId);
                break;
            }

            case Scene::FlowScriptNodeType::SetVariable:
            {
                Scene::GraphPin* valuePin = FindInputPin(*currentNode, "Value");
                if (valuePin != nullptr)
                {
                    const f32 value = EvaluateFloatInput(ctx, graph, valuePin->id, entity, registry);
                    ctx.floatVariables[currentNode->name] = value;
                }
                currentNode = GetNextExecNode(ctx, graph, currentNode, &currentInputPinId);
                break;
            }

            case Scene::FlowScriptNodeType::SetAnimatorFloat:
            {
                Scene::GraphPin* paramPin = FindInputPin(*currentNode, "Parameter Name");
                const std::string paramName = (paramPin != nullptr)
                    ? EvaluateStringInput(ctx, graph, paramPin->id, entity, registry)
                    : std::string{};
                Scene::GraphPin* valuePin = FindInputPin(*currentNode, "Value");
                if (valuePin != nullptr)
                {
                    const f32 value = EvaluateFloatInput(ctx, graph, valuePin->id, entity, registry);
                    Scene::AnimatorComponent* animator = registry.TryGetComponent<Scene::AnimatorComponent>(entity);
                    if (animator != nullptr)
                    {
                        for (Scene::AnimatorParameter& param : animator->parameters)
                        {
                            if (param.name == paramName)
                            {
                                switch (param.type)
                                {
                                    case Scene::AnimatorParameterType::Float: param.floatValue = value; break;
                                    case Scene::AnimatorParameterType::Int: param.intValue = static_cast<i32>(value); break;
                                    case Scene::AnimatorParameterType::Bool: param.boolValue = (value != 0.0f); break;
                                    case Scene::AnimatorParameterType::Trigger: param.triggerArmed = (value != 0.0f); break;
                                }
                                break;
                            }
                        }
                    }
                }
                currentNode = GetNextExecNode(ctx, graph, currentNode, &currentInputPinId);
                break;
            }

            case Scene::FlowScriptNodeType::SetAnimatorInt:
            {
                Scene::GraphPin* paramPin = FindInputPin(*currentNode, "Parameter Name");
                const std::string paramName = (paramPin != nullptr)
                    ? EvaluateStringInput(ctx, graph, paramPin->id, entity, registry)
                    : std::string{};
                Scene::GraphPin* valuePin = FindInputPin(*currentNode, "Value");
                if (valuePin != nullptr)
                {
                    const f32 value = EvaluateFloatInput(ctx, graph, valuePin->id, entity, registry);
                    Scene::AnimatorComponent* animator = registry.TryGetComponent<Scene::AnimatorComponent>(entity);
                    if (animator != nullptr && !paramName.empty())
                    {
                        for (Scene::AnimatorParameter& param : animator->parameters)
                        {
                            if (param.name == paramName)
                            {
                                switch (param.type)
                                {
                                    case Scene::AnimatorParameterType::Float: param.floatValue = value; break;
                                    case Scene::AnimatorParameterType::Int: param.intValue = static_cast<i32>(value); break;
                                    case Scene::AnimatorParameterType::Bool: param.boolValue = (value != 0.0f); break;
                                    case Scene::AnimatorParameterType::Trigger: param.triggerArmed = (value != 0.0f); break;
                                }
                                break;
                            }
                        }
                    }
                }
                currentNode = GetNextExecNode(ctx, graph, currentNode, &currentInputPinId);
                break;
            }

            case Scene::FlowScriptNodeType::SetAnimatorBool:
            {
                Scene::GraphPin* paramPin = FindInputPin(*currentNode, "Parameter Name");
                const std::string paramName = (paramPin != nullptr)
                    ? EvaluateStringInput(ctx, graph, paramPin->id, entity, registry)
                    : std::string{};
                Scene::GraphPin* valuePin = FindInputPin(*currentNode, "Value");
                if (valuePin != nullptr)
                {
                    const bool value = EvaluateBoolInput(ctx, graph, valuePin->id, entity, registry);
                    Scene::AnimatorComponent* animator = registry.TryGetComponent<Scene::AnimatorComponent>(entity);
                    if (animator != nullptr && !paramName.empty())
                    {
                        for (Scene::AnimatorParameter& param : animator->parameters)
                        {
                            if (param.name == paramName)
                            {
                                switch (param.type)
                                {
                                    case Scene::AnimatorParameterType::Float: param.floatValue = value ? 1.0f : 0.0f; break;
                                    case Scene::AnimatorParameterType::Int: param.intValue = value ? 1 : 0; break;
                                    case Scene::AnimatorParameterType::Bool: param.boolValue = value; break;
                                    case Scene::AnimatorParameterType::Trigger: param.triggerArmed = value; break;
                                }
                                break;
                            }
                        }
                    }
                }
                currentNode = GetNextExecNode(ctx, graph, currentNode, &currentInputPinId);
                break;
            }

            case Scene::FlowScriptNodeType::SetAnimatorTrigger:
            {
                Scene::GraphPin* paramPin = FindInputPin(*currentNode, "Parameter Name");
                const std::string paramName = (paramPin != nullptr)
                    ? EvaluateStringInput(ctx, graph, paramPin->id, entity, registry)
                    : std::string{};
                Scene::AnimatorComponent* animator = registry.TryGetComponent<Scene::AnimatorComponent>(entity);
                if (animator != nullptr && !paramName.empty())
                {
                    for (Scene::AnimatorParameter& param : animator->parameters)
                    {
                        if (param.name == paramName)
                        {
                            if (param.type == Scene::AnimatorParameterType::Trigger)
                            {
                                param.triggerArmed = true;
                            }
                            else if (param.type == Scene::AnimatorParameterType::Bool)
                            {
                                param.boolValue = true;
                            }
                            break;
                        }
                    }
                }
                currentNode = GetNextExecNode(ctx, graph, currentNode, &currentInputPinId);
                break;
            }

            case Scene::FlowScriptNodeType::SetCharacterScriptDriven:
            {
                Gameplay::CharacterControllerComponent* cc = registry.TryGetComponent<Gameplay::CharacterControllerComponent>(entity);
                if (cc != nullptr)
                {
                    Scene::GraphPin* enabledPin = FindInputPin(*currentNode, "Enabled");
                    if (enabledPin != nullptr)
                    {
                        cc->scriptDriven = EvaluateBoolInput(ctx, graph, enabledPin->id, entity, registry);
                    }
                }
                currentNode = GetNextExecNode(ctx, graph, currentNode, &currentInputPinId);
                break;
            }

            case Scene::FlowScriptNodeType::SetCharacterMoveInput:
            {
                Gameplay::CharacterControllerComponent* cc = registry.TryGetComponent<Gameplay::CharacterControllerComponent>(entity);
                if (cc != nullptr)
                {
                    Scene::GraphPin* forwardPin = FindInputPin(*currentNode, "Forward");
                    if (forwardPin != nullptr)
                    {
                        cc->scriptMoveForward = EvaluateFloatInput(ctx, graph, forwardPin->id, entity, registry);
                    }
                    Scene::GraphPin* rightPin = FindInputPin(*currentNode, "Right");
                    if (rightPin != nullptr)
                    {
                        cc->scriptMoveRight = EvaluateFloatInput(ctx, graph, rightPin->id, entity, registry);
                    }
                    cc->scriptMoveInputSubmitted = true;
                }
                currentNode = GetNextExecNode(ctx, graph, currentNode, &currentInputPinId);
                break;
            }

            case Scene::FlowScriptNodeType::CharacterJump:
            {
                Gameplay::CharacterControllerComponent* cc = registry.TryGetComponent<Gameplay::CharacterControllerComponent>(entity);
                if (cc != nullptr)
                {
                    cc->scriptJumpRequested = true;
                }
                currentNode = GetNextExecNode(ctx, graph, currentNode, &currentInputPinId);
                break;
            }

            case Scene::FlowScriptNodeType::SetCharacterMoveSpeed:
            {
                Gameplay::CharacterControllerComponent* cc = registry.TryGetComponent<Gameplay::CharacterControllerComponent>(entity);
                if (cc != nullptr)
                {
                    Scene::GraphPin* speedPin = FindInputPin(*currentNode, "Speed");
                    if (speedPin != nullptr)
                    {
                        cc->moveSpeed = EvaluateFloatInput(ctx, graph, speedPin->id, entity, registry);
                    }
                }
                currentNode = GetNextExecNode(ctx, graph, currentNode, &currentInputPinId);
                break;
            }

            case Scene::FlowScriptNodeType::SetCharacterJumpImpulse:
            {
                Gameplay::CharacterControllerComponent* cc = registry.TryGetComponent<Gameplay::CharacterControllerComponent>(entity);
                if (cc != nullptr)
                {
                    Scene::GraphPin* impulsePin = FindInputPin(*currentNode, "Impulse");
                    if (impulsePin != nullptr)
                    {
                        cc->jumpVelocity = EvaluateFloatInput(ctx, graph, impulsePin->id, entity, registry);
                    }
                }
                currentNode = GetNextExecNode(ctx, graph, currentNode, &currentInputPinId);
                break;
            }

            case Scene::FlowScriptNodeType::FlipFlop:
            {
                EntityRuntimeContext::NodeRuntimeState& state = GetNodeState(ctx, currentNode->id);
                state.flipFlopIsA = !state.flipFlopIsA;
                if (state.flipFlopIsA)
                {
                    currentNode = GetExecTargetFromOutputName(ctx, graph, *currentNode, "A", &currentInputPinId);
                }
                else
                {
                    currentNode = GetExecTargetFromOutputName(ctx, graph, *currentNode, "B", &currentInputPinId);
                }
                break;
            }

            case Scene::FlowScriptNodeType::ForLoop:
            {
                Scene::GraphPin* startPin = FindInputPin(*currentNode, "Start");
                Scene::GraphPin* endPin   = FindInputPin(*currentNode, "End");
                const i32 start = (startPin != nullptr)
                    ? static_cast<i32>(EvaluateFloatInput(ctx, graph, startPin->id, entity, registry))
                    : 0;
                const i32 end = (endPin != nullptr)
                    ? static_cast<i32>(EvaluateFloatInput(ctx, graph, endPin->id, entity, registry))
                    : 0;

                EntityRuntimeContext::NodeRuntimeState& loopState = GetNodeState(ctx, currentNode->id);
                for (i32 i = start; i < end; ++i)
                {
                    loopState.forLoopCurrentIndex = static_cast<f32>(i);
                    Asset::AssetID loopBodyInputPinId{};
                    Scene::GraphNode* loopBodyNode = GetExecTargetFromOutputName(ctx, graph, *currentNode, "Loop Body", &loopBodyInputPinId);
                    if (loopBodyNode != nullptr)
                    {
                        ExecuteExecChain(ctx, graph, loopBodyNode, loopBodyInputPinId, entity, registry, dt);
                    }
                    if (ctx.remainingExecSteps == 0u)
                    {
                        return;
                    }
                }
                currentNode = GetExecTargetFromOutputName(ctx, graph, *currentNode, "Completed", &currentInputPinId);
                break;
            }

            case Scene::FlowScriptNodeType::SetEntityActive:
            {
                Scene::GraphPin* entityPin = FindInputPin(*currentNode, "Entity");
                const ECS::Entity target = (entityPin != nullptr)
                    ? EvaluateObjectInput(ctx, graph, entityPin->id, entity, registry)
                    : entity;
                Scene::GraphPin* activePin = FindInputPin(*currentNode, "Active");
                const bool active = (activePin != nullptr)
                    ? EvaluateBoolInput(ctx, graph, activePin->id, entity, registry)
                    : true;

                Scene::ActiveComponent* activeComp = registry.TryGetComponent<Scene::ActiveComponent>(target);
                if (activeComp != nullptr)
                {
                    activeComp->active = active;
                }
                else if (active)
                {
                    registry.AddComponent<Scene::ActiveComponent>(target);
                }
                currentNode = GetNextExecNode(ctx, graph, currentNode, &currentInputPinId);
                break;
            }

            case Scene::FlowScriptNodeType::SetVelocity:
            {
                Scene::GraphPin* entityPin = FindInputPin(*currentNode, "Entity");
                const ECS::Entity target = (entityPin != nullptr)
                    ? EvaluateObjectInput(ctx, graph, entityPin->id, entity, registry)
                    : entity;
                Scene::GraphPin* velPin = FindInputPin(*currentNode, "Velocity");
                if (velPin != nullptr)
                {
                    const Vec3 vel = EvaluateVec3Input(ctx, graph, velPin->id, entity, registry);
                    Physics::PhysicsBodyComponent* body = registry.TryGetComponent<Physics::PhysicsBodyComponent>(target);
                    if (body != nullptr)
                    {
                        body->velocity = vel.Glm();
                    }
                }
                currentNode = GetNextExecNode(ctx, graph, currentNode, &currentInputPinId);
                break;
            }

            case Scene::FlowScriptNodeType::AddVelocity:
            {
                Scene::GraphPin* entityPin = FindInputPin(*currentNode, "Entity");
                const ECS::Entity target = (entityPin != nullptr)
                    ? EvaluateObjectInput(ctx, graph, entityPin->id, entity, registry)
                    : entity;
                Scene::GraphPin* deltaPin = FindInputPin(*currentNode, "Delta");
                if (deltaPin != nullptr)
                {
                    const Vec3 delta = EvaluateVec3Input(ctx, graph, deltaPin->id, entity, registry);
                    Physics::PhysicsBodyComponent* body = registry.TryGetComponent<Physics::PhysicsBodyComponent>(target);
                    if (body != nullptr)
                    {
                        body->velocity += delta.Glm();
                    }
                }
                currentNode = GetNextExecNode(ctx, graph, currentNode, &currentInputPinId);
                break;
            }

            case Scene::FlowScriptNodeType::SetHealth:
            {
                Scene::GraphPin* entityPin = FindInputPin(*currentNode, "Entity");
                const ECS::Entity target = (entityPin != nullptr)
                    ? EvaluateObjectInput(ctx, graph, entityPin->id, entity, registry)
                    : entity;
                Scene::GraphPin* valuePin = FindInputPin(*currentNode, "Value");
                if (valuePin != nullptr)
                {
                    const f32 value = EvaluateFloatInput(ctx, graph, valuePin->id, entity, registry);
                    Gameplay::HealthComponent* health = registry.TryGetComponent<Gameplay::HealthComponent>(target);
                    if (health != nullptr)
                    {
                        health->current = Clamp(value, 0.0f, health->max);
                    }
                }
                currentNode = GetNextExecNode(ctx, graph, currentNode, &currentInputPinId);
                break;
            }

            case Scene::FlowScriptNodeType::ApplyDamage:
            {
                Scene::GraphPin* entityPin = FindInputPin(*currentNode, "Entity");
                const ECS::Entity target = (entityPin != nullptr)
                    ? EvaluateObjectInput(ctx, graph, entityPin->id, entity, registry)
                    : entity;
                Scene::GraphPin* damagePin = FindInputPin(*currentNode, "Damage");
                if (damagePin != nullptr)
                {
                    const f32 damage = EvaluateFloatInput(ctx, graph, damagePin->id, entity, registry);
                    Gameplay::HealthComponent* health = registry.TryGetComponent<Gameplay::HealthComponent>(target);
                    if (health != nullptr)
                    {
                        health->current = std::max(0.0f, health->current - damage);
                        if (health->current <= 0.0f)
                        {
                            Asset::AssetID deathInputPinId{};
                            Scene::GraphNode* deathNode = GetExecTargetFromOutputName(ctx, graph, *currentNode, "On Death", &deathInputPinId);
                            if (deathNode != nullptr)
                            {
                                ExecuteExecChain(ctx, graph, deathNode, deathInputPinId, entity, registry, dt);
                            }
                        }
                    }
                }
                currentNode = GetNextExecNode(ctx, graph, currentNode, &currentInputPinId);
                break;
            }

            case Scene::FlowScriptNodeType::SetParticleSystemPlaying:
            {
                Scene::GraphPin* entityPin = FindInputPin(*currentNode, "Entity");
                const ECS::Entity target = (entityPin != nullptr)
                    ? EvaluateObjectInput(ctx, graph, entityPin->id, entity, registry)
                    : entity;
                Scene::GraphPin* playingPin = FindInputPin(*currentNode, "Playing");
                const bool playing = (playingPin != nullptr)
                    ? EvaluateBoolInput(ctx, graph, playingPin->id, entity, registry)
                    : true;
                Scene::ParticleSystemComponent* particles = registry.TryGetComponent<Scene::ParticleSystemComponent>(target);
                if (particles != nullptr)
                {
                    particles->playing = playing;
                }
                currentNode = GetNextExecNode(ctx, graph, currentNode, &currentInputPinId);
                break;
            }

            case Scene::FlowScriptNodeType::SetLightIntensity:
            {
                Scene::GraphPin* entityPin = FindInputPin(*currentNode, "Entity");
                const ECS::Entity target = (entityPin != nullptr)
                    ? EvaluateObjectInput(ctx, graph, entityPin->id, entity, registry)
                    : entity;
                Scene::GraphPin* intensityPin = FindInputPin(*currentNode, "Intensity");
                if (intensityPin != nullptr)
                {
                    const f32 intensity = std::max(0.0f, EvaluateFloatInput(ctx, graph, intensityPin->id, entity, registry));
                    if (Scene::PointLightComponent* pt = registry.TryGetComponent<Scene::PointLightComponent>(target))
                    {
                        pt->intensity = intensity;
                    }
                    else if (Scene::DirectionalLightComponent* dir = registry.TryGetComponent<Scene::DirectionalLightComponent>(target))
                    {
                        dir->intensity = intensity;
                    }
                    else if (Scene::SpotLightComponent* spot = registry.TryGetComponent<Scene::SpotLightComponent>(target))
                    {
                        spot->intensity = intensity;
                    }
                }
                currentNode = GetNextExecNode(ctx, graph, currentNode, &currentInputPinId);
                break;
            }

            case Scene::FlowScriptNodeType::SetLightColor:
            {
                Scene::GraphPin* entityPin = FindInputPin(*currentNode, "Entity");
                const ECS::Entity target = (entityPin != nullptr)
                    ? EvaluateObjectInput(ctx, graph, entityPin->id, entity, registry)
                    : entity;
                Scene::GraphPin* colorPin = FindInputPin(*currentNode, "Color");
                if (colorPin != nullptr)
                {
                    const Vec3 color = EvaluateVec3Input(ctx, graph, colorPin->id, entity, registry);
                    if (Scene::PointLightComponent* pt = registry.TryGetComponent<Scene::PointLightComponent>(target))
                    {
                        pt->color = color;
                    }
                    else if (Scene::DirectionalLightComponent* dir = registry.TryGetComponent<Scene::DirectionalLightComponent>(target))
                    {
                        dir->color = color;
                    }
                    else if (Scene::SpotLightComponent* spot = registry.TryGetComponent<Scene::SpotLightComponent>(target))
                    {
                        spot->color = color;
                    }
                }
                currentNode = GetNextExecNode(ctx, graph, currentNode, &currentInputPinId);
                break;
            }

            default:
            {
                // Data-only nodes should not appear in exec chains
                currentNode = GetNextExecNode(ctx, graph, currentNode, &currentInputPinId);
                break;
            }
        }
    }
}

void VisualScriptSystem::ProcessLatentNodes(EntityRuntimeContext& ctx,
                                            Scene::FlowScriptGraph& graph,
                                            ECS::Entity entity,
                                            ECS::Registry& registry,
                                            f32 dt,
                                            bool fixedUpdate)
{
    for (Scene::GraphNode* latentNode : ctx.latentNodes)
    {
        if (latentNode == nullptr)
        {
            continue;
        }

        Scene::GraphNode& node = *latentNode;
        const u64 key = NodeRuntimeKey(node.id);
        auto stateIt = ctx.nodeStates.find(key);
        if (stateIt == ctx.nodeStates.end())
        {
            continue;
        }

        EntityRuntimeContext::NodeRuntimeState& state = stateIt->second;
        if (state.delayPending && state.delayFixedUpdate == fixedUpdate)
        {
            state.delayRemaining -= dt;
            if (state.delayRemaining <= 0.0f)
            {
                state.delayPending = false;
                state.delayRemaining = 0.0f;

                Asset::AssetID inputPinId = Asset::AssetID::Invalid();
                Scene::GraphNode* target = GetExecTargetFromOutputName(ctx, graph, node, "Then", &inputPinId);
                if (target != nullptr)
                {
                    BeginExecDispatch(ctx);
                    ExecuteExecChain(ctx, graph, target, inputPinId, entity, registry, dt);
                }
            }
        }

        stateIt = ctx.nodeStates.find(key);
        if (stateIt == ctx.nodeStates.end())
        {
            continue;
        }

        EntityRuntimeContext::NodeRuntimeState& timerState = stateIt->second;
        if (!timerState.timerActive || timerState.timerFixedUpdate != fixedUpdate)
        {
            continue;
        }

        Scene::GraphPin* durationPin = FindInputPin(node, "Duration");
        const f32 duration = std::max(
            (durationPin != nullptr)
                ? EvaluateFloatInput(ctx, graph, durationPin->id, entity, registry)
                : 1.0f,
            0.0f);
        timerState.timerElapsed += dt;

        Asset::AssetID tickInputPinId = Asset::AssetID::Invalid();
        Scene::GraphNode* tickTarget = GetExecTargetFromOutputName(ctx, graph, node, "Tick", &tickInputPinId);
        if (tickTarget != nullptr)
        {
            BeginExecDispatch(ctx);
            ExecuteExecChain(ctx, graph, tickTarget, tickInputPinId, entity, registry, dt);
        }

        stateIt = ctx.nodeStates.find(key);
        if (stateIt == ctx.nodeStates.end() || !stateIt->second.timerActive)
        {
            continue;
        }

        EntityRuntimeContext::NodeRuntimeState& finishState = stateIt->second;
        if (duration <= kSmallEpsilon || finishState.timerElapsed >= duration)
        {
            Scene::GraphPin* loopPin = FindInputPin(node, "Loop");
            const bool loop = (loopPin != nullptr)
                ? EvaluateBoolInput(ctx, graph, loopPin->id, entity, registry)
                : false;

            if (loop && duration > kSmallEpsilon)
            {
                while (finishState.timerElapsed >= duration)
                {
                    finishState.timerElapsed -= duration;
                }
            }
            else
            {
                finishState.timerElapsed = duration;
                finishState.timerActive = false;
            }

            Asset::AssetID finishedInputPinId = Asset::AssetID::Invalid();
            Scene::GraphNode* finishedTarget = GetExecTargetFromOutputName(ctx, graph, node, "Finished", &finishedInputPinId);
            if (finishedTarget != nullptr)
            {
                BeginExecDispatch(ctx);
                ExecuteExecChain(ctx, graph, finishedTarget, finishedInputPinId, entity, registry, dt);
            }
        }
    }
}

f32 VisualScriptSystem::EvaluateFloatInput(EntityRuntimeContext& ctx,
                                            Scene::FlowScriptGraph& graph,
                                            Asset::AssetID inputPinId,
                                            ECS::Entity entity,
                                            ECS::Registry& registry)
{
    const Asset::AssetID* outputPinId = FindLinkedOutputPin(ctx, inputPinId);
    if (outputPinId == nullptr)
    {
        const Scene::GraphPin* inputPin = FindCachedPin(ctx, inputPinId);
        if (inputPin != nullptr)
        {
            return inputPin->pinFloat;
        }
        return 0.0f;
    }

    Scene::GraphPin* outputPin = FindCachedPin(ctx, *outputPinId);
    if (outputPin == nullptr)
    {
        return 0.0f;
    }

    Scene::GraphNode* outputNode = FindCachedNode(ctx, outputPin->nodeId);
    if (outputNode == nullptr)
    {
        return 0.0f;
    }

    return EvaluateFloatNode(ctx, graph, *outputNode, entity, registry, outputPin->name.c_str());
}

bool VisualScriptSystem::EvaluateBoolInput(EntityRuntimeContext& ctx,
                                            Scene::FlowScriptGraph& graph,
                                            Asset::AssetID inputPinId,
                                            ECS::Entity entity,
                                            ECS::Registry& registry)
{
    const Asset::AssetID* outputPinId = FindLinkedOutputPin(ctx, inputPinId);
    if (outputPinId == nullptr)
    {
        const Scene::GraphPin* inputPin = FindCachedPin(ctx, inputPinId);
        if (inputPin != nullptr)
        {
            return inputPin->pinBool;
        }
        return false;
    }

    Scene::GraphPin* outputPin = FindCachedPin(ctx, *outputPinId);
    if (outputPin == nullptr)
    {
        return false;
    }

    Scene::GraphNode* outputNode = FindCachedNode(ctx, outputPin->nodeId);
    if (outputNode == nullptr)
    {
        return false;
    }

    return EvaluateBoolNode(ctx, graph, *outputNode, entity, registry);
}

Vec3 VisualScriptSystem::EvaluateVec3Input(EntityRuntimeContext& ctx,
                                            Scene::FlowScriptGraph& graph,
                                            Asset::AssetID inputPinId,
                                            ECS::Entity entity,
                                            ECS::Registry& registry)
{
    const Asset::AssetID* outputPinId = FindLinkedOutputPin(ctx, inputPinId);
    if (outputPinId == nullptr)
    {
        const Scene::GraphPin* inputPin = FindCachedPin(ctx, inputPinId);
        if (inputPin != nullptr)
        {
            return inputPin->pinVec3;
        }
        return Vec3::Zero();
    }

    Scene::GraphPin* outputPin = FindCachedPin(ctx, *outputPinId);
    if (outputPin == nullptr)
    {
        return Vec3::Zero();
    }

    Scene::GraphNode* outputNode = FindCachedNode(ctx, outputPin->nodeId);
    if (outputNode == nullptr)
    {
        return Vec3::Zero();
    }

    return EvaluateVec3Node(ctx, graph, *outputNode, entity, registry);
}

Quat VisualScriptSystem::EvaluateRotationInput(EntityRuntimeContext& ctx,
                                               Scene::FlowScriptGraph& graph,
                                               Asset::AssetID inputPinId,
                                               ECS::Entity entity,
                                               ECS::Registry& registry)
{
    const Asset::AssetID* outputPinId = FindLinkedOutputPin(ctx, inputPinId);
    if (outputPinId == nullptr)
    {
        const Scene::GraphPin* inputPin = FindCachedPin(ctx, inputPinId);
        if (inputPin != nullptr)
        {
            return NormalizeRotationSafe(inputPin->pinRotation);
        }
        return Quat::Identity();
    }

    Scene::GraphPin* outputPin = FindCachedPin(ctx, *outputPinId);
    if (outputPin == nullptr)
    {
        return Quat::Identity();
    }

    Scene::GraphNode* outputNode = FindCachedNode(ctx, outputPin->nodeId);
    if (outputNode == nullptr)
    {
        return Quat::Identity();
    }

    return NormalizeRotationSafe(EvaluateRotationNode(ctx, graph, *outputNode, entity, registry));
}

f32 VisualScriptSystem::EvaluateFloatNode(EntityRuntimeContext& ctx,
                                           Scene::FlowScriptGraph& graph,
                                           Scene::GraphNode& node,
                                           ECS::Entity entity,
                                           ECS::Registry& registry,
                                           const char* outputPinName)
{
    const Scene::FlowScriptNodeType type = FindCachedNodeType(ctx, node);

    switch (type)
    {
        case Scene::FlowScriptNodeType::DeltaTime:
            return m_currentEvalDeltaTime;

        case Scene::FlowScriptNodeType::FixedDeltaTime:
            return m_currentEvalIsFixed ? m_currentEvalDeltaTime : m_lastFixedDeltaTime;

        case Scene::FlowScriptNodeType::ElapsedTime:
            return m_elapsedTime;

        case Scene::FlowScriptNodeType::FrameCount:
            return static_cast<f32>(m_frameCount);

        case Scene::FlowScriptNodeType::FixedTickCount:
            return static_cast<f32>(m_fixedTickCount);

        case Scene::FlowScriptNodeType::Timer:
        {
            EntityRuntimeContext::NodeRuntimeState& state = GetNodeState(ctx, node.id);
            Scene::GraphPin* durationPin = FindInputPin(node, "Duration");
            const f32 duration = std::max(
                (durationPin != nullptr)
                    ? EvaluateFloatInput(ctx, graph, durationPin->id, entity, registry)
                    : 1.0f,
                0.0f);
            const f32 remaining = std::max(duration - state.timerElapsed, 0.0f);
            const f32 progress = (duration > kSmallEpsilon)
                ? Clamp(state.timerElapsed / duration, 0.0f, 1.0f)
                : (state.timerActive ? 0.0f : 1.0f);

            if (outputPinName != nullptr)
            {
                if (std::strcmp(outputPinName, "Elapsed") == 0) { return state.timerElapsed; }
                if (std::strcmp(outputPinName, "Remaining") == 0) { return remaining; }
                if (std::strcmp(outputPinName, "Progress") == 0) { return progress; }
            }
            return state.timerElapsed;
        }

        case Scene::FlowScriptNodeType::LiteralFloat:
            return ParseFloat(node.name.c_str(), 0.0f);

        case Scene::FlowScriptNodeType::GetVariable:
        {
            auto it = ctx.floatVariables.find(node.name);
            if (it != ctx.floatVariables.end())
            {
                return it->second;
            }

            const Scene::FlowScriptVariable* variable = graph.FindVariable(node.name);
            if (variable != nullptr)
            {
                return variable->defaultFloat;
            }

            return 0.0f;
        }

        case Scene::FlowScriptNodeType::GetAnimatorFloat:
        {
            Scene::GraphPin* paramPin = FindInputPin(node, "Parameter Name");
            if (paramPin != nullptr)
            {
                const std::string paramName = EvaluateStringInput(ctx, graph, paramPin->id, entity, registry);
                if (!paramName.empty())
                {
                    const Scene::AnimatorComponent* animator = registry.TryGetComponent<Scene::AnimatorComponent>(entity);
                    if (animator != nullptr)
                    {
                        for (const Scene::AnimatorParameter& param : animator->parameters)
                        {
                            if (param.name == paramName)
                            {
                                switch (param.type)
                                {
                                    case Scene::AnimatorParameterType::Float: return param.floatValue;
                                    case Scene::AnimatorParameterType::Int: return static_cast<f32>(param.intValue);
                                    case Scene::AnimatorParameterType::Bool: return param.boolValue ? 1.0f : 0.0f;
                                    case Scene::AnimatorParameterType::Trigger: return param.triggerArmed ? 1.0f : 0.0f;
                                }
                                return 0.0f;
                            }
                        }
                    }
                }
            }
            return 0.0f;
        }

        case Scene::FlowScriptNodeType::GetAnimatorInt:
        {
            Scene::GraphPin* paramPin = FindInputPin(node, "Parameter Name");
            if (paramPin != nullptr)
            {
                const std::string paramName = EvaluateStringInput(ctx, graph, paramPin->id, entity, registry);
                if (!paramName.empty())
                {
                    const Scene::AnimatorComponent* animator = registry.TryGetComponent<Scene::AnimatorComponent>(entity);
                    if (animator != nullptr)
                    {
                        for (const Scene::AnimatorParameter& param : animator->parameters)
                        {
                            if (param.name == paramName)
                            {
                                switch (param.type)
                                {
                                    case Scene::AnimatorParameterType::Float: return param.floatValue;
                                    case Scene::AnimatorParameterType::Int: return static_cast<f32>(param.intValue);
                                    case Scene::AnimatorParameterType::Bool: return param.boolValue ? 1.0f : 0.0f;
                                    case Scene::AnimatorParameterType::Trigger: return param.triggerArmed ? 1.0f : 0.0f;
                                }
                                return 0.0f;
                            }
                        }
                    }
                }
            }
            return 0.0f;
        }

        case Scene::FlowScriptNodeType::Add:
        {
            Scene::GraphPin* aPin = FindInputPin(node, "A");
            Scene::GraphPin* bPin = FindInputPin(node, "B");
            const f32 a = (aPin != nullptr) ? EvaluateFloatInput(ctx, graph, aPin->id, entity, registry) : 0.0f;
            const f32 b = (bPin != nullptr) ? EvaluateFloatInput(ctx, graph, bPin->id, entity, registry) : 0.0f;
            return a + b;
        }

        case Scene::FlowScriptNodeType::Subtract:
        {
            Scene::GraphPin* aPin = FindInputPin(node, "A");
            Scene::GraphPin* bPin = FindInputPin(node, "B");
            const f32 a = (aPin != nullptr) ? EvaluateFloatInput(ctx, graph, aPin->id, entity, registry) : 0.0f;
            const f32 b = (bPin != nullptr) ? EvaluateFloatInput(ctx, graph, bPin->id, entity, registry) : 0.0f;
            return a - b;
        }

        case Scene::FlowScriptNodeType::Multiply:
        {
            Scene::GraphPin* aPin = FindInputPin(node, "A");
            Scene::GraphPin* bPin = FindInputPin(node, "B");
            const f32 a = (aPin != nullptr) ? EvaluateFloatInput(ctx, graph, aPin->id, entity, registry) : 0.0f;
            const f32 b = (bPin != nullptr) ? EvaluateFloatInput(ctx, graph, bPin->id, entity, registry) : 0.0f;
            return a * b;
        }

        case Scene::FlowScriptNodeType::Divide:
        {
            Scene::GraphPin* aPin = FindInputPin(node, "A");
            Scene::GraphPin* bPin = FindInputPin(node, "B");
            const f32 a = (aPin != nullptr) ? EvaluateFloatInput(ctx, graph, aPin->id, entity, registry) : 0.0f;
            const f32 b = (bPin != nullptr) ? EvaluateFloatInput(ctx, graph, bPin->id, entity, registry) : 0.0f;
            if (std::abs(b) < 1e-6f)
            {
                return 0.0f;
            }
            return a / b;
        }

        case Scene::FlowScriptNodeType::Lerp:
        {
            Scene::GraphPin* aPin = FindInputPin(node, "A");
            Scene::GraphPin* bPin = FindInputPin(node, "B");
            Scene::GraphPin* tPin = FindInputPin(node, "T");
            const f32 a = (aPin != nullptr) ? EvaluateFloatInput(ctx, graph, aPin->id, entity, registry) : 0.0f;
            const f32 b = (bPin != nullptr) ? EvaluateFloatInput(ctx, graph, bPin->id, entity, registry) : 0.0f;
            const f32 t = (tPin != nullptr) ? EvaluateFloatInput(ctx, graph, tPin->id, entity, registry) : 0.0f;
            return a + (b - a) * t;
        }

        case Scene::FlowScriptNodeType::ClampInputVector:
        {
            Scene::GraphPin* forwardPin = FindInputPin(node, "Forward");
            Scene::GraphPin* rightPin = FindInputPin(node, "Right");
            Scene::GraphPin* maxLenPin = FindInputPin(node, "Max Length");
            const f32 forward = (forwardPin != nullptr)
                ? EvaluateFloatInput(ctx, graph, forwardPin->id, entity, registry)
                : 0.0f;
            const f32 right = (rightPin != nullptr)
                ? EvaluateFloatInput(ctx, graph, rightPin->id, entity, registry)
                : 0.0f;
            const f32 maxLen = (maxLenPin != nullptr)
                ? EvaluateFloatInput(ctx, graph, maxLenPin->id, entity, registry)
                : 1.0f;
            const f32 len = std::sqrt(forward * forward + right * right);
            const f32 clampedLen = len > maxLen ? maxLen : len;
            const f32 scale = (len > 1e-6f && len > maxLen) ? (maxLen / len) : 1.0f;
            const f32 clampedForward = forward * scale;
            const f32 clampedRight = right * scale;

            if (outputPinName != nullptr)
            {
                if (std::strcmp(outputPinName, "Forward") == 0) { return clampedForward; }
                if (std::strcmp(outputPinName, "Right") == 0) { return clampedRight; }
                if (std::strcmp(outputPinName, "Magnitude") == 0) { return clampedLen; }
            }
            return clampedForward;
        }

        case Scene::FlowScriptNodeType::BreakVector:
        case Scene::FlowScriptNodeType::BreakRotation:
        {
            const char* inputName = (type == Scene::FlowScriptNodeType::BreakRotation) ? "Rotation" : "Vector";
            Scene::GraphPin* vecPin = FindInputPin(node, inputName);
            const Vec3 value = (vecPin != nullptr)
                ? EvaluateVec3Input(ctx, graph, vecPin->id, entity, registry)
                : Vec3::Zero();

            if (outputPinName != nullptr)
            {
                if (std::strcmp(outputPinName, "X") == 0) { return value.x; }
                if (std::strcmp(outputPinName, "Y") == 0) { return value.y; }
                if (std::strcmp(outputPinName, "Z") == 0) { return value.z; }
            }
            return value.x;
        }

        case Scene::FlowScriptNodeType::BreakRotationQuaternion:
        {
            Scene::GraphPin* rotationPin = FindInputPin(node, "Rotation");
            const Quat rotation = (rotationPin != nullptr)
                ? NormalizeRotationSafe(EvaluateRotationInput(ctx, graph, rotationPin->id, entity, registry))
                : Quat::Identity();

            if (outputPinName != nullptr)
            {
                if (std::strcmp(outputPinName, "X") == 0) { return rotation.x; }
                if (std::strcmp(outputPinName, "Y") == 0) { return rotation.y; }
                if (std::strcmp(outputPinName, "Z") == 0) { return rotation.z; }
                if (std::strcmp(outputPinName, "W") == 0) { return rotation.w; }
            }
            return rotation.x;
        }

        case Scene::FlowScriptNodeType::GetInputActionValue:
        {
            Scene::GraphPin* namePin = FindInputPin(node, "Action Name");
            if (namePin == nullptr) { return 0.0f; }
            const std::string actionName = EvaluateStringInput(ctx, graph, namePin->id, entity, registry);
            if (actionName.empty()) { return 0.0f; }
            if (m_world == nullptr) { return 0.0f; }
            const Gameplay::InputActionState* state = m_world->InputActions().FindAction(StringId(actionName.c_str()));
            if (state == nullptr) { return 0.0f; }
            return state->value;
        }

        case Scene::FlowScriptNodeType::Abs:
        {
            Scene::GraphPin* xPin = FindInputPin(node, "X");
            const f32 x = (xPin != nullptr) ? EvaluateFloatInput(ctx, graph, xPin->id, entity, registry) : 0.0f;
            return std::abs(x);
        }

        case Scene::FlowScriptNodeType::Min:
        {
            Scene::GraphPin* aPin = FindInputPin(node, "A");
            Scene::GraphPin* bPin = FindInputPin(node, "B");
            const f32 a = (aPin != nullptr) ? EvaluateFloatInput(ctx, graph, aPin->id, entity, registry) : 0.0f;
            const f32 b = (bPin != nullptr) ? EvaluateFloatInput(ctx, graph, bPin->id, entity, registry) : 0.0f;
            return std::min(a, b);
        }

        case Scene::FlowScriptNodeType::Max:
        {
            Scene::GraphPin* aPin = FindInputPin(node, "A");
            Scene::GraphPin* bPin = FindInputPin(node, "B");
            const f32 a = (aPin != nullptr) ? EvaluateFloatInput(ctx, graph, aPin->id, entity, registry) : 0.0f;
            const f32 b = (bPin != nullptr) ? EvaluateFloatInput(ctx, graph, bPin->id, entity, registry) : 0.0f;
            return std::max(a, b);
        }

        case Scene::FlowScriptNodeType::Clamp:
        {
            Scene::GraphPin* valuePin = FindInputPin(node, "Value");
            Scene::GraphPin* minPin   = FindInputPin(node, "Min");
            Scene::GraphPin* maxPin   = FindInputPin(node, "Max");
            const f32 value  = (valuePin != nullptr) ? EvaluateFloatInput(ctx, graph, valuePin->id, entity, registry) : 0.0f;
            const f32 minVal = (minPin   != nullptr) ? EvaluateFloatInput(ctx, graph, minPin->id,   entity, registry) : 0.0f;
            const f32 maxVal = (maxPin   != nullptr) ? EvaluateFloatInput(ctx, graph, maxPin->id,   entity, registry) : 1.0f;
            return Clamp(value, minVal, maxVal);
        }

        case Scene::FlowScriptNodeType::Sin:
        {
            Scene::GraphPin* degPin = FindInputPin(node, "Degrees");
            const f32 deg = (degPin != nullptr) ? EvaluateFloatInput(ctx, graph, degPin->id, entity, registry) : 0.0f;
            return std::sin(DegToRad(deg));
        }

        case Scene::FlowScriptNodeType::Cos:
        {
            Scene::GraphPin* degPin = FindInputPin(node, "Degrees");
            const f32 deg = (degPin != nullptr) ? EvaluateFloatInput(ctx, graph, degPin->id, entity, registry) : 0.0f;
            return std::cos(DegToRad(deg));
        }

        case Scene::FlowScriptNodeType::Sqrt:
        {
            Scene::GraphPin* xPin = FindInputPin(node, "X");
            const f32 x = (xPin != nullptr) ? EvaluateFloatInput(ctx, graph, xPin->id, entity, registry) : 0.0f;
            return (x >= 0.0f) ? std::sqrt(x) : 0.0f;
        }

        case Scene::FlowScriptNodeType::Pow:
        {
            Scene::GraphPin* basePin = FindInputPin(node, "Base");
            Scene::GraphPin* expPin  = FindInputPin(node, "Exp");
            const f32 base = (basePin != nullptr) ? EvaluateFloatInput(ctx, graph, basePin->id, entity, registry) : 0.0f;
            const f32 exp  = (expPin  != nullptr) ? EvaluateFloatInput(ctx, graph, expPin->id,  entity, registry) : 1.0f;
            return std::pow(base, exp);
        }

        case Scene::FlowScriptNodeType::Modulo:
        {
            Scene::GraphPin* aPin = FindInputPin(node, "A");
            Scene::GraphPin* bPin = FindInputPin(node, "B");
            const f32 a = (aPin != nullptr) ? EvaluateFloatInput(ctx, graph, aPin->id, entity, registry) : 0.0f;
            const f32 b = (bPin != nullptr) ? EvaluateFloatInput(ctx, graph, bPin->id, entity, registry) : 1.0f;
            return (std::abs(b) > 1e-6f) ? std::fmod(a, b) : 0.0f;
        }

        case Scene::FlowScriptNodeType::Round:
        {
            Scene::GraphPin* xPin = FindInputPin(node, "X");
            const f32 x = (xPin != nullptr) ? EvaluateFloatInput(ctx, graph, xPin->id, entity, registry) : 0.0f;
            return std::round(x);
        }

        case Scene::FlowScriptNodeType::Floor:
        {
            Scene::GraphPin* xPin = FindInputPin(node, "X");
            const f32 x = (xPin != nullptr) ? EvaluateFloatInput(ctx, graph, xPin->id, entity, registry) : 0.0f;
            return std::floor(x);
        }

        case Scene::FlowScriptNodeType::Ceil:
        {
            Scene::GraphPin* xPin = FindInputPin(node, "X");
            const f32 x = (xPin != nullptr) ? EvaluateFloatInput(ctx, graph, xPin->id, entity, registry) : 0.0f;
            return std::ceil(x);
        }

        case Scene::FlowScriptNodeType::NegateFloat:
        {
            Scene::GraphPin* xPin = FindInputPin(node, "X");
            const f32 x = (xPin != nullptr) ? EvaluateFloatInput(ctx, graph, xPin->id, entity, registry) : 0.0f;
            return -x;
        }

        case Scene::FlowScriptNodeType::Dot:
        {
            Scene::GraphPin* aPin = FindInputPin(node, "A");
            Scene::GraphPin* bPin = FindInputPin(node, "B");
            const Vec3 a = (aPin != nullptr) ? EvaluateVec3Input(ctx, graph, aPin->id, entity, registry) : Vec3::Zero();
            const Vec3 b = (bPin != nullptr) ? EvaluateVec3Input(ctx, graph, bPin->id, entity, registry) : Vec3::Zero();
            return a.Dot(b);
        }

        case Scene::FlowScriptNodeType::VectorLength:
        {
            Scene::GraphPin* vecPin = FindInputPin(node, "Vector");
            const Vec3 v = (vecPin != nullptr) ? EvaluateVec3Input(ctx, graph, vecPin->id, entity, registry) : Vec3::Zero();
            return v.Length();
        }

        case Scene::FlowScriptNodeType::Distance:
        {
            Scene::GraphPin* aPin = FindInputPin(node, "A");
            Scene::GraphPin* bPin = FindInputPin(node, "B");
            const Vec3 a = (aPin != nullptr) ? EvaluateVec3Input(ctx, graph, aPin->id, entity, registry) : Vec3::Zero();
            const Vec3 b = (bPin != nullptr) ? EvaluateVec3Input(ctx, graph, bPin->id, entity, registry) : Vec3::Zero();
            const Vec3 diff = b - a;
            return diff.Length();
        }

        case Scene::FlowScriptNodeType::LiteralInt:
        {
            // Integer value stored as float in the output pin
            Scene::GraphPin* valuePin = FindOutputPin(node, "Value");
            return (valuePin != nullptr) ? std::floor(valuePin->pinFloat) : 0.0f;
        }

        case Scene::FlowScriptNodeType::FloatToInt:
        {
            Scene::GraphPin* valuePin = FindInputPin(node, "Value");
            const f32 value = (valuePin != nullptr) ? EvaluateFloatInput(ctx, graph, valuePin->id, entity, registry) : 0.0f;
            return static_cast<f32>(static_cast<i32>(value));
        }

        case Scene::FlowScriptNodeType::IntToFloat:
        {
            Scene::GraphPin* valuePin = FindInputPin(node, "Value");
            return (valuePin != nullptr) ? EvaluateFloatInput(ctx, graph, valuePin->id, entity, registry) : 0.0f;
        }

        case Scene::FlowScriptNodeType::BoolToFloat:
        {
            Scene::GraphPin* valuePin = FindInputPin(node, "Value");
            const bool value = (valuePin != nullptr) ? EvaluateBoolInput(ctx, graph, valuePin->id, entity, registry) : false;
            return value ? 1.0f : 0.0f;
        }

        case Scene::FlowScriptNodeType::ForLoop:
        {
            // Returns the current iteration index stored during exec-chain evaluation
            return GetNodeState(ctx, node.id).forLoopCurrentIndex;
        }

        case Scene::FlowScriptNodeType::GetHealth:
        {
            Scene::GraphPin* entityPin = FindInputPin(node, "Entity");
            const ECS::Entity target = (entityPin != nullptr)
                ? EvaluateObjectInput(ctx, graph, entityPin->id, entity, registry)
                : entity;
            const Gameplay::HealthComponent* health = registry.TryGetComponent<Gameplay::HealthComponent>(target);
            if (health == nullptr) { return 0.0f; }
            if (outputPinName != nullptr && std::strcmp(outputPinName, "Max") == 0)
            {
                return health->max;
            }
            return health->current;
        }

        default:
            return 0.0f;
    }
}

bool VisualScriptSystem::EvaluateBoolNode(EntityRuntimeContext& ctx,
                                           Scene::FlowScriptGraph& graph,
                                           Scene::GraphNode& node,
                                           ECS::Entity entity,
                                           ECS::Registry& registry)
{
    const Scene::FlowScriptNodeType type = FindCachedNodeType(ctx, node);

    switch (type)
    {
        case Scene::FlowScriptNodeType::LiteralBool:
            return ParseBool(node.name.c_str(), false);

        case Scene::FlowScriptNodeType::Compare:
        {
            Scene::GraphPin* aPin = FindInputPin(node, "A");
            Scene::GraphPin* bPin = FindInputPin(node, "B");
            const f32 a = (aPin != nullptr) ? EvaluateFloatInput(ctx, graph, aPin->id, entity, registry) : 0.0f;
            const f32 b = (bPin != nullptr) ? EvaluateFloatInput(ctx, graph, bPin->id, entity, registry) : 0.0f;
            return a > b;
        }

        case Scene::FlowScriptNodeType::GetAnimatorBool:
        {
            Scene::GraphPin* paramPin = FindInputPin(node, "Parameter Name");
            if (paramPin != nullptr)
            {
                const std::string paramName = EvaluateStringInput(ctx, graph, paramPin->id, entity, registry);
                if (!paramName.empty())
                {
                    const Scene::AnimatorComponent* animator = registry.TryGetComponent<Scene::AnimatorComponent>(entity);
                    if (animator != nullptr)
                    {
                        for (const Scene::AnimatorParameter& param : animator->parameters)
                        {
                            if (param.name == paramName)
                            {
                                switch (param.type)
                                {
                                    case Scene::AnimatorParameterType::Float: return param.floatValue != 0.0f;
                                    case Scene::AnimatorParameterType::Int: return param.intValue != 0;
                                    case Scene::AnimatorParameterType::Bool: return param.boolValue;
                                    case Scene::AnimatorParameterType::Trigger: return param.triggerArmed;
                                }
                                return false;
                            }
                        }
                    }
                }
            }
            return false;
        }

        case Scene::FlowScriptNodeType::GetInputActionPressed:
        {
            Scene::GraphPin* namePin = FindInputPin(node, "Action Name");
            if (namePin == nullptr) { return false; }
            const std::string actionName = EvaluateStringInput(ctx, graph, namePin->id, entity, registry);
            if (actionName.empty()) { return false; }
            if (m_world == nullptr) { return false; }
            const Gameplay::InputActionState* state = m_world->InputActions().FindAction(StringId(actionName.c_str()));
            if (state == nullptr) { return false; }
            return state->IsPressed();
        }

        case Scene::FlowScriptNodeType::GetInputActionHeld:
        {
            Scene::GraphPin* namePin = FindInputPin(node, "Action Name");
            if (namePin == nullptr) { return false; }
            const std::string actionName = EvaluateStringInput(ctx, graph, namePin->id, entity, registry);
            if (actionName.empty()) { return false; }
            if (m_world == nullptr) { return false; }
            const Gameplay::InputActionState* state = m_world->InputActions().FindAction(StringId(actionName.c_str()));
            if (state == nullptr) { return false; }
            return state->IsHeld();
        }

        case Scene::FlowScriptNodeType::GetCharacterGrounded:
        {
            const Gameplay::CharacterControllerComponent* cc = registry.TryGetComponent<Gameplay::CharacterControllerComponent>(entity);
            if (cc == nullptr) { return false; }
            return cc->grounded;
        }

        case Scene::FlowScriptNodeType::GetEntityActive:
        {
            Scene::GraphPin* entityPin = FindInputPin(node, "Entity");
            const ECS::Entity target = (entityPin != nullptr)
                ? EvaluateObjectInput(ctx, graph, entityPin->id, entity, registry)
                : entity;
            const Scene::ActiveComponent* activeComp = registry.TryGetComponent<Scene::ActiveComponent>(target);
            return (activeComp != nullptr) ? activeComp->active : true;
        }

        case Scene::FlowScriptNodeType::FlipFlop:
        {
            // "Is A" output pin — reflects the current state after the last flip
            return GetNodeState(ctx, node.id).flipFlopIsA;
        }

        default:
            return false;
    }
}

Vec3 VisualScriptSystem::EvaluateVec3Node(EntityRuntimeContext& ctx,
                                            Scene::FlowScriptGraph& graph,
                                            Scene::GraphNode& node,
                                            ECS::Entity entity,
                                            ECS::Registry& registry)
{
    const Scene::FlowScriptNodeType type = FindCachedNodeType(ctx, node);

    switch (type)
    {
        case Scene::FlowScriptNodeType::ForwardVector:
            return Vec3::Forward();

        case Scene::FlowScriptNodeType::RightVector:
            return Vec3::Right();

        case Scene::FlowScriptNodeType::UpVector:
            return Vec3::Up();

        case Scene::FlowScriptNodeType::GetPosition:
        {
            Scene::GraphPin* entityPin = FindInputPin(node, "Entity");
            const ECS::Entity target = (entityPin != nullptr)
                ? EvaluateObjectInput(ctx, graph, entityPin->id, entity, registry)
                : entity;
            Scene::TransformComponent* transform = registry.TryGetComponent<Scene::TransformComponent>(target);
            if (transform == nullptr) { return Vec3::Zero(); }

            Scene::GraphPin* localPin = FindInputPin(node, "Local");
            const bool useLocal = (localPin == nullptr || !HasIncomingLink(ctx, localPin->id))
                ? true
                : EvaluateBoolInput(ctx, graph, localPin->id, entity, registry);
            return useLocal ? transform->localPosition : transform->worldMatrix.GetTranslation();
        }

        case Scene::FlowScriptNodeType::GetRotation:
        {
            Scene::GraphPin* entityPin = FindInputPin(node, "Entity");
            const ECS::Entity target = (entityPin != nullptr)
                ? EvaluateObjectInput(ctx, graph, entityPin->id, entity, registry)
                : entity;
            Scene::TransformComponent* transform = registry.TryGetComponent<Scene::TransformComponent>(target);
            if (transform == nullptr) { return Vec3::Zero(); }

            Scene::GraphPin* localPin = FindInputPin(node, "Local");
            const bool useLocal = (localPin == nullptr || !HasIncomingLink(ctx, localPin->id))
                ? true
                : EvaluateBoolInput(ctx, graph, localPin->id, entity, registry);
            if (useLocal) { return QuatToEulerVec3(transform->localRotation); }

            return QuatToEulerVec3(GetWorldRotation(registry, target));
        }

        case Scene::FlowScriptNodeType::GetScale:
        {
            Scene::GraphPin* entityPin = FindInputPin(node, "Entity");
            const ECS::Entity target = (entityPin != nullptr)
                ? EvaluateObjectInput(ctx, graph, entityPin->id, entity, registry)
                : entity;
            Scene::TransformComponent* transform = registry.TryGetComponent<Scene::TransformComponent>(target);
            if (transform == nullptr) { return Vec3::One(); }

            Scene::GraphPin* localPin = FindInputPin(node, "Local");
            const bool useLocal = (localPin == nullptr || !HasIncomingLink(ctx, localPin->id))
                ? true
                : EvaluateBoolInput(ctx, graph, localPin->id, entity, registry);
            return useLocal ? transform->localScale : transform->worldMatrix.GetScale();
        }

        case Scene::FlowScriptNodeType::MoveTowards:
        {
            Scene::GraphPin* currentPin = FindInputPin(node, "Current");
            Scene::GraphPin* targetPin = FindInputPin(node, "Target");
            Scene::GraphPin* maxDeltaPin = FindInputPin(node, "Max Delta");
            const Vec3 current = (currentPin != nullptr)
                ? EvaluateVec3Input(ctx, graph, currentPin->id, entity, registry)
                : Vec3::Zero();
            const Vec3 target = (targetPin != nullptr)
                ? EvaluateVec3Input(ctx, graph, targetPin->id, entity, registry)
                : Vec3::Zero();
            const f32 maxDelta = std::max(
                (maxDeltaPin != nullptr)
                    ? EvaluateFloatInput(ctx, graph, maxDeltaPin->id, entity, registry)
                    : 1.0f,
                0.0f);
            return MoveTowards(current, target, maxDelta);
        }

        case Scene::FlowScriptNodeType::GetLocalForward:
        case Scene::FlowScriptNodeType::GetLocalRight:
        case Scene::FlowScriptNodeType::GetLocalUp:
        case Scene::FlowScriptNodeType::GetWorldForward:
        case Scene::FlowScriptNodeType::GetWorldRight:
        case Scene::FlowScriptNodeType::GetWorldUp:
        {
            Scene::GraphPin* entityPin = FindInputPin(node, "Entity");
            const ECS::Entity target = (entityPin != nullptr)
                ? EvaluateObjectInput(ctx, graph, entityPin->id, entity, registry)
                : entity;
            const Scene::TransformComponent* transform = registry.TryGetComponent<Scene::TransformComponent>(target);
            if (transform == nullptr) { return Vec3::Zero(); }

            const bool world =
                type == Scene::FlowScriptNodeType::GetWorldForward
                || type == Scene::FlowScriptNodeType::GetWorldRight
                || type == Scene::FlowScriptNodeType::GetWorldUp;
            const Quat rotation = world
                ? GetWorldRotation(registry, target)
                : NormalizeRotationSafe(transform->localRotation);

            if (type == Scene::FlowScriptNodeType::GetLocalRight || type == Scene::FlowScriptNodeType::GetWorldRight)
            {
                return rotation.GetRight().NormalizedSafe();
            }
            if (type == Scene::FlowScriptNodeType::GetLocalUp || type == Scene::FlowScriptNodeType::GetWorldUp)
            {
                return rotation.GetUp().NormalizedSafe();
            }
            return rotation.GetForward().NormalizedSafe();
        }

        case Scene::FlowScriptNodeType::MakeVector:
        case Scene::FlowScriptNodeType::MakeRotation:
        {
            Scene::GraphPin* xPin = FindInputPin(node, "X");
            Scene::GraphPin* yPin = FindInputPin(node, "Y");
            Scene::GraphPin* zPin = FindInputPin(node, "Z");
            const f32 x = (xPin != nullptr) ? EvaluateFloatInput(ctx, graph, xPin->id, entity, registry) : 0.0f;
            const f32 y = (yPin != nullptr) ? EvaluateFloatInput(ctx, graph, yPin->id, entity, registry) : 0.0f;
            const f32 z = (zPin != nullptr) ? EvaluateFloatInput(ctx, graph, zPin->id, entity, registry) : 0.0f;
            return Vec3(x, y, z);
        }

        case Scene::FlowScriptNodeType::AddVector:
        {
            Scene::GraphPin* aPin = FindInputPin(node, "A");
            Scene::GraphPin* bPin = FindInputPin(node, "B");
            const Vec3 a = (aPin != nullptr) ? EvaluateVec3Input(ctx, graph, aPin->id, entity, registry) : Vec3::Zero();
            const Vec3 b = (bPin != nullptr) ? EvaluateVec3Input(ctx, graph, bPin->id, entity, registry) : Vec3::Zero();
            return a + b;
        }

        case Scene::FlowScriptNodeType::SubtractVector:
        {
            Scene::GraphPin* aPin = FindInputPin(node, "A");
            Scene::GraphPin* bPin = FindInputPin(node, "B");
            const Vec3 a = (aPin != nullptr) ? EvaluateVec3Input(ctx, graph, aPin->id, entity, registry) : Vec3::Zero();
            const Vec3 b = (bPin != nullptr) ? EvaluateVec3Input(ctx, graph, bPin->id, entity, registry) : Vec3::Zero();
            return a - b;
        }

        case Scene::FlowScriptNodeType::ScaleVector:
        {
            Scene::GraphPin* vecPin   = FindInputPin(node, "Vector");
            Scene::GraphPin* scalePin = FindInputPin(node, "Scale");
            const Vec3 vec   = (vecPin   != nullptr) ? EvaluateVec3Input(ctx,  graph, vecPin->id,   entity, registry) : Vec3::Zero();
            const f32  scale = (scalePin != nullptr) ? EvaluateFloatInput(ctx, graph, scalePin->id, entity, registry) : 1.0f;
            return vec * scale;
        }

        case Scene::FlowScriptNodeType::NegateVector:
        {
            Scene::GraphPin* vecPin = FindInputPin(node, "Vector");
            const Vec3 v = (vecPin != nullptr) ? EvaluateVec3Input(ctx, graph, vecPin->id, entity, registry) : Vec3::Zero();
            return -v;
        }

        case Scene::FlowScriptNodeType::LerpVector:
        {
            Scene::GraphPin* aPin = FindInputPin(node, "A");
            Scene::GraphPin* bPin = FindInputPin(node, "B");
            Scene::GraphPin* tPin = FindInputPin(node, "T");
            const Vec3 a = (aPin != nullptr) ? EvaluateVec3Input(ctx,  graph, aPin->id, entity, registry) : Vec3::Zero();
            const Vec3 b = (bPin != nullptr) ? EvaluateVec3Input(ctx,  graph, bPin->id, entity, registry) : Vec3::Zero();
            const f32  t = (tPin != nullptr) ? EvaluateFloatInput(ctx, graph, tPin->id, entity, registry) : 0.0f;
            return a + (b - a) * Clamp(t, 0.0f, 1.0f);
        }

        case Scene::FlowScriptNodeType::Cross:
        {
            Scene::GraphPin* aPin = FindInputPin(node, "A");
            Scene::GraphPin* bPin = FindInputPin(node, "B");
            const Vec3 a = (aPin != nullptr) ? EvaluateVec3Input(ctx, graph, aPin->id, entity, registry) : Vec3::Zero();
            const Vec3 b = (bPin != nullptr) ? EvaluateVec3Input(ctx, graph, bPin->id, entity, registry) : Vec3::Zero();
            return a.Cross(b);
        }

        case Scene::FlowScriptNodeType::NormalizeVector:
        {
            Scene::GraphPin* vecPin = FindInputPin(node, "Vector");
            const Vec3 v = (vecPin != nullptr) ? EvaluateVec3Input(ctx, graph, vecPin->id, entity, registry) : Vec3::Zero();
            return v.NormalizedSafe();
        }

        case Scene::FlowScriptNodeType::GetVelocity:
        {
            Scene::GraphPin* entityPin = FindInputPin(node, "Entity");
            const ECS::Entity target = (entityPin != nullptr)
                ? EvaluateObjectInput(ctx, graph, entityPin->id, entity, registry)
                : entity;
            const Physics::PhysicsBodyComponent* body = registry.TryGetComponent<Physics::PhysicsBodyComponent>(target);
            if (body == nullptr) { return Vec3::Zero(); }
            return Vec3(body->velocity.x, body->velocity.y, body->velocity.z);
        }

        default:
            return Vec3::Zero();
    }
}

Quat VisualScriptSystem::EvaluateRotationNode(EntityRuntimeContext& ctx,
                                              Scene::FlowScriptGraph& graph,
                                              Scene::GraphNode& node,
                                              ECS::Entity entity,
                                              ECS::Registry& registry)
{
    const Scene::FlowScriptNodeType type = FindCachedNodeType(ctx, node);

    switch (type)
    {
        case Scene::FlowScriptNodeType::GetRotationQuaternion:
        {
            Scene::GraphPin* entityPin = FindInputPin(node, "Entity");
            const ECS::Entity target = (entityPin != nullptr)
                ? EvaluateObjectInput(ctx, graph, entityPin->id, entity, registry)
                : entity;
            Scene::TransformComponent* transform = registry.TryGetComponent<Scene::TransformComponent>(target);
            if (transform == nullptr) { return Quat::Identity(); }

            Scene::GraphPin* localPin = FindInputPin(node, "Local");
            const bool useLocal = (localPin == nullptr || !HasIncomingLink(ctx, localPin->id))
                ? true
                : EvaluateBoolInput(ctx, graph, localPin->id, entity, registry);

            return useLocal ? NormalizeRotationSafe(transform->localRotation) : GetWorldRotation(registry, target);
        }

        case Scene::FlowScriptNodeType::MakeQuaternionFromAxisAngle:
        {
            Scene::GraphPin* axisPin = FindInputPin(node, "Axis");
            Scene::GraphPin* anglePin = FindInputPin(node, "Angle Degrees");
            const Vec3 axis = (axisPin != nullptr)
                ? EvaluateVec3Input(ctx, graph, axisPin->id, entity, registry)
                : Vec3::Up();
            const f32 angleDegrees = (anglePin != nullptr)
                ? EvaluateFloatInput(ctx, graph, anglePin->id, entity, registry)
                : 0.0f;
            return AxisAngleDegreesToQuat(axis, angleDegrees);
        }

        case Scene::FlowScriptNodeType::MakeQuaternionFromEuler:
        {
            Scene::GraphPin* eulerPin = FindInputPin(node, "Euler Degrees");
            const Vec3 euler = (eulerPin != nullptr)
                ? EvaluateVec3Input(ctx, graph, eulerPin->id, entity, registry)
                : Vec3::Zero();
            return EulerVec3ToQuat(euler);
        }

        case Scene::FlowScriptNodeType::QuaternionMultiply:
        {
            Scene::GraphPin* aPin = FindInputPin(node, "A");
            Scene::GraphPin* bPin = FindInputPin(node, "B");
            const Quat a = (aPin != nullptr)
                ? EvaluateRotationInput(ctx, graph, aPin->id, entity, registry)
                : Quat::Identity();
            const Quat b = (bPin != nullptr)
                ? EvaluateRotationInput(ctx, graph, bPin->id, entity, registry)
                : Quat::Identity();
            return NormalizeRotationSafe(a * b);
        }

        case Scene::FlowScriptNodeType::NormalizeQuaternion:
        {
            Scene::GraphPin* rotationPin = FindInputPin(node, "Rotation");
            return (rotationPin != nullptr)
                ? NormalizeRotationSafe(EvaluateRotationInput(ctx, graph, rotationPin->id, entity, registry))
                : Quat::Identity();
        }

        case Scene::FlowScriptNodeType::MakeRotationQuaternion:
        {
            Scene::GraphPin* xPin = FindInputPin(node, "X");
            Scene::GraphPin* yPin = FindInputPin(node, "Y");
            Scene::GraphPin* zPin = FindInputPin(node, "Z");
            Scene::GraphPin* wPin = FindInputPin(node, "W");
            const f32 x = (xPin != nullptr) ? EvaluateFloatInput(ctx, graph, xPin->id, entity, registry) : 0.0f;
            const f32 y = (yPin != nullptr) ? EvaluateFloatInput(ctx, graph, yPin->id, entity, registry) : 0.0f;
            const f32 z = (zPin != nullptr) ? EvaluateFloatInput(ctx, graph, zPin->id, entity, registry) : 0.0f;
            const f32 w = (wPin != nullptr) ? EvaluateFloatInput(ctx, graph, wPin->id, entity, registry) : 1.0f;
            return NormalizeRotationSafe(Quat(x, y, z, w));
        }

        case Scene::FlowScriptNodeType::SlerpRotation:
        {
            Scene::GraphPin* aPin = FindInputPin(node, "A");
            Scene::GraphPin* bPin = FindInputPin(node, "B");
            Scene::GraphPin* tPin = FindInputPin(node, "T");
            const Quat a = (aPin != nullptr)
                ? EvaluateRotationInput(ctx, graph, aPin->id, entity, registry)
                : Quat::Identity();
            const Quat b = (bPin != nullptr)
                ? EvaluateRotationInput(ctx, graph, bPin->id, entity, registry)
                : Quat::Identity();
            const f32 t = (tPin != nullptr)
                ? Clamp(EvaluateFloatInput(ctx, graph, tPin->id, entity, registry), 0.0f, 1.0f)
                : 0.0f;
            return SlerpRotationSafe(a, b, t);
        }

        case Scene::FlowScriptNodeType::RotateTowards:
        {
            Scene::GraphPin* currentPin = FindInputPin(node, "Current");
            Scene::GraphPin* targetPin = FindInputPin(node, "Target");
            Scene::GraphPin* maxDeltaPin = FindInputPin(node, "Max Degrees Delta");
            const Quat current = (currentPin != nullptr)
                ? EvaluateRotationInput(ctx, graph, currentPin->id, entity, registry)
                : Quat::Identity();
            const Quat target = (targetPin != nullptr)
                ? EvaluateRotationInput(ctx, graph, targetPin->id, entity, registry)
                : Quat::Identity();
            const f32 maxDegreesDelta = std::max(
                (maxDeltaPin != nullptr)
                    ? EvaluateFloatInput(ctx, graph, maxDeltaPin->id, entity, registry)
                    : 90.0f,
                0.0f);
            return RotateTowards(current, target, maxDegreesDelta);
        }

        case Scene::FlowScriptNodeType::LookAtRotation:
        {
            Scene::GraphPin* fromPin = FindInputPin(node, "From");
            Scene::GraphPin* targetPin = FindInputPin(node, "Target");
            Scene::GraphPin* upPin = FindInputPin(node, "Up");
            const Vec3 from = (fromPin != nullptr)
                ? EvaluateVec3Input(ctx, graph, fromPin->id, entity, registry)
                : Vec3::Zero();
            const Vec3 target = (targetPin != nullptr)
                ? EvaluateVec3Input(ctx, graph, targetPin->id, entity, registry)
                : Vec3::Forward();
            const Vec3 up = (upPin != nullptr)
                ? EvaluateVec3Input(ctx, graph, upPin->id, entity, registry)
                : Vec3::Up();
            return MakeLookAtRotation(from, target, up);
        }

        case Scene::FlowScriptNodeType::QuaternionInverse:
        {
            Scene::GraphPin* rotPin = FindInputPin(node, "Rotation");
            const Quat q = (rotPin != nullptr)
                ? EvaluateRotationInput(ctx, graph, rotPin->id, entity, registry)
                : Quat::Identity();
            return NormalizeRotationSafe(glm::inverse(q.Glm()));
        }

        default:
            return Quat::Identity();
    }
}

ECS::Entity VisualScriptSystem::EvaluateObjectInput(EntityRuntimeContext& ctx,
                                                     Scene::FlowScriptGraph& graph,
                                                     Asset::AssetID inputPinId,
                                                     ECS::Entity selfEntity,
                                                     ECS::Registry& registry)
{
    const Asset::AssetID* outputPinId = FindLinkedOutputPin(ctx, inputPinId);
    if (outputPinId == nullptr)
    {
        return selfEntity;
    }

    Scene::GraphPin* outputPin = FindCachedPin(ctx, *outputPinId);
    if (outputPin == nullptr)
    {
        return selfEntity;
    }

    Scene::GraphNode* outputNode = FindCachedNode(ctx, outputPin->nodeId);
    if (outputNode == nullptr)
    {
        return selfEntity;
    }

    return EvaluateObjectNode(ctx, graph, *outputNode, selfEntity, registry);
}

ECS::Entity VisualScriptSystem::EvaluateObjectNode(EntityRuntimeContext& ctx,
                                                    Scene::FlowScriptGraph& graph,
                                                    Scene::GraphNode& node,
                                                    ECS::Entity selfEntity,
                                                    ECS::Registry& registry)
{
    (void)ctx;
    (void)graph;
    const Scene::FlowScriptNodeType type = FindCachedNodeType(ctx, node);

    switch (type)
    {
        case Scene::FlowScriptNodeType::Self:
            return selfEntity;

        case Scene::FlowScriptNodeType::GetEntityByTag:
        {
            Scene::GraphPin* namePin = FindInputPin(node, "Tag Name");
            if (namePin == nullptr) { return ECS::Entity::Invalid(); }
            const std::string tagName = EvaluateStringInput(ctx, graph, namePin->id, selfEntity, registry);
            if (tagName.empty()) { return ECS::Entity::Invalid(); }

            ECS::Query<ECS::Read<Gameplay::GameplayTagSetComponent>> query(registry);
            ECS::Entity result = ECS::Entity::Invalid();
            query.ForEachWithEntity([&](ECS::Entity e, const Gameplay::GameplayTagSetComponent& tagSet)
            {
                if (!result.IsValid() && tagSet.HasTag(Gameplay::GameplayTagRegistry::Get(), tagName))
                {
                    result = e;
                }
            });
            return result;
        }

        case Scene::FlowScriptNodeType::GetEntityByName:
        {
            Scene::GraphPin* namePin = FindInputPin(node, "Name");
            if (namePin == nullptr) { return ECS::Entity::Invalid(); }
            const std::string searchName = EvaluateStringInput(ctx, graph, namePin->id, selfEntity, registry);
            if (searchName.empty()) { return ECS::Entity::Invalid(); }

            ECS::Query<ECS::Read<Scene::NameComponent>> nameQuery(registry);
            ECS::Entity result = ECS::Entity::Invalid();
            nameQuery.ForEachWithEntity([&](ECS::Entity e, const Scene::NameComponent& nameComp)
            {
                if (!result.IsValid() && nameComp.name == searchName)
                {
                    result = e;
                }
            });
            return result;
        }

        case Scene::FlowScriptNodeType::GetParentEntity:
        {
            Scene::GraphPin* entityPin = FindInputPin(node, "Entity");
            const ECS::Entity target = (entityPin != nullptr)
                ? EvaluateObjectInput(ctx, graph, entityPin->id, selfEntity, registry)
                : selfEntity;
            const Scene::TransformComponent* tx = registry.TryGetComponent<Scene::TransformComponent>(target);
            if (tx == nullptr || !tx->parent.IsValid()) { return ECS::Entity::Invalid(); }
            return tx->parent;
        }

        default:
            return selfEntity;
    }
}

std::string VisualScriptSystem::EvaluateStringInput(EntityRuntimeContext& ctx,
                                                    Scene::FlowScriptGraph& graph,
                                                    Asset::AssetID inputPinId,
                                                    ECS::Entity entity,
                                                    ECS::Registry& registry)
{
    const Asset::AssetID* outputPinId = FindLinkedOutputPin(ctx, inputPinId);
    if (outputPinId == nullptr)
    {
        return {};
    }

    Scene::GraphPin* outputPin = FindCachedPin(ctx, *outputPinId);
    if (outputPin == nullptr)
    {
        return {};
    }

    Scene::GraphNode* outputNode = FindCachedNode(ctx, outputPin->nodeId);
    if (outputNode == nullptr)
    {
        return {};
    }

    return EvaluateStringNode(ctx, graph, *outputNode, entity, registry);
}

std::string VisualScriptSystem::EvaluateStringNode(EntityRuntimeContext& ctx,
                                                   Scene::FlowScriptGraph& graph,
                                                   Scene::GraphNode& node,
                                                   ECS::Entity entity,
                                                   ECS::Registry& registry)
{
    (void)ctx;
    (void)graph;
    (void)entity;
    const Scene::FlowScriptNodeType type = FindCachedNodeType(ctx, node);

    switch (type)
    {
        case Scene::FlowScriptNodeType::LiteralString:
        case Scene::FlowScriptNodeType::AnimatorParameterName:
            return node.name;

        case Scene::FlowScriptNodeType::GetEntityName:
        {
            Scene::GraphPin* entityPin = FindInputPin(node, "Entity");
            const ECS::Entity target = (entityPin != nullptr)
                ? EvaluateObjectInput(ctx, graph, entityPin->id, entity, registry)
                : entity;
            if (Scene::NameComponent* nameComp = registry.TryGetComponent<Scene::NameComponent>(target))
            {
                return nameComp->name;
            }
            return {};
        }

        case Scene::FlowScriptNodeType::AppendString:
        {
            Scene::GraphPin* aPin = FindInputPin(node, "A");
            Scene::GraphPin* bPin = FindInputPin(node, "B");
            const std::string a = (aPin != nullptr) ? EvaluateStringInput(ctx, graph, aPin->id, entity, registry) : std::string{};
            const std::string b = (bPin != nullptr) ? EvaluateStringInput(ctx, graph, bPin->id, entity, registry) : std::string{};
            return a + b;
        }

        case Scene::FlowScriptNodeType::FloatToString:
        {
            Scene::GraphPin* valuePin = FindInputPin(node, "Value");
            const f32 value = (valuePin != nullptr) ? EvaluateFloatInput(ctx, graph, valuePin->id, entity, registry) : 0.0f;
            char buf[64];
            std::snprintf(buf, sizeof(buf), "%.3f", value);
            return std::string(buf);
        }

        default:
            return {};
    }
}

VisualScriptSystem::EntityRuntimeContext::NodeRuntimeState& VisualScriptSystem::GetNodeState(
    EntityRuntimeContext& ctx,
    Asset::AssetID nodeId)
{
    return ctx.nodeStates[NodeRuntimeKey(nodeId)];
}

Scene::GraphNode* VisualScriptSystem::GetExecTargetFromOutput(EntityRuntimeContext& ctx,
                                                              Scene::FlowScriptGraph& graph,
                                                              Asset::AssetID outputPinId,
                                                              Asset::AssetID* outInputPinId)
{
    (void)graph;
    if (outInputPinId != nullptr)
    {
        *outInputPinId = Asset::AssetID::Invalid();
    }

    const Asset::AssetID* inputPinId = FindLinkedInputPin(ctx, outputPinId);
    if (inputPinId == nullptr)
    {
        return nullptr;
    }

    Scene::GraphPin* inputPin = FindCachedPin(ctx, *inputPinId);
    if (inputPin == nullptr)
    {
        return nullptr;
    }

    if (outInputPinId != nullptr)
    {
        *outInputPinId = inputPin->id;
    }
    return FindCachedNode(ctx, inputPin->nodeId);
}

Scene::GraphNode* VisualScriptSystem::GetExecTargetFromOutputName(EntityRuntimeContext& ctx,
                                                                  Scene::FlowScriptGraph& graph,
                                                                  Scene::GraphNode& node,
                                                                  const char* outputName,
                                                                  Asset::AssetID* outInputPinId)
{
    Scene::GraphPin* outputPin = FindOutputPin(node, outputName);
    if (outputPin == nullptr || outputPin->type != Scene::GraphPinType::Exec)
    {
        if (outInputPinId != nullptr)
        {
            *outInputPinId = Asset::AssetID::Invalid();
        }
        return nullptr;
    }

    return GetExecTargetFromOutput(ctx, graph, outputPin->id, outInputPinId);
}

Scene::GraphNode* VisualScriptSystem::GetNextExecNode(EntityRuntimeContext& ctx,
                                                      Scene::FlowScriptGraph& graph,
                                                      Scene::GraphNode* node,
                                                      Asset::AssetID* outInputPinId)
{
    if (outInputPinId != nullptr)
    {
        *outInputPinId = Asset::AssetID::Invalid();
    }

    if (node == nullptr)
    {
        return nullptr;
    }

    // Find the first exec output pin
    Scene::GraphPin* execOutput = nullptr;
    for (Scene::GraphPin& pin : node->outputs)
    {
        if (pin.type == Scene::GraphPinType::Exec)
        {
            execOutput = &pin;
            break;
        }
    }

    if (execOutput == nullptr)
    {
        return nullptr;
    }

    return GetExecTargetFromOutput(ctx, graph, execOutput->id, outInputPinId);
}

Scene::GraphPin* VisualScriptSystem::FindInputPin(Scene::GraphNode& node, const char* name)
{
    for (Scene::GraphPin& pin : node.inputs)
    {
        if (pin.name == name)
        {
            return &pin;
        }
    }

    return nullptr;
}

Scene::GraphPin* VisualScriptSystem::FindOutputPin(Scene::GraphNode& node, const char* name)
{
    for (Scene::GraphPin& pin : node.outputs)
    {
        if (pin.name == name)
        {
            return &pin;
        }
    }

    return nullptr;
}

} // namespace Genesis::Runtime
