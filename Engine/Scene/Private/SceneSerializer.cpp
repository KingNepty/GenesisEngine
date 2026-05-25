/// @file SceneSerializer.cpp
/// @brief Implementation of scene save/load.

#include <Genesis/Scene/SceneSerializer.h>

#include <Genesis/Core/Assert.h>
#include <Genesis/Core/Memory/Allocator.h>
#include <Genesis/Core/Containers/Array.h>
#include <Genesis/Core/Containers/HashMap.h>
#include <Genesis/Core/String/String.h>
#include <Genesis/ECS/Registry.h>
#include <Genesis/ECS/Query.h>
#include <Genesis/Scene/World.h>
#include <Genesis/Scene/TransformSystem.h>
#include <Genesis/Scene/ActiveComponent.h>
#include <Genesis/Scene/CameraComponent.h>
#include <Genesis/Scene/MeshComponent.h>
#include <Genesis/Scene/MaterialComponent.h>
#include <Genesis/Scene/NameComponent.h>
#include <Genesis/Scene/RenderSettingsComponent.h>
#include <Genesis/Scene/PostProcessSettingsComponent.h>
#include <Genesis/Scene/TerrainComponent.h>
#include <Genesis/Scene/LightComponent.h>
#include <Genesis/Scene/ParticleSystemComponent.h>
#include <Genesis/Scene/SkeletalAnimationComponent.h>
#include <Genesis/Scene/VisualScriptComponent.h>
#include <Genesis/Gameplay/GameplayComponents.h>
#include <Genesis/Physics/PhysicsComponents.h>

#include <cstdio>
#include <cstring>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <string>
#include <tuple>
#include <utility>

namespace Genesis::Scene
{

namespace
{
static constexpr unsigned int kMinSupportedSceneVersion = 1u;
static constexpr unsigned int kCurrentSceneVersion = 70u;

[[nodiscard]] bool IsTerrainPaintLayerMeaningfullyAssigned(const TerrainMaterialLayer& layer)
{
    return layer.material.IsValid()
        || layer.albedoTexture.IsValid()
        || layer.normalTexture.IsValid()
        || layer.ormTexture.IsValid();
}

void BuildGameplayTagToken(const Gameplay::GameplayTagRegistry& registry,
                           Gameplay::GameplayTag tag,
                           char* outToken,
                           usize outTokenSize)
{
    if (outToken == nullptr || outTokenSize == 0)
    {
        return;
    }

    if (!tag.IsValid())
    {
        std::snprintf(outToken, outTokenSize, "-");
        return;
    }

    if (registry.IsRegistered(tag))
    {
        std::snprintf(outToken, outTokenSize, "%s", registry.ToString(tag).c_str());
        return;
    }

    // Preserve valid-but-unregistered IDs without forcing name resolution.
    std::snprintf(outToken, outTokenSize, "#id:%u", tag.id);
}

[[nodiscard]] Gameplay::GameplayTag ParseGameplayTagToken(const char* token,
                                                          Gameplay::GameplayTagRegistry& registry)
{
    if (token == nullptr || token[0] == '\0' || std::strcmp(token, "-") == 0)
    {
        return Gameplay::GameplayTag{};
    }

    if (std::strncmp(token, "#id:", 4) == 0)
    {
        unsigned int rawId = 0;
        if (std::sscanf(token + 4, "%u", &rawId) == 1)
        {
            return Gameplay::GameplayTag{static_cast<u32>(rawId)};
        }
        return Gameplay::GameplayTag{};
    }

    return registry.Register(token);
}

void PrepareAnimatorForSerialization(AnimatorComponent& animator)
{
    animator.parameterLookup.clear();
    animator.parameterLookupLayoutHash = 0ull;
    animator.compiledStateMachine.states.clear();
    animator.compiledStateMachine.transitions.clear();
    animator.compiledStateMachine.defaultStateIndex = 0;
    animator.compiledLayers.clear();
    animator.compiledStateMachineLayoutHash = 0ull;
    animator.clipLibrary.clear();
    animator.currentStateIndex = -1;
    animator.sourceStateIndex = -1;
    animator.targetStateIndex = -1;
    animator.stateTime = 0.0f;
    animator.transitionTime = 0.0f;
    animator.transitionDuration = 0.0f;
    animator.transitioning = false;
    animator.initialized = false;
    animator.graphInstance.graphInstance.rootGraphId = animator.graphAsset.graphAsset.rootGraphId;
}

[[nodiscard]] u8 HexNibbleValue(char c)
{
    if (c >= '0' && c <= '9')
    {
        return static_cast<u8>(c - '0');
    }
    if (c >= 'a' && c <= 'f')
    {
        return static_cast<u8>(10 + (c - 'a'));
    }
    if (c >= 'A' && c <= 'F')
    {
        return static_cast<u8>(10 + (c - 'A'));
    }
    return 0xFFu;
}

void EncodeAnimatorStringToken(const std::string& value, char* outToken, usize outTokenSize)
{
    if (outToken == nullptr || outTokenSize == 0)
    {
        return;
    }

    if (value.empty())
    {
        std::snprintf(outToken, outTokenSize, "-");
        return;
    }

    const usize requiredSize = 2u + (value.size() * 2u);
    if (requiredSize > outTokenSize)
    {
        std::snprintf(outToken, outTokenSize, "-");
        return;
    }

    outToken[0] = 'h';
    usize writeIndex = 1u;
    static constexpr char kHexDigits[] = "0123456789ABCDEF";
    for (const unsigned char byte : value)
    {
        outToken[writeIndex++] = kHexDigits[(byte >> 4u) & 0x0Fu];
        outToken[writeIndex++] = kHexDigits[byte & 0x0Fu];
    }
    outToken[writeIndex] = '\0';
}

[[nodiscard]] std::string DecodeAnimatorStringToken(const char* token)
{
    if (token == nullptr || token[0] == '\0' || std::strcmp(token, "-") == 0)
    {
        return {};
    }

    if (token[0] != 'h')
    {
        return std::string(token);
    }

    const usize tokenLength = std::strlen(token);
    if (tokenLength <= 1u || ((tokenLength - 1u) % 2u) != 0u)
    {
        return std::string(token);
    }

    std::string decoded{};
    decoded.reserve((tokenLength - 1u) / 2u);
    for (usize i = 1u; i + 1u < tokenLength; i += 2u)
    {
        const u8 high = HexNibbleValue(token[i]);
        const u8 low = HexNibbleValue(token[i + 1u]);
        if (high == 0xFFu || low == 0xFFu)
        {
            return std::string(token);
        }

        const char decodedChar = static_cast<char>((high << 4u) | low);
        decoded.push_back(decodedChar);
    }

    return decoded;
}

[[nodiscard]] bool ParseNextToken(const char*& cursor, char* outToken, usize outTokenSize)
{
    if (cursor == nullptr || outToken == nullptr || outTokenSize == 0)
    {
        return false;
    }

    while (*cursor != '\0' && std::isspace(static_cast<unsigned char>(*cursor)) != 0)
    {
        ++cursor;
    }

    if (*cursor == '\0')
    {
        return false;
    }

    usize tokenLength = 0u;
    while (cursor[tokenLength] != '\0'
           && std::isspace(static_cast<unsigned char>(cursor[tokenLength])) == 0)
    {
        ++tokenLength;
    }

    if (tokenLength + 1u > outTokenSize)
    {
        return false;
    }

    std::memcpy(outToken, cursor, tokenLength);
    outToken[tokenLength] = '\0';
    cursor += tokenLength;
    return true;
}

[[nodiscard]] bool ParseNextUInt(const char*& cursor, unsigned int& outValue)
{
    int chars = 0;
    if (std::sscanf(cursor, " %u%n", &outValue, &chars) != 1 || chars <= 0)
    {
        return false;
    }

    cursor += static_cast<usize>(chars);
    return true;
}

[[nodiscard]] bool ParseNextInt(const char*& cursor, int& outValue)
{
    int chars = 0;
    if (std::sscanf(cursor, " %d%n", &outValue, &chars) != 1 || chars <= 0)
    {
        return false;
    }

    cursor += static_cast<usize>(chars);
    return true;
}

[[nodiscard]] bool ParseNextFloat(const char*& cursor, float& outValue)
{
    int chars = 0;
    if (std::sscanf(cursor, " %f%n", &outValue, &chars) != 1 || chars <= 0)
    {
        return false;
    }

    cursor += static_cast<usize>(chars);
    return true;
}

[[nodiscard]] bool ParseNextDouble(const char*& cursor, double& outValue)
{
    int chars = 0;
    if (std::sscanf(cursor, " %lf%n", &outValue, &chars) != 1 || chars <= 0)
    {
        return false;
    }

    cursor += static_cast<usize>(chars);
    return true;
}

[[nodiscard]] bool ParseNextUInt64(const char*& cursor, unsigned long long& outValue)
{
    int chars = 0;
    if (std::sscanf(cursor, " %llu%n", &outValue, &chars) != 1 || chars <= 0)
    {
        return false;
    }

    cursor += static_cast<usize>(chars);
    return true;
}

[[nodiscard]] bool ParseAnimatorGraphToken(const char* tokenStart,
                                           unsigned int sceneVersion,
                                           AnimatorComponent& outAnimator,
                                           int& outCharsConsumed)
{
    outCharsConsumed = 0;
    if (tokenStart == nullptr)
    {
        return false;
    }

    int headerChars = 0;
    int defaultStateIndex = 0;
    unsigned int parameterCount = 0;
    if (std::sscanf(tokenStart, "AG %d %u%n", &defaultStateIndex, &parameterCount, &headerChars) != 2
        || headerChars <= 0)
    {
        return false;
    }

    const char* cursor = tokenStart + static_cast<usize>(headerChars);
    AnimatorComponent parsed{};
    parsed.stateMachine.defaultStateIndex = defaultStateIndex;

    for (u32 parameterIndex = 0u; parameterIndex < static_cast<u32>(parameterCount); ++parameterIndex)
    {
        char nameToken[512] = {};
        unsigned int typeRaw = 0u;
        float floatValue = 0.0f;
        int intValue = 0;
        unsigned int boolValue = 0u;
        unsigned int triggerArmed = 0u;

        if (!ParseNextToken(cursor, nameToken, sizeof(nameToken))
            || !ParseNextUInt(cursor, typeRaw)
            || !ParseNextFloat(cursor, floatValue)
            || !ParseNextInt(cursor, intValue)
            || !ParseNextUInt(cursor, boolValue)
            || !ParseNextUInt(cursor, triggerArmed))
        {
            return false;
        }

        AnimatorParameter parameter{};
        parameter.name = DecodeAnimatorStringToken(nameToken);
        parameter.type = static_cast<AnimatorParameterType>(std::min(typeRaw, static_cast<unsigned int>(AnimatorParameterType::Trigger)));
        parameter.floatValue = floatValue;
        parameter.intValue = intValue;
        parameter.boolValue = (boolValue != 0u);
        parameter.triggerArmed = (triggerArmed != 0u);
        parsed.parameters.push_back(static_cast<AnimatorParameter&&>(parameter));
    }

    unsigned int stateCount = 0u;
    if (!ParseNextUInt(cursor, stateCount))
    {
        return false;
    }

    for (u32 stateIndex = 0u; stateIndex < static_cast<u32>(stateCount); ++stateIndex)
    {
        char stateNameToken[512] = {};
        float speedMultiplier = 1.0f;
        unsigned int loop = 1u;
        unsigned int treeTypeRaw = 0u;
        int clipIndex = -1;
        unsigned long long clipAssetIdHigh = 0ull;
        unsigned long long clipAssetIdLow = 0ull;
        char parameterXToken[512] = {};
        char parameterYToken[512] = {};
        float blendFadeDuration = 0.15f;
        unsigned int points1DCount = 0u;

        const bool parsedStateHeader = (sceneVersion >= 52u)
            ? (!ParseNextToken(cursor, stateNameToken, sizeof(stateNameToken))
                || !ParseNextFloat(cursor, speedMultiplier)
                || !ParseNextUInt(cursor, loop)
                || !ParseNextUInt(cursor, treeTypeRaw)
                || !ParseNextInt(cursor, clipIndex)
                || !ParseNextUInt64(cursor, clipAssetIdHigh)
                || !ParseNextUInt64(cursor, clipAssetIdLow)
                || !ParseNextToken(cursor, parameterXToken, sizeof(parameterXToken))
                || !ParseNextToken(cursor, parameterYToken, sizeof(parameterYToken))
                || !ParseNextFloat(cursor, blendFadeDuration)
                || !ParseNextUInt(cursor, points1DCount))
            : (sceneVersion >= 50u)
            ? (!ParseNextToken(cursor, stateNameToken, sizeof(stateNameToken))
                || !ParseNextFloat(cursor, speedMultiplier)
                || !ParseNextUInt(cursor, loop)
                || !ParseNextUInt(cursor, treeTypeRaw)
                || !ParseNextInt(cursor, clipIndex)
                || !ParseNextUInt64(cursor, clipAssetIdHigh)
                || !ParseNextUInt64(cursor, clipAssetIdLow)
                || !ParseNextToken(cursor, parameterXToken, sizeof(parameterXToken))
                || !ParseNextToken(cursor, parameterYToken, sizeof(parameterYToken))
                || !ParseNextUInt(cursor, points1DCount))
            : (!ParseNextToken(cursor, stateNameToken, sizeof(stateNameToken))
                || !ParseNextFloat(cursor, speedMultiplier)
                || !ParseNextUInt(cursor, loop)
                || !ParseNextUInt(cursor, treeTypeRaw)
                || !ParseNextInt(cursor, clipIndex)
                || !ParseNextToken(cursor, parameterXToken, sizeof(parameterXToken))
                || !ParseNextToken(cursor, parameterYToken, sizeof(parameterYToken))
                || !ParseNextUInt(cursor, points1DCount));
        if (parsedStateHeader)
        {
            return false;
        }

        AnimatorState state{};
        state.name = DecodeAnimatorStringToken(stateNameToken);
        state.speedMultiplier = speedMultiplier;
        state.loop = (loop != 0u);
        state.blendTree.type = static_cast<AnimatorBlendTreeType>(
            std::min(treeTypeRaw, static_cast<unsigned int>(AnimatorBlendTreeType::Blend2D)));
        state.blendTree.clipIndex = clipIndex;
        state.blendTree.clipAssetId = Asset::AssetID{
            static_cast<u64>(clipAssetIdHigh),
            static_cast<u64>(clipAssetIdLow)};
        state.blendTree.parameterX = DecodeAnimatorStringToken(parameterXToken);
        state.blendTree.parameterY = DecodeAnimatorStringToken(parameterYToken);
        state.blendTree.blendFadeDuration = std::max(blendFadeDuration, 0.0f);

        for (u32 pointIndex = 0u; pointIndex < static_cast<u32>(points1DCount); ++pointIndex)
        {
            AnimatorBlendTree1DPoint point{};
            int pointClipIndex = -1;
            unsigned long long pointAssetIdHigh = 0ull;
            unsigned long long pointAssetIdLow = 0ull;
            const bool parsedPoint = (sceneVersion >= 50u)
                ? (!ParseNextFloat(cursor, point.threshold)
                    || !ParseNextInt(cursor, pointClipIndex)
                    || !ParseNextUInt64(cursor, pointAssetIdHigh)
                    || !ParseNextUInt64(cursor, pointAssetIdLow))
                : (!ParseNextFloat(cursor, point.threshold)
                    || !ParseNextInt(cursor, pointClipIndex));
            if (parsedPoint)
            {
                return false;
            }

            point.clipIndex = pointClipIndex;
            point.animationAssetId = Asset::AssetID{
                static_cast<u64>(pointAssetIdHigh),
                static_cast<u64>(pointAssetIdLow)};
            state.blendTree.points1D.push_back(point);
        }

        unsigned int points2DCount = 0u;
        if (!ParseNextUInt(cursor, points2DCount))
        {
            return false;
        }

        for (u32 pointIndex = 0u; pointIndex < static_cast<u32>(points2DCount); ++pointIndex)
        {
            AnimatorBlendTree2DPoint point{};
            int pointClipIndex = -1;
            unsigned long long pointAssetIdHigh = 0ull;
            unsigned long long pointAssetIdLow = 0ull;
            const bool parsedPoint = (sceneVersion >= 50u)
                ? (!ParseNextFloat(cursor, point.position.x)
                    || !ParseNextFloat(cursor, point.position.y)
                    || !ParseNextInt(cursor, pointClipIndex)
                    || !ParseNextUInt64(cursor, pointAssetIdHigh)
                    || !ParseNextUInt64(cursor, pointAssetIdLow))
                : (!ParseNextFloat(cursor, point.position.x)
                    || !ParseNextFloat(cursor, point.position.y)
                    || !ParseNextInt(cursor, pointClipIndex));
            if (parsedPoint)
            {
                return false;
            }

            point.clipIndex = pointClipIndex;
            point.animationAssetId = Asset::AssetID{
                static_cast<u64>(pointAssetIdHigh),
                static_cast<u64>(pointAssetIdLow)};
            state.blendTree.points2D.push_back(point);
        }

        parsed.stateMachine.states.push_back(static_cast<AnimatorState&&>(state));
    }

    unsigned int transitionCount = 0u;
    if (!ParseNextUInt(cursor, transitionCount))
    {
        return false;
    }

    for (u32 transitionIndex = 0u; transitionIndex < static_cast<u32>(transitionCount); ++transitionIndex)
    {
        int fromStateIndex = -1;
        int toStateIndex = -1;
        float duration = 0.0f;
        unsigned int hasExitTime = 0u;
        float exitTime = 0.0f;
        unsigned int canInterrupt = 0u;
        unsigned int conditionCount = 0u;
        if (!ParseNextInt(cursor, fromStateIndex)
            || !ParseNextInt(cursor, toStateIndex)
            || !ParseNextFloat(cursor, duration)
            || !ParseNextUInt(cursor, hasExitTime)
            || !ParseNextFloat(cursor, exitTime)
            || !ParseNextUInt(cursor, canInterrupt)
            || !ParseNextUInt(cursor, conditionCount))
        {
            return false;
        }

        AnimatorTransition transition{};
        transition.fromStateIndex = fromStateIndex;
        transition.toStateIndex = toStateIndex;
        transition.duration = duration;
        transition.hasExitTime = (hasExitTime != 0u);
        transition.exitTime = exitTime;
        transition.canInterrupt = (canInterrupt != 0u);

        for (u32 conditionIndex = 0u; conditionIndex < static_cast<u32>(conditionCount); ++conditionIndex)
        {
            char conditionParameterToken[512] = {};
            unsigned int opRaw = 0u;
            float floatValue = 0.0f;
            int intValue = 0;
            unsigned int boolValue = 0u;
            if (!ParseNextToken(cursor, conditionParameterToken, sizeof(conditionParameterToken))
                || !ParseNextUInt(cursor, opRaw)
                || !ParseNextFloat(cursor, floatValue)
                || !ParseNextInt(cursor, intValue)
                || !ParseNextUInt(cursor, boolValue))
            {
                return false;
            }

            AnimatorCondition condition{};
            condition.parameter = DecodeAnimatorStringToken(conditionParameterToken);
            condition.op = static_cast<AnimatorConditionOp>(
                std::min(opRaw, static_cast<unsigned int>(AnimatorConditionOp::False)));
            condition.floatValue = floatValue;
            condition.intValue = intValue;
            condition.boolValue = (boolValue != 0u);
            transition.conditions.push_back(static_cast<AnimatorCondition&&>(condition));
        }

        parsed.stateMachine.transitions.push_back(static_cast<AnimatorTransition&&>(transition));
    }

    if (parsed.stateMachine.states.empty())
    {
        parsed.stateMachine.defaultStateIndex = 0;
    }
    else
    {
        parsed.stateMachine.defaultStateIndex = std::clamp(
            parsed.stateMachine.defaultStateIndex,
            0,
            static_cast<int>(parsed.stateMachine.states.size()) - 1);
    }

    PrepareAnimatorForSerialization(parsed);

    outAnimator = static_cast<AnimatorComponent&&>(parsed);
    outCharsConsumed = static_cast<int>(cursor - tokenStart);
    return true;
}

void AppendAnimatorGraphToken(char* line, usize lineSize, const AnimatorComponent& animator)
{
    if (line == nullptr || lineSize == 0)
    {
        return;
    }

    const usize headerStart = std::strlen(line);
    std::snprintf(
        line + headerStart,
        lineSize - headerStart,
        " AG %d %u",
        animator.stateMachine.defaultStateIndex,
        static_cast<u32>(animator.parameters.size()));

    for (const AnimatorParameter& parameter : animator.parameters)
    {
        char nameToken[512] = {};
        EncodeAnimatorStringToken(parameter.name, nameToken, sizeof(nameToken));

        const usize valueStart = std::strlen(line);
        std::snprintf(
            line + valueStart,
            lineSize - valueStart,
            " %s %u %.9g %d %u %u",
            nameToken,
            static_cast<u32>(parameter.type),
            parameter.floatValue,
            parameter.intValue,
            parameter.boolValue ? 1u : 0u,
            parameter.triggerArmed ? 1u : 0u);
    }

    const usize stateCountStart = std::strlen(line);
    std::snprintf(
        line + stateCountStart,
        lineSize - stateCountStart,
        " %u",
        static_cast<u32>(animator.stateMachine.states.size()));

    for (const AnimatorState& state : animator.stateMachine.states)
    {
        char stateNameToken[512] = {};
        char parameterXToken[512] = {};
        char parameterYToken[512] = {};
        EncodeAnimatorStringToken(state.name, stateNameToken, sizeof(stateNameToken));
        EncodeAnimatorStringToken(state.blendTree.parameterX, parameterXToken, sizeof(parameterXToken));
        EncodeAnimatorStringToken(state.blendTree.parameterY, parameterYToken, sizeof(parameterYToken));

        const usize stateStart = std::strlen(line);
        std::snprintf(
            line + stateStart,
            lineSize - stateStart,
            " %s %.9g %u %u %d %llu %llu %s %s %.9g %u",
            stateNameToken,
            state.speedMultiplier,
            state.loop ? 1u : 0u,
            static_cast<u32>(state.blendTree.type),
            state.blendTree.clipIndex,
            static_cast<unsigned long long>(state.blendTree.clipAssetId.high),
            static_cast<unsigned long long>(state.blendTree.clipAssetId.low),
            parameterXToken,
            parameterYToken,
            std::max(state.blendTree.blendFadeDuration, 0.0f),
            static_cast<u32>(state.blendTree.points1D.size()));

        for (const AnimatorBlendTree1DPoint& point : state.blendTree.points1D)
        {
            const usize pointStart = std::strlen(line);
            std::snprintf(
                line + pointStart,
                lineSize - pointStart,
                " %.9g %d %llu %llu",
                point.threshold,
                point.clipIndex,
                static_cast<unsigned long long>(point.animationAssetId.high),
                static_cast<unsigned long long>(point.animationAssetId.low));
        }

        const usize points2Start = std::strlen(line);
        std::snprintf(
            line + points2Start,
            lineSize - points2Start,
            " %u",
            static_cast<u32>(state.blendTree.points2D.size()));

        for (const AnimatorBlendTree2DPoint& point : state.blendTree.points2D)
        {
            const usize pointStart = std::strlen(line);
            std::snprintf(
                line + pointStart,
                lineSize - pointStart,
                " %.9g %.9g %d %llu %llu",
                point.position.x,
                point.position.y,
                point.clipIndex,
                static_cast<unsigned long long>(point.animationAssetId.high),
                static_cast<unsigned long long>(point.animationAssetId.low));
        }
    }

    const usize transitionCountStart = std::strlen(line);
    std::snprintf(
        line + transitionCountStart,
        lineSize - transitionCountStart,
        " %u",
        static_cast<u32>(animator.stateMachine.transitions.size()));

    for (const AnimatorTransition& transition : animator.stateMachine.transitions)
    {
        const usize transitionStart = std::strlen(line);
        std::snprintf(
            line + transitionStart,
            lineSize - transitionStart,
            " %d %d %.9g %u %.9g %u %u",
            transition.fromStateIndex,
            transition.toStateIndex,
            transition.duration,
            transition.hasExitTime ? 1u : 0u,
            transition.exitTime,
            transition.canInterrupt ? 1u : 0u,
            static_cast<u32>(transition.conditions.size()));

        for (const AnimatorCondition& condition : transition.conditions)
        {
            char parameterToken[512] = {};
            EncodeAnimatorStringToken(condition.parameter, parameterToken, sizeof(parameterToken));

            const usize conditionStart = std::strlen(line);
            std::snprintf(
                line + conditionStart,
                lineSize - conditionStart,
                " %s %u %.9g %d %u",
                parameterToken,
                static_cast<u32>(condition.op),
                condition.floatValue,
                condition.intValue,
                condition.boolValue ? 1u : 0u);
        }
    }
}

void AppendAnimatorControllerToken(char* line, usize lineSize, const AnimatorComponent& animator)
{
    if (line == nullptr || lineSize == 0)
    {
        return;
    }

    const usize tokenStart = std::strlen(line);
    std::snprintf(
        line + tokenStart,
        lineSize - tokenStart,
        " AR %u %llu %llu",
        animator.controllerAssetId.IsValid() ? 1u : 0u,
        static_cast<unsigned long long>(animator.controllerAssetId.high),
        static_cast<unsigned long long>(animator.controllerAssetId.low));
}

[[nodiscard]] bool ParseAnimatorControllerToken(const char* tokenStart,
                                                Asset::AssetID& outControllerAssetId,
                                                int& outCharsConsumed)
{
    outControllerAssetId = Asset::AssetID::Invalid();
    outCharsConsumed = 0;
    if (tokenStart == nullptr)
    {
        return false;
    }

    unsigned int hasControllerAsset = 0u;
    unsigned long long controllerHigh = 0ull;
    unsigned long long controllerLow = 0ull;
    int chars = 0;
    if (std::sscanf(
            tokenStart,
            "AR %u %llu %llu%n",
            &hasControllerAsset,
            &controllerHigh,
            &controllerLow,
            &chars) != 3
        || chars <= 0)
    {
        return false;
    }

    if (hasControllerAsset != 0u)
    {
        outControllerAssetId = Asset::AssetID{
            static_cast<u64>(controllerHigh),
            static_cast<u64>(controllerLow)};
    }

    outCharsConsumed = chars;
    return true;
}

struct LegacyPrimitiveData
{
    u32            primitiveType = 0;
    Asset::AssetID meshAssetId{};
    bool           visible = true;
};

struct SerializedEntity
{
    bool            hasActive = false;
    ActiveComponent active{};

    bool               hasTransform = false;
    TransformComponent transform{};
    i32                parentSerializedIndex = -1;

    bool            hasCamera = false;
    CameraComponent camera{};
    bool               hasPrimitive = false;
    LegacyPrimitiveData primitive{};
    bool          hasMesh = false;
    MeshComponent mesh{};
    bool              hasMaterial = false;
    MaterialComponent material{};
    bool               hasTerrain = false;
    TerrainComponent   terrain{};
    u32                terrainSamplesLoaded = 0u;
    std::vector<i32>   terrainFoliageSourceSurfaceSerializedIndices{};
    bool          hasName = false;
    NameComponent name{};
    bool                    hasRenderSettings = false;
    RenderSettingsComponent renderSettings{};
    bool                         hasPostProcessSettings = false;
    PostProcessSettingsComponent postProcessSettings{};
    bool                       hasDirectionalLight = false;
    DirectionalLightComponent  directionalLight{};
    bool                       hasPointLight = false;
    PointLightComponent        pointLight{};
    bool                       hasSpotLight = false;
    SpotLightComponent         spotLight{};
    bool                       hasSkylight = false;
    SkylightComponent          skylight{};
    bool                       hasSkybox = false;
    SkyboxComponent            skybox{};
    bool                       hasSkeletalMesh = false;
    bool                       hasSkeletalPose = false;
    bool                       hasAnimator = false;
    AnimatorComponent          animator{};
    bool                       hasAnimationPlayer = false;
    AnimationPlayerComponent   animationPlayer{};
    bool                                   hasCharacterController = false;
    Gameplay::CharacterControllerComponent characterController{};
    bool                            hasOrbitCamera = false;
    Gameplay::OrbitCameraComponent orbitCamera{};
    i32 orbitTargetSerializedIndex = -1;
    bool                            hasGameplayTagSet = false;
    Gameplay::GameplayTagSetComponent gameplayTagSet{};
    bool                    hasAbility = false;
    Gameplay::AbilityComponent ability{};
    bool                          hasScript = false;
    Gameplay::ScriptComponent     script{};
    bool                          hasVisualScript = false;
    VisualScriptComponent         visualScript{};
    bool                          hasParticleSystem = false;
    ParticleSystemComponent       particleSystem{};
    bool                         hasCollider = false;
    Physics::ColliderComponent   collider{};
    bool                          hasPhysicsBody = false;
    Physics::PhysicsBodyComponent physicsBody{};
};

void SyncTerrainMeshFromTerrainData(const TerrainComponent& terrain, MeshComponent& mesh)
{
    mesh.geometryType = MeshGeometryType::TerrainPatch;
    mesh.meshAssetId = Asset::AssetID::Invalid();

    const Asset::AssetID terrainBaseMaterial = ResolveTerrainBaseMaterial(terrain);
    mesh.materialAssetId = terrainBaseMaterial;
    if (mesh.materialSlots.empty())
    {
        mesh.materialSlots.resize(1, terrainBaseMaterial);
    }
    else
    {
        mesh.materialSlots[0] = terrainBaseMaterial;
    }

    mesh.castShadows = terrain.castShadows;
    if (mesh.subMeshCastShadows.empty())
    {
        mesh.subMeshCastShadows.resize(1, terrain.castShadows ? 1u : 0u);
    }
    else
    {
        mesh.subMeshCastShadows[0] = terrain.castShadows ? 1u : 0u;
    }
}

void EnsureTerrainSerializedMeshInvariant(SerializedEntity& rec)
{
    if (!rec.hasTerrain)
    {
        return;
    }

    if (!rec.hasMesh)
    {
        rec.hasMesh = true;
        rec.mesh = MeshComponent{};
    }

    SyncTerrainMeshFromTerrainData(rec.terrain, rec.mesh);
}

[[nodiscard]] f32 SafeAbs(f32 value)
{
    return std::fabs(value);
}

[[nodiscard]] f32 SafeSignOrOne(f32 value)
{
    return (value < 0.0f) ? -1.0f : 1.0f;
}

[[nodiscard]] bool ApproximatelyEqual(f32 a, f32 b, f32 epsilon = 0.001f)
{
    return SafeAbs(a - b) <= epsilon;
}

[[nodiscard]] bool IsLegacyPlaceholderTerrainCollider(const Physics::ColliderComponent& collider)
{
    return collider.type == Physics::ColliderType::Plane
        && ApproximatelyEqual(collider.centerOffset.x, 0.5f, 0.0001f)
        && ApproximatelyEqual(collider.centerOffset.z, 0.5f, 0.0001f)
        && ApproximatelyEqual(collider.planeExtents.x, 0.5f, 0.0001f)
        && ApproximatelyEqual(collider.planeExtents.z, 0.5f, 0.0001f);
}

void NormalizeLegacyTerrainTransformScale(SerializedEntity& rec, const TerrainComponent& terrain)
{
    if (!rec.hasTransform)
    {
        return;
    }

    // Legacy scenes could encode terrain footprint both in Transform scale and
    // in Terrain dimensions, which double-scales terrain after load.
    const f32 absScaleX = SafeAbs(rec.transform.localScale.x);
    const f32 absScaleZ = SafeAbs(rec.transform.localScale.z);
    const bool scaleMatchesFootprint = ApproximatelyEqual(absScaleX, terrain.width, 0.01f)
        && ApproximatelyEqual(absScaleZ, terrain.length, 0.01f);
    if (!scaleMatchesFootprint)
    {
        return;
    }

    rec.transform.localScale.x = SafeSignOrOne(rec.transform.localScale.x);
    rec.transform.localScale.z = SafeSignOrOne(rec.transform.localScale.z);
    rec.transform.dirty = true;
}

void RecoverTerrainFromTerrainPatchRecord(SerializedEntity& rec)
{
    if (rec.hasTerrain
        || !rec.hasMesh
        || rec.mesh.geometryType != MeshGeometryType::TerrainPatch)
    {
        return;
    }

    rec.hasTerrain = true;
    rec.terrain = TerrainComponent{};
    rec.terrain.type = TerrainType::Static;
    rec.terrain.chunkResolution = 129u;
    rec.terrain.Initialize(512u);
    rec.terrain.lodDistances = { 0.0f, 80.0f, 180.0f, 350.0f };
    rec.terrain.lodDistance = rec.terrain.lodDistances[1];
    rec.terrain.maxRenderDistance = 1500.0f;

    f32 recoveredWidth = 1000.0f;
    f32 recoveredLength = 1000.0f;
    bool recoveredFromTransformScale = false;

    if (rec.hasCollider
        && rec.collider.type == Physics::ColliderType::Plane
        && !IsLegacyPlaceholderTerrainCollider(rec.collider))
    {
        recoveredWidth = std::max(SafeAbs(rec.collider.planeExtents.x) * 2.0f, 1.0f);
        recoveredLength = std::max(SafeAbs(rec.collider.planeExtents.z) * 2.0f, 1.0f);
    }
    else if (rec.hasTransform)
    {
        recoveredWidth = std::max(SafeAbs(rec.transform.localScale.x), 1.0f);
        recoveredLength = std::max(SafeAbs(rec.transform.localScale.z), 1.0f);
        recoveredFromTransformScale = true;
    }

    rec.terrain.SetDimensions(recoveredWidth, recoveredLength, 100.0f);
    rec.terrain.material = rec.mesh.materialAssetId;
    rec.terrain.castShadows = rec.mesh.castShadows;
    rec.terrain.receiveShadows = true;
    rec.terrainSamplesLoaded = rec.terrain.GetSampleCount();

    if (recoveredFromTransformScale && rec.hasTransform)
    {
        rec.transform.localScale.x = SafeSignOrOne(rec.transform.localScale.x);
        rec.transform.localScale.z = SafeSignOrOne(rec.transform.localScale.z);
        rec.transform.dirty = true;
    }
}

void AppendLine(String& dst, const char* text)
{
    dst.Append(text);
    dst.PushBack('\n');
}
} // anonymous namespace

SceneSerializer::SceneSerializer(Core::Memory::Allocator* allocator)
    : m_allocator(allocator)
{
    GEN_ASSERT(allocator != nullptr, "SceneSerializer: allocator must not be null");
}

Result<void, SceneSerializerError> SceneSerializer::SaveWorld(World& world, StringView path) const
{
    if (path.IsEmpty())
    {
        return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidPath);
    }

    ECS::Registry& registry = world.GetRegistry();
    Core::Memory::Allocator* allocator = world.GetAllocator();

    Array<SerializedEntity> records(allocator);
    Array<ECS::Entity> recordEntities(allocator);
    HashMap<ECS::Entity, u32, ECS::EntityHash> entityToRecord(allocator);

    ECS::Query<ECS::Read<TransformComponent>> transformQuery(registry);
    transformQuery.ForEachWithEntity([&](ECS::Entity entity, const TransformComponent& transform)
    {
        SerializedEntity rec{};
        rec.hasTransform = true;
        rec.transform = transform;

        const u32 idx = static_cast<u32>(records.Size());
        records.PushBack(rec);
        recordEntities.PushBack(entity);
        entityToRecord.Insert(entity, idx);
    });

    ECS::Query<ECS::Read<ActiveComponent>> activeQuery(registry);
    activeQuery.ForEachWithEntity([&](ECS::Entity entity, const ActiveComponent& active)
    {
        const u32* existing = entityToRecord.Find(entity);
        if (existing != nullptr)
        {
            records[*existing].hasActive = true;
            records[*existing].active = active;
            return;
        }

        SerializedEntity rec{};
        rec.hasActive = true;
        rec.active = active;

        const u32 idx = static_cast<u32>(records.Size());
        records.PushBack(rec);
        recordEntities.PushBack(entity);
        entityToRecord.Insert(entity, idx);
    });

    ECS::Query<ECS::Read<CameraComponent>> cameraQuery(registry);
    cameraQuery.ForEachWithEntity([&](ECS::Entity entity, const CameraComponent& camera)
    {
        const u32* existing = entityToRecord.Find(entity);
        if (existing != nullptr)
        {
            records[*existing].hasCamera = true;
            records[*existing].camera = camera;
            return;
        }

        SerializedEntity rec{};
        rec.hasCamera = true;
        rec.camera = camera;

        const u32 idx = static_cast<u32>(records.Size());
        records.PushBack(rec);
        recordEntities.PushBack(entity);
        entityToRecord.Insert(entity, idx);
    });

    ECS::Query<ECS::Read<MeshComponent>> primitiveQuery(registry);
    primitiveQuery.ForEachWithEntity([&](ECS::Entity entity, const MeshComponent& mesh)
    {
        const u32* existing = entityToRecord.Find(entity);
        if (existing != nullptr)
        {
            records[*existing].hasPrimitive = true;
            records[*existing].primitive.primitiveType = static_cast<u32>(mesh.geometryType);
            records[*existing].primitive.meshAssetId = mesh.meshAssetId;
            records[*existing].primitive.visible = mesh.visible;
            return;
        }

        SerializedEntity rec{};
        rec.hasPrimitive = true;
        rec.primitive.primitiveType = static_cast<u32>(mesh.geometryType);
        rec.primitive.meshAssetId = mesh.meshAssetId;
        rec.primitive.visible = mesh.visible;

        const u32 idx = static_cast<u32>(records.Size());
        records.PushBack(rec);
        recordEntities.PushBack(entity);
        entityToRecord.Insert(entity, idx);
    });

    ECS::Query<ECS::Read<MaterialComponent>> materialQuery(registry);
    materialQuery.ForEachWithEntity([&](ECS::Entity entity, const MaterialComponent& material)
    {
        const u32* existing = entityToRecord.Find(entity);
        if (existing != nullptr)
        {
            records[*existing].hasMaterial = true;
            records[*existing].material = material;
            return;
        }

        SerializedEntity rec{};
        rec.hasMaterial = true;
        rec.material = material;

        const u32 idx = static_cast<u32>(records.Size());
        records.PushBack(rec);
        recordEntities.PushBack(entity);
        entityToRecord.Insert(entity, idx);
    });

    ECS::Query<ECS::Read<TerrainComponent>> terrainQuery(registry);
    terrainQuery.ForEachWithEntity([&](ECS::Entity entity, const TerrainComponent& terrain)
    {
        const u32* existing = entityToRecord.Find(entity);
        if (existing != nullptr)
        {
            records[*existing].hasTerrain = true;
            records[*existing].terrain = terrain;
            return;
        }

        SerializedEntity rec{};
        rec.hasTerrain = true;
        rec.terrain = terrain;

        const u32 idx = static_cast<u32>(records.Size());
        records.PushBack(rec);
        recordEntities.PushBack(entity);
        entityToRecord.Insert(entity, idx);
    });

    ECS::Query<ECS::Read<NameComponent>> nameQuery(registry);
    nameQuery.ForEachWithEntity([&](ECS::Entity entity, const NameComponent& name)
    {
        const u32* existing = entityToRecord.Find(entity);
        if (existing != nullptr)
        {
            records[*existing].hasName = true;
            records[*existing].name = name;
            return;
        }

        SerializedEntity rec{};
        rec.hasName = true;
        rec.name = name;

        const u32 idx = static_cast<u32>(records.Size());
        records.PushBack(rec);
        recordEntities.PushBack(entity);
        entityToRecord.Insert(entity, idx);
    });

    ECS::Query<ECS::Read<MeshComponent>> meshQuery(registry);
    meshQuery.ForEachWithEntity([&](ECS::Entity entity, const MeshComponent& mesh)
    {
        const u32* existing = entityToRecord.Find(entity);
        if (existing != nullptr)
        {
            records[*existing].hasMesh = true;
            records[*existing].mesh = mesh;
            return;
        }

        SerializedEntity rec{};
        rec.hasMesh = true;
        rec.mesh = mesh;

        const u32 idx = static_cast<u32>(records.Size());
        records.PushBack(rec);
        recordEntities.PushBack(entity);
        entityToRecord.Insert(entity, idx);
    });

    ECS::Query<ECS::Read<DirectionalLightComponent>> lightQuery(registry);
    lightQuery.ForEachWithEntity([&](ECS::Entity entity, const DirectionalLightComponent& light)
    {
        const u32* existing = entityToRecord.Find(entity);
        if (existing != nullptr)
        {
            records[*existing].hasDirectionalLight = true;
            records[*existing].directionalLight = light;
            return;
        }

        SerializedEntity rec{};
        rec.hasDirectionalLight = true;
        rec.directionalLight = light;

        const u32 idx = static_cast<u32>(records.Size());
        records.PushBack(rec);
        recordEntities.PushBack(entity);
        entityToRecord.Insert(entity, idx);
    });

    ECS::Query<ECS::Read<PointLightComponent>> pointLightQuery(registry);
    pointLightQuery.ForEachWithEntity([&](ECS::Entity entity, const PointLightComponent& light)
    {
        const u32* existing = entityToRecord.Find(entity);
        if (existing != nullptr)
        {
            records[*existing].hasPointLight = true;
            records[*existing].pointLight = light;
            return;
        }

        SerializedEntity rec{};
        rec.hasPointLight = true;
        rec.pointLight = light;

        const u32 idx = static_cast<u32>(records.Size());
        records.PushBack(rec);
        recordEntities.PushBack(entity);
        entityToRecord.Insert(entity, idx);
    });

    ECS::Query<ECS::Read<SpotLightComponent>> spotLightQuery(registry);
    spotLightQuery.ForEachWithEntity([&](ECS::Entity entity, const SpotLightComponent& light)
    {
        const u32* existing = entityToRecord.Find(entity);
        if (existing != nullptr)
        {
            records[*existing].hasSpotLight = true;
            records[*existing].spotLight = light;
            return;
        }

        SerializedEntity rec{};
        rec.hasSpotLight = true;
        rec.spotLight = light;

        const u32 idx = static_cast<u32>(records.Size());
        records.PushBack(rec);
        recordEntities.PushBack(entity);
        entityToRecord.Insert(entity, idx);
    });

    ECS::Query<ECS::Read<SkylightComponent>> skylightQuery(registry);
    skylightQuery.ForEachWithEntity([&](ECS::Entity entity, const SkylightComponent& skylight)
    {
        const u32* existing = entityToRecord.Find(entity);
        if (existing != nullptr)
        {
            records[*existing].hasSkylight = true;
            records[*existing].skylight = skylight;
            return;
        }

        SerializedEntity rec{};
        rec.hasSkylight = true;
        rec.skylight = skylight;

        const u32 idx = static_cast<u32>(records.Size());
        records.PushBack(rec);
        recordEntities.PushBack(entity);
        entityToRecord.Insert(entity, idx);
    });

    ECS::Query<ECS::Read<SkyboxComponent>> skyboxQuery(registry);
    skyboxQuery.ForEachWithEntity([&](ECS::Entity entity, const SkyboxComponent& skybox)
    {
        const u32* existing = entityToRecord.Find(entity);
        if (existing != nullptr)
        {
            records[*existing].hasSkybox = true;
            records[*existing].skybox = skybox;
            return;
        }

        SerializedEntity rec{};
        rec.hasSkybox = true;
        rec.skybox = skybox;

        const u32 idx = static_cast<u32>(records.Size());
        records.PushBack(rec);
        recordEntities.PushBack(entity);
        entityToRecord.Insert(entity, idx);
    });

    ECS::Query<ECS::Read<SkeletalMeshComponent>> skeletalMeshQuery(registry);
    skeletalMeshQuery.ForEachWithEntity([&](ECS::Entity entity, const SkeletalMeshComponent&)
    {
        const u32* existing = entityToRecord.Find(entity);
        if (existing != nullptr)
        {
            records[*existing].hasSkeletalMesh = true;
            return;
        }

        SerializedEntity rec{};
        rec.hasSkeletalMesh = true;

        const u32 idx = static_cast<u32>(records.Size());
        records.PushBack(rec);
        recordEntities.PushBack(entity);
        entityToRecord.Insert(entity, idx);
    });

    ECS::Query<ECS::Read<SkeletalPoseComponent>> skeletalPoseQuery(registry);
    skeletalPoseQuery.ForEachWithEntity([&](ECS::Entity entity, const SkeletalPoseComponent&)
    {
        const u32* existing = entityToRecord.Find(entity);
        if (existing != nullptr)
        {
            records[*existing].hasSkeletalPose = true;
            return;
        }

        SerializedEntity rec{};
        rec.hasSkeletalPose = true;

        const u32 idx = static_cast<u32>(records.Size());
        records.PushBack(rec);
        recordEntities.PushBack(entity);
        entityToRecord.Insert(entity, idx);
    });

    ECS::Query<ECS::Read<AnimatorComponent>> animatorQuery(registry);
    animatorQuery.ForEachWithEntity([&](ECS::Entity entity, const AnimatorComponent& animator)
    {
        const u32* existing = entityToRecord.Find(entity);
        if (existing != nullptr)
        {
            records[*existing].hasAnimator = true;
            records[*existing].animator = animator;
            PrepareAnimatorForSerialization(records[*existing].animator);
            return;
        }

        SerializedEntity rec{};
        rec.hasAnimator = true;
        rec.animator = animator;
        PrepareAnimatorForSerialization(rec.animator);

        const u32 idx = static_cast<u32>(records.Size());
        records.PushBack(rec);
        recordEntities.PushBack(entity);
        entityToRecord.Insert(entity, idx);
    });

    ECS::Query<ECS::Read<AnimationPlayerComponent>> animationPlayerQuery(registry);
    animationPlayerQuery.ForEachWithEntity([&](ECS::Entity entity, const AnimationPlayerComponent& animationPlayer)
    {
        const u32* existing = entityToRecord.Find(entity);
        if (existing != nullptr)
        {
            records[*existing].hasAnimationPlayer = true;
            records[*existing].animationPlayer = animationPlayer;
            return;
        }

        SerializedEntity rec{};
        rec.hasAnimationPlayer = true;
        rec.animationPlayer = animationPlayer;

        const u32 idx = static_cast<u32>(records.Size());
        records.PushBack(rec);
        recordEntities.PushBack(entity);
        entityToRecord.Insert(entity, idx);
    });

    ECS::Query<ECS::Read<RenderSettingsComponent>> renderSettingsQuery(registry);
    renderSettingsQuery.ForEachWithEntity([&](ECS::Entity entity, const RenderSettingsComponent& renderSettings)
    {
        const u32* existing = entityToRecord.Find(entity);
        if (existing != nullptr)
        {
            records[*existing].hasRenderSettings = true;
            records[*existing].renderSettings = renderSettings;
            return;
        }

        SerializedEntity rec{};
        rec.hasRenderSettings = true;
        rec.renderSettings = renderSettings;

        const u32 idx = static_cast<u32>(records.Size());
        records.PushBack(rec);
        recordEntities.PushBack(entity);
        entityToRecord.Insert(entity, idx);
    });

    ECS::Query<ECS::Read<PostProcessSettingsComponent>> postProcessQuery(registry);
    postProcessQuery.ForEachWithEntity([&](ECS::Entity entity, const PostProcessSettingsComponent& settings)
    {
        const u32* existing = entityToRecord.Find(entity);
        if (existing != nullptr)
        {
            records[*existing].hasPostProcessSettings = true;
            records[*existing].postProcessSettings = settings;
            return;
        }

        SerializedEntity rec{};
        rec.hasPostProcessSettings = true;
        rec.postProcessSettings = settings;

        const u32 idx = static_cast<u32>(records.Size());
        records.PushBack(rec);
        recordEntities.PushBack(entity);
        entityToRecord.Insert(entity, idx);
    });

    ECS::Query<ECS::Read<Gameplay::CharacterControllerComponent>> characterControllerQuery(registry);
    characterControllerQuery.ForEachWithEntity(
        [&](ECS::Entity entity, const Gameplay::CharacterControllerComponent& characterController)
    {
        const u32* existing = entityToRecord.Find(entity);
        if (existing != nullptr)
        {
            records[*existing].hasCharacterController = true;
            records[*existing].characterController = characterController;
            return;
        }

        SerializedEntity rec{};
        rec.hasCharacterController = true;
        rec.characterController = characterController;

        const u32 idx = static_cast<u32>(records.Size());
        records.PushBack(rec);
        recordEntities.PushBack(entity);
        entityToRecord.Insert(entity, idx);
    });

    ECS::Query<ECS::Read<Gameplay::OrbitCameraComponent>> orbitCameraQuery(registry);
    orbitCameraQuery.ForEachWithEntity(
        [&](ECS::Entity entity, const Gameplay::OrbitCameraComponent& orbitCamera)
    {
        const u32* existing = entityToRecord.Find(entity);
        if (existing != nullptr)
        {
            records[*existing].hasOrbitCamera = true;
            records[*existing].orbitCamera = orbitCamera;
            return;
        }

        SerializedEntity rec{};
        rec.hasOrbitCamera = true;
        rec.orbitCamera = orbitCamera;

        const u32 idx = static_cast<u32>(records.Size());
        records.PushBack(rec);
        recordEntities.PushBack(entity);
        entityToRecord.Insert(entity, idx);
    });

    ECS::Query<ECS::Read<Gameplay::GameplayTagSetComponent>> gameplayTagSetQuery(registry);
    gameplayTagSetQuery.ForEachWithEntity(
        [&](ECS::Entity entity, const Gameplay::GameplayTagSetComponent& gameplayTagSet)
    {
        const u32* existing = entityToRecord.Find(entity);
        if (existing != nullptr)
        {
            records[*existing].hasGameplayTagSet = true;
            records[*existing].gameplayTagSet = gameplayTagSet;
            return;
        }

        SerializedEntity rec{};
        rec.hasGameplayTagSet = true;
        rec.gameplayTagSet = gameplayTagSet;

        const u32 idx = static_cast<u32>(records.Size());
        records.PushBack(rec);
        recordEntities.PushBack(entity);
        entityToRecord.Insert(entity, idx);
    });

    ECS::Query<ECS::Read<Gameplay::AbilityComponent>> abilityQuery(registry);
    abilityQuery.ForEachWithEntity(
        [&](ECS::Entity entity, const Gameplay::AbilityComponent& ability)
    {
        const u32* existing = entityToRecord.Find(entity);
        if (existing != nullptr)
        {
            records[*existing].hasAbility = true;
            records[*existing].ability = ability;
            return;
        }

        SerializedEntity rec{};
        rec.hasAbility = true;
        rec.ability = ability;

        const u32 idx = static_cast<u32>(records.Size());
        records.PushBack(rec);
        recordEntities.PushBack(entity);
        entityToRecord.Insert(entity, idx);
    });

    ECS::Query<ECS::Read<Gameplay::ScriptComponent>> scriptQuery(registry);
    scriptQuery.ForEachWithEntity(
        [&](ECS::Entity entity, const Gameplay::ScriptComponent& script)
    {
        const u32* existing = entityToRecord.Find(entity);
        if (existing != nullptr)
        {
            records[*existing].hasScript = true;
            records[*existing].script = script;
            return;
        }

        SerializedEntity rec{};
        rec.hasScript = true;
        rec.script = script;

        const u32 idx = static_cast<u32>(records.Size());
        records.PushBack(rec);
        recordEntities.PushBack(entity);
        entityToRecord.Insert(entity, idx);
    });

    ECS::Query<ECS::Read<VisualScriptComponent>> visualScriptQuery(registry);
    visualScriptQuery.ForEachWithEntity(
        [&](ECS::Entity entity, const VisualScriptComponent& visualScript)
    {
        const u32* existing = entityToRecord.Find(entity);
        if (existing != nullptr)
        {
            records[*existing].hasVisualScript = true;
            records[*existing].visualScript = visualScript;
            records[*existing].visualScript.graph = FlowScriptGraph{};
            return;
        }

        SerializedEntity rec{};
        rec.hasVisualScript = true;
        rec.visualScript = visualScript;
        rec.visualScript.graph = FlowScriptGraph{};

        const u32 idx = static_cast<u32>(records.Size());
        records.PushBack(rec);
        recordEntities.PushBack(entity);
        entityToRecord.Insert(entity, idx);
    });

    ECS::Query<ECS::Read<ParticleSystemComponent>> particleSystemQuery(registry);
    particleSystemQuery.ForEachWithEntity([&](ECS::Entity entity, const ParticleSystemComponent& particleSystem)
    {
        const u32* existing = entityToRecord.Find(entity);
        if (existing != nullptr)
        {
            records[*existing].hasParticleSystem = true;
            records[*existing].particleSystem = particleSystem;
            return;
        }

        SerializedEntity rec{};
        rec.hasParticleSystem = true;
        rec.particleSystem = particleSystem;

        const u32 idx = static_cast<u32>(records.Size());
        records.PushBack(rec);
        recordEntities.PushBack(entity);
        entityToRecord.Insert(entity, idx);
    });

    ECS::Query<ECS::Read<Physics::ColliderComponent>> colliderQuery(registry);
    colliderQuery.ForEachWithEntity([&](ECS::Entity entity, const Physics::ColliderComponent& collider)
    {
        const u32* existing = entityToRecord.Find(entity);
        if (existing != nullptr)
        {
            records[*existing].hasCollider = true;
            records[*existing].collider = collider;
            return;
        }

        SerializedEntity rec{};
        rec.hasCollider = true;
        rec.collider = collider;

        const u32 idx = static_cast<u32>(records.Size());
        records.PushBack(rec);
        recordEntities.PushBack(entity);
        entityToRecord.Insert(entity, idx);
    });

    ECS::Query<ECS::Read<Physics::PhysicsBodyComponent>> physicsBodyQuery(registry);
    physicsBodyQuery.ForEachWithEntity([&](ECS::Entity entity, const Physics::PhysicsBodyComponent& physicsBody)
    {
        const u32* existing = entityToRecord.Find(entity);
        if (existing != nullptr)
        {
            records[*existing].hasPhysicsBody = true;
            records[*existing].physicsBody = physicsBody;
            return;
        }

        SerializedEntity rec{};
        rec.hasPhysicsBody = true;
        rec.physicsBody = physicsBody;

        const u32 idx = static_cast<u32>(records.Size());
        records.PushBack(rec);
        recordEntities.PushBack(entity);
        entityToRecord.Insert(entity, idx);
    });

    for (usize i = 0; i < records.Size(); ++i)
    {
        if (!records[i].hasTransform || !records[i].transform.parent.IsValid())
        {
            records[i].parentSerializedIndex = -1;
            continue;
        }

        const u32* parentIndex = entityToRecord.Find(records[i].transform.parent);
        records[i].parentSerializedIndex = (parentIndex != nullptr) ? static_cast<i32>(*parentIndex) : -1;
    }

    for (usize i = 0; i < records.Size(); ++i)
    {
        RecoverTerrainFromTerrainPatchRecord(records[i]);
        if (records[i].hasTerrain)
        {
            NormalizeLegacyTerrainTransformScale(records[i], records[i].terrain);
        }
        EnsureTerrainSerializedMeshInvariant(records[i]);
    }

    String output(m_allocator);
    char line[32768] = {};
    std::snprintf(line, sizeof(line), "GENESIS_SCENE %u", kCurrentSceneVersion);
    AppendLine(output, line);

    std::snprintf(
        line,
        sizeof(line),
        "WORLD %llu %u",
        static_cast<unsigned long long>(world.GetName().GetHash()),
        world.IsActive() ? 1u : 0u);
    AppendLine(output, line);

    std::snprintf(line, sizeof(line), "COUNT %u", static_cast<u32>(records.Size()));
    AppendLine(output, line);

    for (usize i = 0; i < records.Size(); ++i)
    {
        const SerializedEntity& rec = records[i];

        const TransformComponent t = rec.hasTransform ? rec.transform : TransformComponent{};
        const ActiveComponent active = rec.hasActive ? rec.active : ActiveComponent{};
        const CameraComponent c = rec.hasCamera ? rec.camera : CameraComponent{};
        const MeshComponent mesh = rec.hasMesh ? rec.mesh : MeshComponent{};
        LegacyPrimitiveData p = rec.hasPrimitive ? rec.primitive : LegacyPrimitiveData{};
        if (rec.hasMesh)
        {
            p.primitiveType = static_cast<u32>(mesh.geometryType);
            p.meshAssetId = mesh.meshAssetId;
            p.visible = mesh.visible;
        }
        const MaterialComponent m = rec.hasMaterial ? rec.material : MaterialComponent{};
        const NameComponent n = rec.hasName ? rec.name : NameComponent{};
        const RenderSettingsComponent rs = rec.hasRenderSettings ? rec.renderSettings : RenderSettingsComponent{};
        const PostProcessSettingsComponent pp = rec.hasPostProcessSettings
            ? rec.postProcessSettings
            : PostProcessSettingsComponent{};
        const DirectionalLightComponent l = rec.hasDirectionalLight ? rec.directionalLight : DirectionalLightComponent{};
        const PointLightComponent pl = rec.hasPointLight ? rec.pointLight : PointLightComponent{};
        const SpotLightComponent sl = rec.hasSpotLight ? rec.spotLight : SpotLightComponent{};
        const SkylightComponent skl = rec.hasSkylight ? rec.skylight : SkylightComponent{};
        const SkyboxComponent skb = rec.hasSkybox ? rec.skybox : SkyboxComponent{};
        const Gameplay::CharacterControllerComponent cc = rec.hasCharacterController
            ? rec.characterController
            : Gameplay::CharacterControllerComponent{};
        const Gameplay::OrbitCameraComponent oc = rec.hasOrbitCamera
            ? rec.orbitCamera
            : Gameplay::OrbitCameraComponent{};
        const Gameplay::GameplayTagSetComponent gt = rec.hasGameplayTagSet
            ? rec.gameplayTagSet
            : Gameplay::GameplayTagSetComponent{};
        const Gameplay::AbilityComponent ability = rec.hasAbility
            ? rec.ability
            : Gameplay::AbilityComponent{};
        const Gameplay::ScriptComponent script = rec.hasScript
            ? rec.script
            : Gameplay::ScriptComponent{};
        const VisualScriptComponent visualScript = rec.hasVisualScript
            ? rec.visualScript
            : VisualScriptComponent{};
        const ParticleSystemComponent ps = rec.hasParticleSystem
            ? rec.particleSystem
            : ParticleSystemComponent{};
        const Physics::ColliderComponent col = rec.hasCollider
            ? rec.collider
            : Physics::ColliderComponent{};
        const Physics::PhysicsBodyComponent pb = rec.hasPhysicsBody
            ? rec.physicsBody
            : Physics::PhysicsBodyComponent{};
        const char* meshRuntimePathToken = (col.meshRuntimePath[0] != '\0')
            ? col.meshRuntimePath
            : "-";
        const u32 serializedColliderLayer = Physics::NormalizeLayerBit(col.layers.layer);
        const u32 serializedColliderMask = col.layers.mask;
        const AnimationPlayerComponent ap = rec.hasAnimationPlayer
            ? rec.animationPlayer
            : AnimationPlayerComponent{};

        Asset::AssetID legacyMaterialAssetId = mesh.materialAssetId;
        if (!mesh.materialSlots.empty())
        {
            legacyMaterialAssetId = mesh.materialSlots[0];
        }

        std::snprintf(
            line,
            sizeof(line),
            "E %u %u %u %u %u %u %d "
            "%.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g "
            "%u %.9g %.9g %.9g %.9g %.9g %.9g %.9g %u %.9g %.9g %.9g %.9g %.9g "
            "%u %u %llu %llu %u "
            "%u %llu %llu "
            "%.9g %.9g %.9g %.9g %.9g %.9g %.9g %u "
            "%u %u %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %u "
            "%u %u %u "
            "%u %u %.9g %.9g %.9g %u %.9g %.9g %.9g %.9g "
            "%u %u %.9g %u %u %.9g %u %.9g %u %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g",
            rec.hasTransform ? 1u : 0u,
            rec.hasCamera ? 1u : 0u,
            (rec.hasPrimitive || rec.hasMesh) ? 1u : 0u,
            rec.hasMesh ? 1u : 0u,
            rec.hasDirectionalLight ? 1u : 0u,
            rec.hasMaterial ? 1u : 0u,
            rec.parentSerializedIndex,
            t.localPosition.x,
            t.localPosition.y,
            t.localPosition.z,
            t.localRotation.x,
            t.localRotation.y,
            t.localRotation.z,
            t.localRotation.w,
            t.localScale.x,
            t.localScale.y,
            t.localScale.z,
            c.isActive ? 1u : 0u,
            c.camera.position.x,
            c.camera.position.y,
            c.camera.position.z,
            c.camera.orientation.x,
            c.camera.orientation.y,
            c.camera.orientation.z,
            c.camera.orientation.w,
            static_cast<u32>(c.camera.projectionMode),
            c.camera.fovY,
            c.camera.orthoSize,
            c.camera.nearPlane,
            c.camera.farPlane,
            c.camera.aspectRatio,
            p.primitiveType,
            p.meshAssetId.IsValid() ? 1u : 0u,
            static_cast<unsigned long long>(p.meshAssetId.high),
            static_cast<unsigned long long>(p.meshAssetId.low),
            p.visible ? 1u : 0u,
            legacyMaterialAssetId.IsValid() ? 1u : 0u,
            static_cast<unsigned long long>(legacyMaterialAssetId.high),
            static_cast<unsigned long long>(legacyMaterialAssetId.low),
            l.direction.x,
            l.direction.y,
            l.direction.z,
            l.color.x,
            l.color.y,
            l.color.z,
            l.intensity,
            l.castShadows ? 1u : 0u,
            static_cast<u32>(m.materialType),
            static_cast<u32>(m.alphaType),
            m.roughness,
            m.specular,
            m.metallic,
            m.alphaCutoff,
            m.baseColor.x,
            m.baseColor.y,
            m.baseColor.z,
            m.baseColor.w,
            m.textureIndex,
            rec.hasRenderSettings ? 1u : 0u,
            rs.enableFrustumCulling ? 1u : 0u,
            rs.enableOcclusionCulling ? 1u : 0u,
            rec.hasPostProcessSettings ? 1u : 0u,
            pp.enableSSAO ? 1u : 0u,
            pp.ssaoRadius,
            pp.ssaoBias,
            pp.ssaoIntensity,
            pp.enableFog ? 1u : 0u,
            pp.fogColor.x,
            pp.fogColor.y,
            pp.fogColor.z,
            pp.fogDensity,
            pp.enableExposure ? 1u : 0u,
            pp.autoExposure ? 1u : 0u,
            pp.exposure,
            pp.enableToneMapping ? 1u : 0u,
            pp.enableGammaCorrection ? 1u : 0u,
            pp.gamma,
            pp.enableColorGrading ? 1u : 0u,
            pp.saturation,
            static_cast<u32>(pp.antiAliasingMode),
            pp.fxaaEdgeThreshold,
            pp.fxaaSubpixelBlend,
            pp.smaaEdgeThreshold,
            pp.smaaMaxSearchSteps,
            pp.smaaCornerRounding,
            pp.taaBaseBlend,
            pp.taaMotionBlend,
            pp.taaDepthRejection,
            pp.taaSharpness);

        const usize postBloomOffset = std::strlen(line);
        std::snprintf(
            line + postBloomOffset,
            sizeof(line) - postBloomOffset,
            " %u %.9g %.9g",
            pp.enableBloom ? 1u : 0u,
            pp.bloomThreshold,
            pp.bloomIntensity);

        const usize lineLen = std::strlen(line);
        const u32 hasNameValue = rec.hasName && n.name[0] != '\0' ? 1u : 0u;
        const u32 nameLength = hasNameValue != 0u ? static_cast<u32>(std::strlen(n.name)) : 0u;
        if (hasNameValue != 0u)
        {
            std::snprintf(
                line + lineLen,
                sizeof(line) - lineLen,
                " %u %u %s",
                hasNameValue,
                nameLength,
                n.name);
        }
        else
        {
            std::snprintf(
                line + lineLen,
                sizeof(line) - lineLen,
                " %u %u",
                0u,
                0u);
        }

        const usize directionalOffset = std::strlen(line);
        std::snprintf(
            line + directionalOffset,
            sizeof(line) - directionalOffset,
            " %.9g %.9g %.9g %.9g %u %.9g",
            l.shadowBias,
            l.shadowNormalBias,
            l.cascadeSplitLambda,
            l.shadowDistance,
            l.dynamicShadowDistanceScaling ? 1u : 0u,
            l.rtShadowMaxDistanceOverride);

        const usize suffixOffset = std::strlen(line);
        std::snprintf(
            line + suffixOffset,
            sizeof(line) - suffixOffset,
            " %u %.9g %.9g %.9g %.9g %.9g %u %.9g"
            " %u %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %u %.9g"
            " %u %.9g %.9g %.9g %.9g %u %u %u %u %u %u %u %u %u",
            rec.hasPointLight ? 1u : 0u,
            pl.color.x,
            pl.color.y,
            pl.color.z,
            pl.intensity,
            pl.radius,
            pl.castShadows ? 1u : 0u,
            pl.shadowBias,
            rec.hasSpotLight ? 1u : 0u,
            sl.direction.x,
            sl.direction.y,
            sl.direction.z,
            sl.color.x,
            sl.color.y,
            sl.color.z,
            sl.intensity,
            sl.range,
            sl.innerAngle,
            sl.outerAngle,
            sl.castShadows ? 1u : 0u,
            sl.shadowBias,
            rec.hasSkylight ? 1u : 0u,
            skl.color.x,
            skl.color.y,
            skl.color.z,
            skl.intensity,
            static_cast<u32>(skl.sourceType),
            skl.realTimeRecapture ? 1u : 0u,
            skl.captureRevision,
            skl.specifiedCubemapTextureIndices[0],
            skl.specifiedCubemapTextureIndices[1],
            skl.specifiedCubemapTextureIndices[2],
            skl.specifiedCubemapTextureIndices[3],
            skl.specifiedCubemapTextureIndices[4],
            skl.specifiedCubemapTextureIndices[5]);

        const usize skyboxOffset = std::strlen(line);
        std::snprintf(
            line + skyboxOffset,
            sizeof(line) - skyboxOffset,
            " %u %u %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g"
            " %u %u %u %u %u %u"
            " %.9g %.9g %.9g %.9g"
            " %.9g %.9g %.9g %.9g",
            rec.hasSkybox ? 1u : 0u,
            static_cast<u32>(skb.mode),
            skb.gradientTopColor.x,
            skb.gradientTopColor.y,
            skb.gradientTopColor.z,
            skb.gradientHorizonColor.x,
            skb.gradientHorizonColor.y,
            skb.gradientHorizonColor.z,
            skb.gradientBottomColor.x,
            skb.gradientBottomColor.y,
            skb.gradientBottomColor.z,
            skb.gradientExponent,
            skb.cubemapTextureIndices[0],
            skb.cubemapTextureIndices[1],
            skb.cubemapTextureIndices[2],
            skb.cubemapTextureIndices[3],
            skb.cubemapTextureIndices[4],
            skb.cubemapTextureIndices[5],
            skb.cubemapTint.x,
            skb.cubemapTint.y,
            skb.cubemapTint.z,
            skb.cubemapExposure,
            skb.ambientColor.x,
            skb.ambientColor.y,
            skb.ambientColor.z,
            skb.ambientIntensity);

        const u32 slotCountToWrite = static_cast<u32>(mesh.materialSlots.size());
        const usize msStart = std::strlen(line);
        std::snprintf(
            line + msStart,
            sizeof(line) - msStart,
            " MS %u",
            static_cast<unsigned int>(slotCountToWrite));

        for (u32 slotIndex = 0; slotIndex < slotCountToWrite; ++slotIndex)
        {
            const usize slotStart = std::strlen(line);
            std::snprintf(
                line + slotStart,
                sizeof(line) - slotStart,
                " %llu %llu",
                static_cast<unsigned long long>(mesh.materialSlots[slotIndex].high),
                static_cast<unsigned long long>(mesh.materialSlots[slotIndex].low));
        }

        const usize shadowStart = std::strlen(line);
        std::snprintf(
            line + shadowStart,
            sizeof(line) - shadowStart,
            " SH %u",
            mesh.castShadows ? 1u : 0u);

        const u32 subMeshShadowCountToWrite = static_cast<u32>(mesh.subMeshCastShadows.size());
        const usize subShadowStart = std::strlen(line);
        std::snprintf(
            line + subShadowStart,
            sizeof(line) - subShadowStart,
            " SMS %u",
            static_cast<unsigned int>(subMeshShadowCountToWrite));
        for (u32 subMeshShadowIndex = 0; subMeshShadowIndex < subMeshShadowCountToWrite; ++subMeshShadowIndex)
        {
            const usize valueStart = std::strlen(line);
            std::snprintf(
                line + valueStart,
                sizeof(line) - valueStart,
                " %u",
                mesh.subMeshCastShadows[subMeshShadowIndex] != 0u ? 1u : 0u);
        }

        const u32 subMeshCollisionCountToWrite = static_cast<u32>(mesh.subMeshEnableCollisions.size());
        const usize subCollisionStart = std::strlen(line);
        std::snprintf(
            line + subCollisionStart,
            sizeof(line) - subCollisionStart,
            " SMC %u",
            static_cast<unsigned int>(subMeshCollisionCountToWrite));
        for (u32 subMeshCollisionIndex = 0; subMeshCollisionIndex < subMeshCollisionCountToWrite; ++subMeshCollisionIndex)
        {
            const usize valueStart = std::strlen(line);
            std::snprintf(
                line + valueStart,
                sizeof(line) - valueStart,
                " %u",
                mesh.subMeshEnableCollisions[subMeshCollisionIndex] != 0u ? 1u : 0u);
        }

        const usize ccStart = std::strlen(line);
        std::snprintf(
            line + ccStart,
            sizeof(line) - ccStart,
            " CC %u %.9g %.9g %.9g %.9g %.9g %.9g %u %.9g %.9g",
            rec.hasCharacterController ? 1u : 0u,
            cc.moveSpeed,
            cc.jumpVelocity,
            cc.gravity,
            cc.velocity.x,
            cc.velocity.y,
            cc.velocity.z,
            cc.grounded ? 1u : 0u,
            cc.lookSensitivity,
            cc.lookPitchLimitDegrees);

        const usize ocStart = std::strlen(line);
        i32 orbitTargetSerializedIndex = -1;
        if (oc.target.IsValid())
        {
            const u32* targetRecord = entityToRecord.Find(oc.target);
            if (targetRecord != nullptr)
            {
                orbitTargetSerializedIndex = static_cast<i32>(*targetRecord);
            }
        }
        std::snprintf(
            line + ocStart,
            sizeof(line) - ocStart,
            " OC %u %d %.9g %.9g %.9g %.9g %.9g %u %u %.9g %.9g %.9g %.9g %.9g",
            rec.hasOrbitCamera ? 1u : 0u,
            orbitTargetSerializedIndex,
            oc.distance,
            oc.yaw,
            oc.pitch,
            oc.minPitch,
            oc.maxPitch,
            oc.enableCollision ? 1u : 0u,
            oc.enableLag ? 1u : 0u,
            oc.lagSpeed,
            oc.lookSmoothingSharpness,
            oc.currentPosition.x,
            oc.currentPosition.y,
            oc.currentPosition.z);

        const usize colStart = std::strlen(line);
        std::snprintf(
            line + colStart,
            sizeof(line) - colStart,
            " COL %u %u %u %u %u %u %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %u %s",
            rec.hasCollider ? 1u : 0u,
            static_cast<u32>(col.type),
            col.isTrigger ? 1u : 0u,
            serializedColliderLayer,
            serializedColliderMask,
            col.useMeshBounds ? 1u : 0u,
            col.halfExtents.x,
            col.halfExtents.y,
            col.halfExtents.z,
            col.radius,
            col.height,
            col.centerOffset.x,
            col.centerOffset.y,
            col.centerOffset.z,
            col.planeExtents.x,
            col.planeExtents.y,
            col.planeExtents.z,
            col.meshBoundsHalfExtents.x,
            col.meshBoundsHalfExtents.y,
            col.meshBoundsHalfExtents.z,
            col.meshRuntimePath[0] != '\0' ? 1u : 0u,
            meshRuntimePathToken);

        const usize animStart = std::strlen(line);
        std::snprintf(
            line + animStart,
            sizeof(line) - animStart,
            " AN %u %u %u %u %u %.9g %d %.9g %llu %llu",
            rec.hasSkeletalMesh ? 1u : 0u,
            rec.hasSkeletalPose ? 1u : 0u,
            rec.hasAnimator ? 1u : 0u,
            rec.hasAnimationPlayer ? 1u : 0u,
            ap.playing ? 1u : 0u,
            ap.speed,
            ap.selectedClipIndex,
            ap.currentTime,
            static_cast<unsigned long long>(ap.animationAssetId.high),
            static_cast<unsigned long long>(ap.animationAssetId.low));

        if (rec.hasAnimator)
        {
            AnimatorComponent serializedAnimator = rec.animator;
            PrepareAnimatorForSerialization(serializedAnimator);
            AppendAnimatorGraphToken(line, sizeof(line), serializedAnimator);
            AppendAnimatorControllerToken(line, sizeof(line), serializedAnimator);
        }

        const u32 tagCount = std::min(gt.tagCount, Gameplay::GameplayTagSetComponent::kMaxTags);
        const Gameplay::GameplayTagRegistry& tagRegistry = Gameplay::GameplayTagRegistry::Get();
        const usize tagStart = std::strlen(line);
        std::snprintf(
            line + tagStart,
            sizeof(line) - tagStart,
            " GT %u %u",
            rec.hasGameplayTagSet ? 1u : 0u,
            tagCount);
        for (u32 tagIndex = 0; tagIndex < tagCount; ++tagIndex)
        {
            char tagToken[256] = {};
            BuildGameplayTagToken(tagRegistry, gt.tags[tagIndex], tagToken, sizeof(tagToken));

            const usize tagValueStart = std::strlen(line);
            std::snprintf(
                line + tagValueStart,
                sizeof(line) - tagValueStart,
                " %s",
                tagToken);
        }

        const u32 abilitySlotCount = std::min(ability.slotCount, Gameplay::AbilityComponent::kMaxAbilities);
        const usize abilityStart = std::strlen(line);
        std::snprintf(
            line + abilityStart,
            sizeof(line) - abilityStart,
            " AB %u %u %u",
            rec.hasAbility ? 1u : 0u,
            ability.enabled ? 1u : 0u,
            abilitySlotCount);
        for (u32 slotIndex = 0; slotIndex < abilitySlotCount; ++slotIndex)
        {
            const Gameplay::AbilitySlot& slot = ability.slots[slotIndex];
            char requiredToken[256] = {};
            char blockedToken[256] = {};
            char grantToken[256] = {};
            BuildGameplayTagToken(tagRegistry, slot.requiredTag, requiredToken, sizeof(requiredToken));
            BuildGameplayTagToken(tagRegistry, slot.blockedTag, blockedToken, sizeof(blockedToken));
            BuildGameplayTagToken(tagRegistry, slot.grantTagWhileActive, grantToken, sizeof(grantToken));

            const usize slotStart = std::strlen(line);
            std::snprintf(
                line + slotStart,
                sizeof(line) - slotStart,
                " %llu %llu %.9g %.9g %u %u %u %u %s %s %s",
                static_cast<unsigned long long>(slot.abilityTag.GetHash()),
                static_cast<unsigned long long>(slot.inputAction.GetHash()),
                slot.cooldownSeconds,
                slot.durationSeconds,
                slot.activateOnPressed ? 1u : 0u,
                slot.activateOnHeld ? 1u : 0u,
                slot.endOnRelease ? 1u : 0u,
                slot.autoActivateOnBeginPlay ? 1u : 0u,
                requiredToken,
                blockedToken,
                grantToken);
        }

        const u32 scriptCount = rec.hasScript
            ? static_cast<u32>(script.scripts.size())
            : 0u;
        const char* scriptPathToken = (scriptCount > 0u && !script.scripts[0].scriptPath.empty())
            ? script.scripts[0].scriptPath.c_str()
            : "-";
        const usize scriptStart = std::strlen(line);
        std::snprintf(
            line + scriptStart,
            sizeof(line) - scriptStart,
            " SC %u %s",
            rec.hasScript ? 1u : 0u,
            scriptPathToken);

        const usize scriptListStart = std::strlen(line);
        std::snprintf(
            line + scriptListStart,
            sizeof(line) - scriptListStart,
            " SCX %u",
            scriptCount);
        for (u32 scriptIndex = 0; scriptIndex < scriptCount; ++scriptIndex)
        {
            const char* token = script.scripts[scriptIndex].scriptPath.empty()
                ? "-"
                : script.scripts[scriptIndex].scriptPath.c_str();
            const usize tokenStart = std::strlen(line);
            std::snprintf(line + tokenStart, sizeof(line) - tokenStart, " %s", token);
        }

        const usize scriptValuesStart = std::strlen(line);
        std::snprintf(
            line + scriptValuesStart,
            sizeof(line) - scriptValuesStart,
            " SCV %u",
            scriptCount);
        for (u32 scriptIndex = 0; scriptIndex < scriptCount; ++scriptIndex)
        {
            const Gameplay::ScriptComponent::ScriptInstance& scriptEntry = script.scripts[scriptIndex];

            auto appendNumericMap = [&](const std::unordered_map<std::string, f64>& valueMap)
            {
                std::vector<std::pair<std::string, f64>> sortedValues{};
                sortedValues.reserve(valueMap.size());
                for (const auto& [name, value] : valueMap)
                {
                    sortedValues.emplace_back(name, value);
                }

                std::sort(
                    sortedValues.begin(),
                    sortedValues.end(),
                    [](const std::pair<std::string, f64>& a, const std::pair<std::string, f64>& b)
                    {
                        return a.first < b.first;
                    });

                const usize valueCountStart = std::strlen(line);
                std::snprintf(
                    line + valueCountStart,
                    sizeof(line) - valueCountStart,
                    " %u",
                    static_cast<unsigned int>(sortedValues.size()));

                for (const auto& [name, value] : sortedValues)
                {
                    char nameToken[1024] = {};
                    EncodeAnimatorStringToken(name, nameToken, sizeof(nameToken));

                    const usize valueStart = std::strlen(line);
                    std::snprintf(
                        line + valueStart,
                        sizeof(line) - valueStart,
                        " %s %.17g",
                        nameToken,
                        static_cast<double>(value));
                }
            };

            appendNumericMap(scriptEntry.numericState);
            appendNumericMap(scriptEntry.privateNumericState);

            std::vector<std::pair<std::string, std::string>> sortedAnimatorValues{};
            sortedAnimatorValues.reserve(scriptEntry.publicAnimatorAssets.size());
            for (const auto& [name, pathValue] : scriptEntry.publicAnimatorAssets)
            {
                sortedAnimatorValues.emplace_back(name, pathValue);
            }

            std::sort(
                sortedAnimatorValues.begin(),
                sortedAnimatorValues.end(),
                [](const std::pair<std::string, std::string>& a, const std::pair<std::string, std::string>& b)
                {
                    return a.first < b.first;
                });

            const usize animatorValueCountStart = std::strlen(line);
            std::snprintf(
                line + animatorValueCountStart,
                sizeof(line) - animatorValueCountStart,
                " %u",
                static_cast<unsigned int>(sortedAnimatorValues.size()));

            for (const auto& [name, pathValue] : sortedAnimatorValues)
            {
                char nameToken[1024] = {};
                char pathToken[2048] = {};
                EncodeAnimatorStringToken(name, nameToken, sizeof(nameToken));
                EncodeAnimatorStringToken(pathValue, pathToken, sizeof(pathToken));

                const usize valueStart = std::strlen(line);
                std::snprintf(
                    line + valueStart,
                    sizeof(line) - valueStart,
                    " %s %s",
                    nameToken,
                    pathToken);
            }
        }

        char visualScriptPathToken[2048] = {};
        EncodeAnimatorStringToken(
            visualScript.scriptAssetPath,
            visualScriptPathToken,
            sizeof(visualScriptPathToken));
        const usize visualScriptStart = std::strlen(line);
        std::snprintf(
            line + visualScriptStart,
            sizeof(line) - visualScriptStart,
            " VS %u %llu %llu %s",
            rec.hasVisualScript ? 1u : 0u,
            static_cast<unsigned long long>(visualScript.scriptAssetId.high),
            static_cast<unsigned long long>(visualScript.scriptAssetId.low),
            visualScriptPathToken);

        const usize uvStart = std::strlen(line);
        std::snprintf(
            line + uvStart,
            sizeof(line) - uvStart,
            " UV %u %.9g %.9g %.9g %.9g %.9g %.9g %.9g",
            static_cast<u32>(m.uvType),
            m.uvTiling.x,
            m.uvTiling.y,
            m.uvOffset.x,
            m.uvOffset.y,
            m.uvScrollSpeed.x,
            m.uvScrollSpeed.y,
            m.uvRotationSpeed);

        const usize emStart = std::strlen(line);
        std::snprintf(
            line + emStart,
            sizeof(line) - emStart,
            " EM %.9g %.9g %.9g %.9g %llu %llu",
            m.emissiveColor.x,
            m.emissiveColor.y,
            m.emissiveColor.z,
            m.emissiveIntensity,
            static_cast<unsigned long long>(m.emissiveTextureAssetId.high),
            static_cast<unsigned long long>(m.emissiveTextureAssetId.low));

        const usize fgStart = std::strlen(line);
        std::snprintf(
            line + fgStart,
            sizeof(line) - fgStart,
            " FG %u %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g",
            m.foliageGradientEnabled ? 1u : 0u,
            m.foliageRootColor.x,
            m.foliageRootColor.y,
            m.foliageRootColor.z,
            m.foliageTipColor.x,
            m.foliageTipColor.y,
            m.foliageTipColor.z,
            m.foliageGradientStrength,
            std::clamp(m.foliageAlbedoInfluence, 0.0f, 1.0f));

        const usize rwStart = std::strlen(line);
        std::snprintf(
            line + rwStart,
            sizeof(line) - rwStart,
            " RW %u %u %.9g %.9g %.9g %.9g",
            rs.enableWind ? 1u : 0u,
            rs.freezeWindTime ? 1u : 0u,
            rs.windSpeed,
            rs.windStrength,
            rs.windDirection.x,
            rs.windDirection.y);

        const usize pbStart = std::strlen(line);
        std::snprintf(
            line + pbStart,
            sizeof(line) - pbStart,
            " PB %u %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %u %u %u",
            rec.hasPhysicsBody ? 1u : 0u,
            pb.mass,
            pb.inverseMass,
            pb.friction,
            pb.linearDamping,
            pb.angularDamping,
            pb.velocity.x,
            pb.velocity.y,
            pb.velocity.z,
            pb.angularVelocity.x,
            pb.angularVelocity.y,
            pb.angularVelocity.z,
            static_cast<u32>(pb.bodyType),
            pb.useGravity ? 1u : 0u,
            static_cast<u32>(pb.interpolation));

        const usize psStart = std::strlen(line);
        std::snprintf(
            line + psStart,
            sizeof(line) - psStart,
            " PS %u %u %u %u %u"
            " %.9g %.9g %.9g %.9g %.9g %.9g"
            " %.9g %.9g %.9g"
            " %.9g %.9g %.9g %.9g"
            " %.9g %.9g %.9g %.9g"
            " %.9g %.9g"
            " %u",
            rec.hasParticleSystem ? 1u : 0u,
            ps.playing ? 1u : 0u,
            ps.looping ? 1u : 0u,
            ps.worldSpace ? 1u : 0u,
            ps.maxParticles,
            ps.emissionRate,
            ps.duration,
            ps.lifetimeMin,
            ps.lifetimeMax,
            ps.startSpeed,
            ps.speedRandomness,
            ps.gravity.x,
            ps.gravity.y,
            ps.gravity.z,
            ps.startColor.x,
            ps.startColor.y,
            ps.startColor.z,
            ps.startColor.w,
            ps.endColor.x,
            ps.endColor.y,
            ps.endColor.z,
            ps.endColor.w,
            ps.startSize,
            ps.endSize,
            ps.randomSeed);

        const usize psxStart = std::strlen(line);
        std::snprintf(
            line + psxStart,
            sizeof(line) - psxStart,
            " PSX %u %.9g %.9g %.9g %u %.9g %u %.9g %.9g %.9g %.9g %.9g %u %.9g %u %u %u %llu %llu",
            static_cast<u32>(ps.shapeType),
            ps.coneRadius,
            ps.coneLength,
            ps.coneAngleDegrees,
            ps.coneEmitFromVolume ? 1u : 0u,
            ps.sphereRadius,
            ps.sphereEmitFromVolume ? 1u : 0u,
            ps.boxExtents.x,
            ps.boxExtents.y,
            ps.boxExtents.z,
            ps.cylinderRadius,
            ps.cylinderHeight,
            ps.cylinderEmitFromVolume ? 1u : 0u,
            ps.hemisphereRadius,
            ps.hemisphereEmitFromVolume ? 1u : 0u,
            static_cast<u32>(ps.renderType),
            static_cast<u32>(ps.meshGeometryType),
            static_cast<unsigned long long>(ps.spriteMaterialAssetId.high),
            static_cast<unsigned long long>(ps.spriteMaterialAssetId.low));

        const usize activeStart = std::strlen(line);
        std::snprintf(
            line + activeStart,
            sizeof(line) - activeStart,
            " AC %u %u",
            rec.hasActive ? 1u : 0u,
            active.active ? 1u : 0u);

        AppendLine(output, line);
    }

    static constexpr u32 kTerrainHeightsPerLine = 128u;
    static constexpr u32 kTerrainSplatTexelsPerLine = 32u;
    for (usize i = 0; i < records.Size(); ++i)
    {
        const SerializedEntity& rec = records[i];
        if (!rec.hasTerrain)
        {
            continue;
        }

        const TerrainComponent& terrain = rec.terrain;
        std::snprintf(
            line,
            sizeof(line),
            "TRN %u %u %.9g %.9g %.9g %u %u %u %.9g %llu %llu %u %u %d %u %u %.9g %.9g %.9g %.9g %.9g %u %.9g %.9g",
            static_cast<unsigned int>(i),
            static_cast<u32>(terrain.type),
            terrain.width,
            terrain.length,
            terrain.maxHeight,
            terrain.heightResolution,
            terrain.detailResolution,
            terrain.chunkResolution,
            terrain.lodDistances[1],
            static_cast<unsigned long long>(terrain.material.high),
            static_cast<unsigned long long>(terrain.material.low),
            terrain.castShadows ? 1u : 0u,
            terrain.receiveShadows ? 1u : 0u,
            terrain.selectedPaintLayer,
            terrain.splatMapResolution,
            terrain.enableLOD ? 1u : 0u,
            terrain.lodDistances[0],
            terrain.lodDistances[1],
            terrain.lodDistances[2],
            terrain.lodDistances[3],
            terrain.lodHysteresis,
            terrain.useLODSkirts ? 1u : 0u,
            terrain.skirtDepth,
            terrain.maxRenderDistance);
        AppendLine(output, line);

        for (u32 layerIndex = 0; layerIndex < static_cast<u32>(terrain.paintLayers.size()); ++layerIndex)
        {
            const TerrainMaterialLayer& layer = terrain.paintLayers[layerIndex];
            char nameToken[512] = {};
            EncodeAnimatorStringToken(layer.name, nameToken, sizeof(nameToken));
            std::snprintf(
                line,
                sizeof(line),
                "TPL %u %u %u %s %llu %llu %llu %llu %llu %llu %llu %llu %.9g %.9g %.9g %.9g %u %u %u %u %u %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %u %u %u %.9g %.9g %.9g %u %u",
                static_cast<unsigned int>(i),
                layerIndex,
                terrain.paintLayerUsed[layerIndex] ? 1u : 0u,
                nameToken,
                static_cast<unsigned long long>(layer.material.high),
                static_cast<unsigned long long>(layer.material.low),
                static_cast<unsigned long long>(layer.albedoTexture.high),
                static_cast<unsigned long long>(layer.albedoTexture.low),
                static_cast<unsigned long long>(layer.normalTexture.high),
                static_cast<unsigned long long>(layer.normalTexture.low),
                static_cast<unsigned long long>(layer.ormTexture.high),
                static_cast<unsigned long long>(layer.ormTexture.low),
                layer.tiling,
                layer.normalStrength,
                layer.roughness,
                layer.metallic,
                layer.visible ? 1u : 0u,
                layer.locked ? 1u : 0u,
                layer.weightmapIndex,
                layer.channelIndex,
                layer.autoRule.enabled ? 1u : 0u,
                layer.autoRule.minWorldHeight,
                layer.autoRule.maxWorldHeight,
                layer.autoRule.heightBlendRange,
                layer.autoRule.minSlopeDegrees,
                layer.autoRule.maxSlopeDegrees,
                layer.autoRule.slopeBlendRange,
                layer.autoRule.noiseScale,
                layer.autoRule.noiseStrength,
                layer.autoRule.weight,
                static_cast<u32>(layer.autoPaintMode),
                static_cast<u32>(layer.type),
                layer.autoPlacement.enabled ? 1u : 0u,
                layer.autoPlacement.noiseScale,
                layer.autoPlacement.noiseStrength,
                layer.autoPlacement.globalBlendSoftness,
                layer.autoPlacement.normalizeSlotWeights ? 1u : 0u,
                static_cast<u32>(layer.autoPlacement.manualInteractionMode));
            AppendLine(output, line);

            if (layer.type == TerrainLayerType::AutoPlacement)
            {
                for (u32 slotIndex = 0u; slotIndex < static_cast<u32>(layer.autoPlacement.slots.size()); ++slotIndex)
                {
                    const TerrainAutoPlacementMaterialSlot& slot = layer.autoPlacement.slots[slotIndex];
                    char slotNameToken[512] = {};
                    EncodeAnimatorStringToken(slot.name, slotNameToken, sizeof(slotNameToken));
                    std::snprintf(
                        line,
                        sizeof(line),
                        "TAP %u %u %u %s %llu %llu %.9g %.9g %.9g %.9g %.9g %.9g %.9g",
                        static_cast<unsigned int>(i),
                        layerIndex,
                        slotIndex,
                        slotNameToken,
                        static_cast<unsigned long long>(slot.material.high),
                        static_cast<unsigned long long>(slot.material.low),
                        slot.minHeight,
                        slot.maxHeight,
                        slot.heightBlendRange,
                        slot.minSlopeDegrees,
                        slot.maxSlopeDegrees,
                        slot.slopeBlendRange,
                        slot.weight);
                    AppendLine(output, line);
                }
            }
        }

        const u32 sampleCount = static_cast<u32>(terrain.heightData.size());
        for (u32 sampleStart = 0; sampleStart < sampleCount; sampleStart += kTerrainHeightsPerLine)
        {
            const u32 chunkCount = std::min(kTerrainHeightsPerLine, sampleCount - sampleStart);
            std::snprintf(
                line,
                sizeof(line),
                "THD %u %u %u",
                static_cast<unsigned int>(i),
                sampleStart,
                chunkCount);

            for (u32 chunkOffset = 0; chunkOffset < chunkCount; ++chunkOffset)
            {
                const usize valueStart = std::strlen(line);
                std::snprintf(
                    line + valueStart,
                    sizeof(line) - valueStart,
                    " %.9g",
                    terrain.heightData[static_cast<usize>(sampleStart + chunkOffset)]);
            }

            AppendLine(output, line);
        }

        for (u32 splatMapIndex = 0; splatMapIndex < static_cast<u32>(terrain.weightmaps.size()); ++splatMapIndex)
        {
            const TerrainWeightmap& weightmap = terrain.weightmaps[splatMapIndex];
            std::snprintf(
                line,
                sizeof(line),
                "TSM %u %u %u %u %u",
                static_cast<unsigned int>(i),
                splatMapIndex,
                weightmap.resolution,
                weightmap.resolution,
                static_cast<u32>(weightmap.weights.size()));
            AppendLine(output, line);

            const u32 texelCount = static_cast<u32>(weightmap.weights.size());
            for (u32 texelStart = 0; texelStart < texelCount; texelStart += kTerrainSplatTexelsPerLine)
            {
                const u32 chunkCount = std::min(kTerrainSplatTexelsPerLine, texelCount - texelStart);
                std::snprintf(
                    line,
                    sizeof(line),
                    "TSW %u %u %u %u",
                    static_cast<unsigned int>(i),
                    splatMapIndex,
                    texelStart,
                    chunkCount);

                for (u32 chunkOffset = 0; chunkOffset < chunkCount; ++chunkOffset)
                {
                    const glm::vec4& weight = weightmap.weights[static_cast<usize>(texelStart + chunkOffset)];
                    const usize valueStart = std::strlen(line);
                    std::snprintf(
                        line + valueStart,
                        sizeof(line) - valueStart,
                        " %.9g %.9g %.9g %.9g",
                        weight.x,
                        weight.y,
                        weight.z,
                        weight.w);
                }

                AppendLine(output, line);
            }
        }

        const TerrainFoliageComponent& foliage = terrain.foliage;
        std::snprintf(
            line,
            sizeof(line),
            "TFH %u %llu %u %u",
            static_cast<unsigned int>(i),
            static_cast<unsigned long long>(foliage.nextInstanceId),
            static_cast<u32>(foliage.foliageTypes.size()),
            static_cast<u32>(foliage.instances.size()));
        AppendLine(output, line);

        for (u32 foliageTypeIndex = 0u;
             foliageTypeIndex < static_cast<u32>(foliage.foliageTypes.size());
             ++foliageTypeIndex)
        {
            const FoliageType& type = foliage.foliageTypes[foliageTypeIndex];
            const Asset::AssetID legacyMaterial = !type.materialSlots.empty()
                ? type.materialSlots[0]
                : type.material;
            char nameToken[512] = {};
            EncodeAnimatorStringToken(type.name, nameToken, sizeof(nameToken));

            std::snprintf(
                line,
                sizeof(line),
                "TFT %u %u %s %u %llu %llu %llu %llu %llu %llu %u %.9g %.9g %.9g %.9g %u %u %u %u %.9g %.9g %.9g %.9g %.9g %.9g %u %d %.9g %u %u %u",
                static_cast<unsigned int>(i),
                foliageTypeIndex,
                nameToken,
                static_cast<u32>(type.renderType),
                static_cast<unsigned long long>(type.mesh.high),
                static_cast<unsigned long long>(type.mesh.low),
                static_cast<unsigned long long>(legacyMaterial.high),
                static_cast<unsigned long long>(legacyMaterial.low),
                static_cast<unsigned long long>(type.grassShader.high),
                static_cast<unsigned long long>(type.grassShader.low),
                type.enabled ? 1u : 0u,
                type.density,
                type.minScale,
                type.maxScale,
                type.minSpacing,
                type.randomYaw ? 1u : 0u,
                type.alignToSurface ? 1u : 0u,
                type.paintOnTerrain ? 1u : 0u,
                type.paintOnStaticMeshes ? 1u : 0u,
                type.minSlope,
                type.maxSlope,
                type.minHeight,
                type.maxHeight,
                type.cullStartDistance,
                type.cullEndDistance,
                type.useLayerMask ? 1u : 0u,
                type.terrainLayerIndex,
                type.minLayerWeight,
                static_cast<u32>(type.grassFloatParameters.size()),
                static_cast<u32>(type.grassVectorParameters.size()),
                static_cast<u32>(type.grassTextureParameters.size()));
            AppendLine(output, line);

            std::snprintf(
                line,
                sizeof(line),
                "TFS %u %u %u %u %u",
                static_cast<unsigned int>(i),
                foliageTypeIndex,
                type.castShadows ? 1u : 0u,
                type.receiveShadows ? 1u : 0u,
                type.enableCollisions ? 1u : 0u);
            AppendLine(output, line);

            std::snprintf(
                line,
                sizeof(line),
                "TFM %u %u %u",
                static_cast<unsigned int>(i),
                foliageTypeIndex,
                static_cast<u32>(type.materialSlots.size()));
            for (const Asset::AssetID materialSlot : type.materialSlots)
            {
                const usize lineLength = std::strlen(line);
                std::snprintf(
                    line + lineLength,
                    sizeof(line) - lineLength,
                    " %llu %llu",
                    static_cast<unsigned long long>(materialSlot.high),
                    static_cast<unsigned long long>(materialSlot.low));
            }
            AppendLine(output, line);

            for (u32 paramIndex = 0u;
                 paramIndex < static_cast<u32>(type.grassFloatParameters.size());
                 ++paramIndex)
            {
                const FoliageType::GrassFloatParameter& param = type.grassFloatParameters[paramIndex];
                char paramNameToken[512] = {};
                EncodeAnimatorStringToken(param.name, paramNameToken, sizeof(paramNameToken));
                std::snprintf(
                    line,
                    sizeof(line),
                    "TFF %u %u %u %s %.9g",
                    static_cast<unsigned int>(i),
                    foliageTypeIndex,
                    paramIndex,
                    paramNameToken,
                    param.value);
                AppendLine(output, line);
            }

            for (u32 paramIndex = 0u;
                 paramIndex < static_cast<u32>(type.grassVectorParameters.size());
                 ++paramIndex)
            {
                const FoliageType::GrassVectorParameter& param = type.grassVectorParameters[paramIndex];
                char paramNameToken[512] = {};
                EncodeAnimatorStringToken(param.name, paramNameToken, sizeof(paramNameToken));
                std::snprintf(
                    line,
                    sizeof(line),
                    "TFV %u %u %u %s %.9g %.9g %.9g %.9g",
                    static_cast<unsigned int>(i),
                    foliageTypeIndex,
                    paramIndex,
                    paramNameToken,
                    param.value.x,
                    param.value.y,
                    param.value.z,
                    param.value.w);
                AppendLine(output, line);
            }

            for (u32 paramIndex = 0u;
                 paramIndex < static_cast<u32>(type.grassTextureParameters.size());
                 ++paramIndex)
            {
                const FoliageType::GrassTextureParameter& param = type.grassTextureParameters[paramIndex];
                char paramNameToken[512] = {};
                EncodeAnimatorStringToken(param.name, paramNameToken, sizeof(paramNameToken));
                std::snprintf(
                    line,
                    sizeof(line),
                    "TFX %u %u %u %s %llu %llu",
                    static_cast<unsigned int>(i),
                    foliageTypeIndex,
                    paramIndex,
                    paramNameToken,
                    static_cast<unsigned long long>(param.texture.high),
                    static_cast<unsigned long long>(param.texture.low));
                AppendLine(output, line);
            }

            if (IsProceduralGrassRenderType(type.renderType))
            {
std::snprintf(
                    line,
                    sizeof(line),
                    "TFP %u %u %u %.9g %.9g %.9g %.9g %u %.9g %u %u %u %.9g %u",
                    static_cast<unsigned int>(i),
                    foliageTypeIndex,
                    type.proceduralSeed,
                    type.proceduralCellSize,
                    type.proceduralCullDistance,
                    type.proceduralPatchScale,
                    type.proceduralPatchThreshold,
                    type.proceduralCandidatesPerAxis,
                    type.proceduralJitterStrength,
                    type.proceduralDensityMapResolution,
                    static_cast<u32>(type.proceduralLayerBlendMode),
                    static_cast<u32>(type.proceduralAllowedTerrainLayers.size()),
                    type.proceduralBaseDensity,
                    static_cast<u32>(type.proceduralSpawnMode));
                AppendLine(output, line);

                std::snprintf(
                    line,
                    sizeof(line),
                    "TFC %u %u %u %u %u %.9g %.9g %u %.9g %.9g %.9g %.9g %.9g %.9g %.9g",
                    static_cast<unsigned int>(i),
                    foliageTypeIndex,
                    type.cellsPerRenderChunk,
                    static_cast<u32>(type.enableChunkFrustumCulling ? 1u : 0u),
                    static_cast<u32>(type.enableChunkLOD ? 1u : 0u),
                    type.cellRandomOffsetStrength,
                    type.cellRotationRangeDegrees,
                    static_cast<u32>(type.randomYaw ? 1u : 0u),
                    type.densityVariationScale,
                    type.densityVariationStrength,
                    type.proceduralSurfaceOffset,
                    type.proceduralGenerationRadiusExtra,
                    type.proceduralChunkUnloadHysteresis,
                    type.proceduralChunkBoundsPadding,
                    type.proceduralFadeDistance);
                AppendLine(output, line);

                std::snprintf(
                    line,
                    sizeof(line),
                    "TFG %u %u %u",
                    static_cast<unsigned int>(i),
                    foliageTypeIndex,
                    type.maxTotalGpuGrassInstances);
                AppendLine(output, line);

                for (u32 lodIndex = 0u; lodIndex < static_cast<u32>(type.lodLevels.size()); ++lodIndex)
                {
                    const ProceduralGrassLODLevel& lod = type.lodLevels[lodIndex];
                    char lodNameToken[512] = {};
                    EncodeAnimatorStringToken(lod.name, lodNameToken, sizeof(lodNameToken));
                    std::snprintf(
                        line,
                        sizeof(line),
                        "TFO %u %u %u %s %.9g %u %.9g %.9g %u %u %.9g %.9g",
                        static_cast<unsigned int>(i),
                        foliageTypeIndex,
                        lodIndex,
                        lodNameToken,
                        lod.startDistance,
                        lod.candidatesPerAxis,
                        lod.densityMultiplier,
                        lod.jitterMultiplier,
                        lod.maxInstancesPerChunk,
                        static_cast<u32>(lod.enabled ? 1u : 0u),
                        lod.minScale,
                        lod.maxScale);
                    AppendLine(output, line);

                    std::snprintf(
                        line,
                        sizeof(line),
                        "TFR %u %u %u %llu %llu %llu %llu %u",
                        static_cast<unsigned int>(i),
                        foliageTypeIndex,
                        lodIndex,
                        static_cast<unsigned long long>(lod.mesh.high),
                        static_cast<unsigned long long>(lod.mesh.low),
                        static_cast<unsigned long long>(lod.material.high),
                        static_cast<unsigned long long>(lod.material.low),
                        static_cast<u32>(lod.materialSlots.size()));
                    for (const AssetHandle materialSlot : lod.materialSlots)
                    {
                        const usize lineLength = std::strlen(line);
                        std::snprintf(
                            line + lineLength,
                            sizeof(line) - lineLength,
                            " %llu %llu",
                            static_cast<unsigned long long>(materialSlot.high),
                            static_cast<unsigned long long>(materialSlot.low));
                    }
                    AppendLine(output, line);
                }

                for (u32 layerMaskIndex = 0u;
                     layerMaskIndex < static_cast<u32>(type.proceduralAllowedTerrainLayers.size());
                     ++layerMaskIndex)
                {
                    const GrassLayerMask& layerMask = type.proceduralAllowedTerrainLayers[layerMaskIndex];
                    std::snprintf(
                        line,
                        sizeof(line),
                        "TFL %u %u %u %d %.9g %.9g %u",
                        static_cast<unsigned int>(i),
                        foliageTypeIndex,
                        layerMaskIndex,
                        layerMask.layerIndex,
                        layerMask.minWeight,
                        layerMask.influence,
                        static_cast<u32>(layerMask.mode));
                    AppendLine(output, line);
                }

                const auto densityMapIt = foliage.proceduralDensityMaps.find(foliageTypeIndex);
                if (densityMapIt != foliage.proceduralDensityMaps.end() && !densityMapIt->second.empty())
                {
                    constexpr u32 kDensityChunkSize = 64u;
                    const std::vector<float>& densityMap = densityMapIt->second;
                    const u32 densityTexelCount = static_cast<u32>(densityMap.size());
                    for (u32 texelStart = 0u; texelStart < densityTexelCount; texelStart += kDensityChunkSize)
                    {
                        const u32 chunkCount = std::min(kDensityChunkSize, densityTexelCount - texelStart);
                        std::snprintf(
                            line,
                            sizeof(line),
                            "TFD %u %u %u %u",
                            static_cast<unsigned int>(i),
                            foliageTypeIndex,
                            texelStart,
                            chunkCount);
                        for (u32 chunkOffset = 0u; chunkOffset < chunkCount; ++chunkOffset)
                        {
                            const f32 densityValue = std::clamp(
                                densityMap[static_cast<usize>(texelStart + chunkOffset)],
                                0.0f,
                                1.0f);
                            const u32 quantizedValue = static_cast<u32>(std::lround(densityValue * 255.0f));
                            const usize lineLength = std::strlen(line);
                            std::snprintf(
                                line + lineLength,
                                sizeof(line) - lineLength,
                                " %u",
                                quantizedValue);
                        }
                        AppendLine(output, line);
                    }
                }
            }
        }

        for (u32 instanceIndex = 0u;
             instanceIndex < static_cast<u32>(foliage.instances.size());
             ++instanceIndex)
        {
            const FoliageInstance& instance = foliage.instances[instanceIndex];
            i32 sourceSurfaceSerializedIndex = -1;
            if (instance.sourceSurface.IsValid())
            {
                if (const u32* sourceIndex = entityToRecord.Find(instance.sourceSurface))
                {
                    sourceSurfaceSerializedIndex = static_cast<i32>(*sourceIndex);
                }
            }

            std::snprintf(
                line,
                sizeof(line),
                "TFI %u %u %llu %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %u %u %d",
                static_cast<unsigned int>(i),
                instanceIndex,
                static_cast<unsigned long long>(instance.id),
                instance.position.x,
                instance.position.y,
                instance.position.z,
                instance.rotation.x,
                instance.rotation.y,
                instance.rotation.z,
                instance.rotation.w,
                instance.scale.x,
                instance.scale.y,
                instance.scale.z,
                instance.normal.x,
                instance.normal.y,
                instance.normal.z,
                instance.foliageTypeIndex,
                static_cast<u32>(instance.sourceSurfaceType),
                sourceSurfaceSerializedIndex);
            AppendLine(output, line);
        }
    }

    String pathString(m_allocator, path);

    std::FILE* file = nullptr;
    fopen_s(&file, pathString.CStr(), "wb");
    if (file == nullptr)
    {
        return Result<void, SceneSerializerError>::Err(SceneSerializerError::IoWriteFailed);
    }

    const usize writeCount = std::fwrite(output.CStr(), 1, output.Length(), file);
    std::fclose(file);

    if (writeCount != output.Length())
    {
        return Result<void, SceneSerializerError>::Err(SceneSerializerError::IoWriteFailed);
    }

    return Result<void, SceneSerializerError>::Ok();
}

Result<void, SceneSerializerError> SceneSerializer::LoadWorld(World& world, StringView path) const
{
    if (path.IsEmpty())
    {
        return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidPath);
    }

    String pathString(m_allocator, path);

    std::FILE* file = nullptr;
    fopen_s(&file, pathString.CStr(), "rb");
    if (file == nullptr)
    {
        return Result<void, SceneSerializerError>::Err(SceneSerializerError::IoReadFailed);
    }

    if (std::fseek(file, 0, SEEK_END) != 0)
    {
        std::fclose(file);
        return Result<void, SceneSerializerError>::Err(SceneSerializerError::IoReadFailed);
    }

    const long fileSize = std::ftell(file);
    if (fileSize < 0)
    {
        std::fclose(file);
        return Result<void, SceneSerializerError>::Err(SceneSerializerError::IoReadFailed);
    }

    if (std::fseek(file, 0, SEEK_SET) != 0)
    {
        std::fclose(file);
        return Result<void, SceneSerializerError>::Err(SceneSerializerError::IoReadFailed);
    }

    Array<char> text(world.GetAllocator());
    text.Resize(static_cast<usize>(fileSize) + 1);

    const usize readCount = std::fread(text.Data(), 1, static_cast<usize>(fileSize), file);
    std::fclose(file);

    if (readCount != static_cast<usize>(fileSize))
    {
        return Result<void, SceneSerializerError>::Err(SceneSerializerError::IoReadFailed);
    }

    text[readCount] = '\0';

    if (text.IsEmpty())
    {
        return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
    }

    world.Reset();

    char* context = nullptr;
    char* line = strtok_s(text.Data(), "\r\n", &context);
    if (line == nullptr)
    {
        return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
    }

    unsigned int sceneVersion = 0;
    if (std::sscanf(line, "GENESIS_SCENE %u", &sceneVersion) != 1u)
    {
        return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
    }
    if (sceneVersion < kMinSupportedSceneVersion || sceneVersion > kCurrentSceneVersion)
    {
        return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
    }

    line = strtok_s(nullptr, "\r\n", &context);
    if (line == nullptr)
    {
        return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
    }

    unsigned long long worldHash = 0;
    unsigned int worldActive = 0;
    if (std::sscanf(line, "WORLD %llu %u", &worldHash, &worldActive) != 2)
    {
        return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
    }

    line = strtok_s(nullptr, "\r\n", &context);
    if (line == nullptr)
    {
        return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
    }

    unsigned int count = 0;
    if (std::sscanf(line, "COUNT %u", &count) != 1)
    {
        return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
    }

    Array<SerializedEntity> records(world.GetAllocator());
    records.Reserve(count);

    for (u32 i = 0; i < count; ++i)
    {
        line = strtok_s(nullptr, "\r\n", &context);
        if (line == nullptr)
        {
            return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
        }

        SerializedEntity rec{};

        unsigned int hasTransform = 0;
        unsigned int hasActiveComponent = 0;
        unsigned int activeComponentEnabled = 1;
        unsigned int hasCamera = 0;
        unsigned int hasPrimitive = 0;
        unsigned int hasMesh = 0;
        unsigned int hasDirectionalLight = 0;
        unsigned int hasMaterial = 0;
        unsigned int hasRenderSettings = 0;
        unsigned int hasPostProcessSettings = 0;
        int parentSerializedIndex = -1;

        unsigned int camActive = 0;
        unsigned int projectionMode = 0;
        unsigned int primitiveType = 0;
        unsigned int primitiveHasAssetId = 0;
        unsigned long long primitiveAssetHigh = 0;
        unsigned long long primitiveAssetLow = 0;
        unsigned int primitiveVisible = 1;
        unsigned int meshHasMaterialAssetId = 0;
        unsigned long long meshMaterialAssetHigh = 0;
        unsigned long long meshMaterialAssetLow = 0;
        unsigned int castShadows = 0;
        unsigned int materialType = 0;
        unsigned int alphaType = 0;
        unsigned int textureIndex = 0;
        unsigned int enableFrustumCulling = 1;
        unsigned int enableOcclusionCulling = 0;
        unsigned int enableSSAO = 0;
        unsigned int enableFog = 0;
        unsigned int enableExposure = 0;
        unsigned int autoExposure = 0;
        unsigned int enableToneMapping = 0;
        unsigned int enableBloom = 0;
        unsigned int enableGammaCorrection = 0;
        unsigned int enableColorGrading = 0;
        unsigned int enableFXAA = 0;
        unsigned int antiAliasingMode = 0;
        unsigned int hasName = 0;
        unsigned int nameLength = 0;
        unsigned int hasPointLight = 0;
        unsigned int pointCastShadows = 0;
        unsigned int hasSkylight = 0;
        unsigned int hasSkybox = 0;
        unsigned int skyboxMode = 0;
        unsigned int hasSpotLight = 0;
        unsigned int spotCastShadows = 0;
        unsigned int hasSkeletalMesh = 0;
        unsigned int hasSkeletalPose = 0;
        unsigned int hasAnimator = 0;
        unsigned int hasAnimationPlayer = 0;
        unsigned int hasPhysicsBody = 0;
        unsigned int physicsBodyType = static_cast<unsigned int>(Physics::BodyType::Dynamic);
        unsigned int physicsBodyUseGravity = 1;
        unsigned int physicsBodyInterpolation = static_cast<unsigned int>(Physics::BodyInterpolation::None);
        unsigned int animationPlaying = 1;
        f32 animationSpeed = 1.0f;
        int animationClipIndex = 0;
        f32 animationCurrentTime = 0.0f;
        unsigned long long animationAssetIdHigh = 0ull;
        unsigned long long animationAssetIdLow = 0ull;
        int charsRead = 0;

        int parsed = 0;
        if (sceneVersion >= 7u)
        {
            if (sceneVersion >= 13u)
            {
                parsed = std::sscanf(
                    line,
                    "E %u %u %u %u %u %u %d "
                    "%f %f %f %f %f %f %f %f %f %f "
                    "%u %f %f %f %f %f %f %f %u %f %f %f %f %f "
                    "%u %u %llu %llu %u "
                    "%u %llu %llu "
                    "%f %f %f %f %f %f %f %u "
                    "%u %u %f %f %f %f %f %f %f %f %u "
                    "%u %u %u "
                    "%u %u %f %f %f %u %f %f %f %f%n",
                    &hasTransform,
                    &hasCamera,
                    &hasPrimitive,
                    &hasMesh,
                    &hasDirectionalLight,
                    &hasMaterial,
                    &parentSerializedIndex,
                    &rec.transform.localPosition.x,
                    &rec.transform.localPosition.y,
                    &rec.transform.localPosition.z,
                    &rec.transform.localRotation.x,
                    &rec.transform.localRotation.y,
                    &rec.transform.localRotation.z,
                    &rec.transform.localRotation.w,
                    &rec.transform.localScale.x,
                    &rec.transform.localScale.y,
                    &rec.transform.localScale.z,
                    &camActive,
                    &rec.camera.camera.position.x,
                    &rec.camera.camera.position.y,
                    &rec.camera.camera.position.z,
                    &rec.camera.camera.orientation.x,
                    &rec.camera.camera.orientation.y,
                    &rec.camera.camera.orientation.z,
                    &rec.camera.camera.orientation.w,
                    &projectionMode,
                    &rec.camera.camera.fovY,
                    &rec.camera.camera.orthoSize,
                    &rec.camera.camera.nearPlane,
                    &rec.camera.camera.farPlane,
                    &rec.camera.camera.aspectRatio,
                    &primitiveType,
                    &primitiveHasAssetId,
                    &primitiveAssetHigh,
                    &primitiveAssetLow,
                    &primitiveVisible,
                    &meshHasMaterialAssetId,
                    &meshMaterialAssetHigh,
                    &meshMaterialAssetLow,
                    &rec.directionalLight.direction.x,
                    &rec.directionalLight.direction.y,
                    &rec.directionalLight.direction.z,
                    &rec.directionalLight.color.x,
                    &rec.directionalLight.color.y,
                    &rec.directionalLight.color.z,
                    &rec.directionalLight.intensity,
                    &castShadows,
                    &materialType,
                    &alphaType,
                    &rec.material.roughness,
                    &rec.material.specular,
                    &rec.material.metallic,
                    &rec.material.alphaCutoff,
                    &rec.material.baseColor.x,
                    &rec.material.baseColor.y,
                    &rec.material.baseColor.z,
                    &rec.material.baseColor.w,
                    &textureIndex,
                    &hasRenderSettings,
                    &enableFrustumCulling,
                    &enableOcclusionCulling,
                    &hasPostProcessSettings,
                    &enableSSAO,
                    &rec.postProcessSettings.ssaoRadius,
                    &rec.postProcessSettings.ssaoBias,
                    &rec.postProcessSettings.ssaoIntensity,
                    &enableFog,
                    &rec.postProcessSettings.fogColor.x,
                    &rec.postProcessSettings.fogColor.y,
                    &rec.postProcessSettings.fogColor.z,
                    &rec.postProcessSettings.fogDensity,
                    &charsRead);

                if (parsed != 71)
                {
                    // Fallback: parse numeric prefix without %n.
                    parsed = std::sscanf(
                        line,
                        "E %u %u %u %u %u %u %d "
                        "%f %f %f %f %f %f %f %f %f %f "
                        "%u %f %f %f %f %f %f %f %u %f %f %f %f %f "
                        "%u %u %llu %llu %u "
                        "%u %llu %llu "
                        "%f %f %f %f %f %f %f %u "
                        "%u %u %f %f %f %f %f %f %f %f %u "
                        "%u %u %u "
                        "%u %u %f %f %f %u %f %f %f %f",
                        &hasTransform,
                        &hasCamera,
                        &hasPrimitive,
                        &hasMesh,
                        &hasDirectionalLight,
                        &hasMaterial,
                        &parentSerializedIndex,
                        &rec.transform.localPosition.x,
                        &rec.transform.localPosition.y,
                        &rec.transform.localPosition.z,
                        &rec.transform.localRotation.x,
                        &rec.transform.localRotation.y,
                        &rec.transform.localRotation.z,
                        &rec.transform.localRotation.w,
                        &rec.transform.localScale.x,
                        &rec.transform.localScale.y,
                        &rec.transform.localScale.z,
                        &camActive,
                        &rec.camera.camera.position.x,
                        &rec.camera.camera.position.y,
                        &rec.camera.camera.position.z,
                        &rec.camera.camera.orientation.x,
                        &rec.camera.camera.orientation.y,
                        &rec.camera.camera.orientation.z,
                        &rec.camera.camera.orientation.w,
                        &projectionMode,
                        &rec.camera.camera.fovY,
                        &rec.camera.camera.orthoSize,
                        &rec.camera.camera.nearPlane,
                        &rec.camera.camera.farPlane,
                        &rec.camera.camera.aspectRatio,
                        &primitiveType,
                        &primitiveHasAssetId,
                        &primitiveAssetHigh,
                        &primitiveAssetLow,
                        &primitiveVisible,
                        &meshHasMaterialAssetId,
                        &meshMaterialAssetHigh,
                        &meshMaterialAssetLow,
                        &rec.directionalLight.direction.x,
                        &rec.directionalLight.direction.y,
                        &rec.directionalLight.direction.z,
                        &rec.directionalLight.color.x,
                        &rec.directionalLight.color.y,
                        &rec.directionalLight.color.z,
                        &rec.directionalLight.intensity,
                        &castShadows,
                        &materialType,
                        &alphaType,
                        &rec.material.roughness,
                        &rec.material.specular,
                        &rec.material.metallic,
                        &rec.material.alphaCutoff,
                        &rec.material.baseColor.x,
                        &rec.material.baseColor.y,
                        &rec.material.baseColor.z,
                        &rec.material.baseColor.w,
                        &textureIndex,
                        &hasRenderSettings,
                        &enableFrustumCulling,
                        &enableOcclusionCulling,
                        &hasPostProcessSettings,
                        &enableSSAO,
                        &rec.postProcessSettings.ssaoRadius,
                        &rec.postProcessSettings.ssaoBias,
                        &rec.postProcessSettings.ssaoIntensity,
                        &enableFog,
                        &rec.postProcessSettings.fogColor.x,
                        &rec.postProcessSettings.fogColor.y,
                        &rec.postProcessSettings.fogColor.z,
                        &rec.postProcessSettings.fogDensity);

                    if (parsed != 71)
                    {
                        return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
                    }

                    hasName = 0;
                    nameLength = 0;
                    hasPointLight = 0;
                    hasSpotLight = 0;
                    pointCastShadows = 0;
                    spotCastShadows = 0;
                }
            }
            else
            {
                parsed = std::sscanf(
                    line,
                    "E %u %u %u %u %u %u %d "
                    "%f %f %f %f %f %f %f %f %f %f "
                    "%u %f %f %f %f %f %f %f %u %f %f %f %f %f "
                    "%u %u %llu %llu %u "
                    "%u %llu %llu "
                    "%f %f %f %f %f %f %f %u "
                    "%u %u %f %f %f %f %f %f %f %f %u "
                    "%u %u %u "
                    "%u %u %f %f %u %f %f %f %f%n",
                    &hasTransform,
                    &hasCamera,
                    &hasPrimitive,
                    &hasMesh,
                    &hasDirectionalLight,
                    &hasMaterial,
                    &parentSerializedIndex,
                    &rec.transform.localPosition.x,
                    &rec.transform.localPosition.y,
                    &rec.transform.localPosition.z,
                    &rec.transform.localRotation.x,
                    &rec.transform.localRotation.y,
                    &rec.transform.localRotation.z,
                    &rec.transform.localRotation.w,
                    &rec.transform.localScale.x,
                    &rec.transform.localScale.y,
                    &rec.transform.localScale.z,
                    &camActive,
                    &rec.camera.camera.position.x,
                    &rec.camera.camera.position.y,
                    &rec.camera.camera.position.z,
                    &rec.camera.camera.orientation.x,
                    &rec.camera.camera.orientation.y,
                    &rec.camera.camera.orientation.z,
                    &rec.camera.camera.orientation.w,
                    &projectionMode,
                    &rec.camera.camera.fovY,
                    &rec.camera.camera.orthoSize,
                    &rec.camera.camera.nearPlane,
                    &rec.camera.camera.farPlane,
                    &rec.camera.camera.aspectRatio,
                    &primitiveType,
                    &primitiveHasAssetId,
                    &primitiveAssetHigh,
                    &primitiveAssetLow,
                    &primitiveVisible,
                    &meshHasMaterialAssetId,
                    &meshMaterialAssetHigh,
                    &meshMaterialAssetLow,
                    &rec.directionalLight.direction.x,
                    &rec.directionalLight.direction.y,
                    &rec.directionalLight.direction.z,
                    &rec.directionalLight.color.x,
                    &rec.directionalLight.color.y,
                    &rec.directionalLight.color.z,
                    &rec.directionalLight.intensity,
                    &castShadows,
                    &materialType,
                    &alphaType,
                    &rec.material.roughness,
                    &rec.material.specular,
                    &rec.material.metallic,
                    &rec.material.alphaCutoff,
                    &rec.material.baseColor.x,
                    &rec.material.baseColor.y,
                    &rec.material.baseColor.z,
                    &rec.material.baseColor.w,
                    &textureIndex,
                    &hasRenderSettings,
                    &enableFrustumCulling,
                    &enableOcclusionCulling,
                    &hasPostProcessSettings,
                    &enableSSAO,
                    &rec.postProcessSettings.ssaoRadius,
                    &rec.postProcessSettings.ssaoBias,
                    &enableFog,
                    &rec.postProcessSettings.fogColor.x,
                    &rec.postProcessSettings.fogColor.y,
                    &rec.postProcessSettings.fogColor.z,
                    &rec.postProcessSettings.fogDensity,
                    &charsRead);
                if (parsed != 70)
                {
                    // Fallback: parse core v6-compatible numeric prefix without %n.
                    parsed = std::sscanf(
                        line,
                        "E %u %u %u %u %u %u %d "
                        "%f %f %f %f %f %f %f %f %f %f "
                        "%u %f %f %f %f %f %f %f %u %f %f %f %f %f "
                        "%u %u %llu %llu %u "
                        "%u %llu %llu "
                        "%f %f %f %f %f %f %f %u "
                        "%u %u %f %f %f %f %f %f %f %f %u "
                        "%u %u %u "
                        "%u %u %f %f %u %f %f %f %f",
                        &hasTransform,
                        &hasCamera,
                        &hasPrimitive,
                        &hasMesh,
                        &hasDirectionalLight,
                        &hasMaterial,
                        &parentSerializedIndex,
                        &rec.transform.localPosition.x,
                        &rec.transform.localPosition.y,
                        &rec.transform.localPosition.z,
                        &rec.transform.localRotation.x,
                        &rec.transform.localRotation.y,
                        &rec.transform.localRotation.z,
                        &rec.transform.localRotation.w,
                        &rec.transform.localScale.x,
                        &rec.transform.localScale.y,
                        &rec.transform.localScale.z,
                        &camActive,
                        &rec.camera.camera.position.x,
                        &rec.camera.camera.position.y,
                        &rec.camera.camera.position.z,
                        &rec.camera.camera.orientation.x,
                        &rec.camera.camera.orientation.y,
                        &rec.camera.camera.orientation.z,
                        &rec.camera.camera.orientation.w,
                        &projectionMode,
                        &rec.camera.camera.fovY,
                        &rec.camera.camera.orthoSize,
                        &rec.camera.camera.nearPlane,
                        &rec.camera.camera.farPlane,
                        &rec.camera.camera.aspectRatio,
                        &primitiveType,
                        &primitiveHasAssetId,
                        &primitiveAssetHigh,
                        &primitiveAssetLow,
                        &primitiveVisible,
                        &meshHasMaterialAssetId,
                        &meshMaterialAssetHigh,
                        &meshMaterialAssetLow,
                        &rec.directionalLight.direction.x,
                        &rec.directionalLight.direction.y,
                        &rec.directionalLight.direction.z,
                        &rec.directionalLight.color.x,
                        &rec.directionalLight.color.y,
                        &rec.directionalLight.color.z,
                        &rec.directionalLight.intensity,
                        &castShadows,
                        &materialType,
                        &alphaType,
                        &rec.material.roughness,
                        &rec.material.specular,
                        &rec.material.metallic,
                        &rec.material.alphaCutoff,
                        &rec.material.baseColor.x,
                        &rec.material.baseColor.y,
                        &rec.material.baseColor.z,
                        &rec.material.baseColor.w,
                        &textureIndex,
                        &hasRenderSettings,
                        &enableFrustumCulling,
                        &enableOcclusionCulling,
                        &hasPostProcessSettings,
                        &enableSSAO,
                        &rec.postProcessSettings.ssaoRadius,
                        &rec.postProcessSettings.ssaoBias,
                        &enableFog,
                        &rec.postProcessSettings.fogColor.x,
                        &rec.postProcessSettings.fogColor.y,
                        &rec.postProcessSettings.fogColor.z,
                        &rec.postProcessSettings.fogDensity);

                    if (parsed != 70)
                    {
                        return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
                    }

                    hasName = 0;
                    nameLength = 0;
                    hasPointLight = 0;
                    hasSpotLight = 0;
                    pointCastShadows = 0;
                    spotCastShadows = 0;
                }
            }

            const char* suffix = line + charsRead;
            while (*suffix == ' ' || *suffix == '\t')
            {
                ++suffix;
            }

            if (sceneVersion >= 23u)
            {
                int postRead = 0;
                if (std::sscanf(
                        suffix,
                        "%u %u %f %u %u %f %u %f %u %f %f %f %f %f %f %f %f %f%n",
                        &enableExposure,
                        &autoExposure,
                        &rec.postProcessSettings.exposure,
                        &enableToneMapping,
                        &enableGammaCorrection,
                        &rec.postProcessSettings.gamma,
                        &enableColorGrading,
                        &rec.postProcessSettings.saturation,
                        &antiAliasingMode,
                        &rec.postProcessSettings.fxaaEdgeThreshold,
                        &rec.postProcessSettings.fxaaSubpixelBlend,
                        &rec.postProcessSettings.smaaEdgeThreshold,
                        &rec.postProcessSettings.smaaMaxSearchSteps,
                        &rec.postProcessSettings.smaaCornerRounding,
                        &rec.postProcessSettings.taaBaseBlend,
                        &rec.postProcessSettings.taaMotionBlend,
                        &rec.postProcessSettings.taaDepthRejection,
                        &rec.postProcessSettings.taaSharpness,
                        &postRead) != 18)
                {
                    return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
                }

                suffix += postRead;
                while (*suffix == ' ' || *suffix == '\t')
                {
                    ++suffix;
                }

                int bloomRead = 0;
                if (std::sscanf(
                        suffix,
                        "%u %f %f%n",
                        &enableBloom,
                        &rec.postProcessSettings.bloomThreshold,
                        &rec.postProcessSettings.bloomIntensity,
                        &bloomRead) != 3)
                {
                    return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
                }

                suffix += bloomRead;
                while (*suffix == ' ' || *suffix == '\t')
                {
                    ++suffix;
                }
            }
            else if (sceneVersion >= 18u)
            {
                int postRead = 0;
                if (std::sscanf(
                        suffix,
                        "%u %u %f %u %u %f %u %f %u %f %f %f %f %f %f %f %f %f%n",
                        &enableExposure,
                        &autoExposure,
                        &rec.postProcessSettings.exposure,
                        &enableToneMapping,
                        &enableGammaCorrection,
                        &rec.postProcessSettings.gamma,
                        &enableColorGrading,
                        &rec.postProcessSettings.saturation,
                        &antiAliasingMode,
                        &rec.postProcessSettings.fxaaEdgeThreshold,
                        &rec.postProcessSettings.fxaaSubpixelBlend,
                        &rec.postProcessSettings.smaaEdgeThreshold,
                        &rec.postProcessSettings.smaaMaxSearchSteps,
                        &rec.postProcessSettings.smaaCornerRounding,
                        &rec.postProcessSettings.taaBaseBlend,
                        &rec.postProcessSettings.taaMotionBlend,
                        &rec.postProcessSettings.taaDepthRejection,
                        &rec.postProcessSettings.taaSharpness,
                        &postRead) != 18)
                {
                    return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
                }

                suffix += postRead;
                while (*suffix == ' ' || *suffix == '\t')
                {
                    ++suffix;
                }
            }
            else if (sceneVersion >= 17u)
            {
                int postRead = 0;
                if (std::sscanf(
                        suffix,
                        "%u %u %f %u %u %f %u %f %u %f %f %f %f %f%n",
                        &enableExposure,
                        &autoExposure,
                        &rec.postProcessSettings.exposure,
                        &enableToneMapping,
                        &enableGammaCorrection,
                        &rec.postProcessSettings.gamma,
                        &enableColorGrading,
                        &rec.postProcessSettings.saturation,
                        &antiAliasingMode,
                        &rec.postProcessSettings.fxaaEdgeThreshold,
                        &rec.postProcessSettings.fxaaSubpixelBlend,
                        &rec.postProcessSettings.smaaEdgeThreshold,
                        &rec.postProcessSettings.smaaMaxSearchSteps,
                        &rec.postProcessSettings.smaaCornerRounding,
                        &postRead) != 14)
                {
                    return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
                }

                suffix += postRead;
                while (*suffix == ' ' || *suffix == '\t')
                {
                    ++suffix;
                }
            }
            else if (sceneVersion >= 16u)
            {
                int postRead = 0;
                if (std::sscanf(
                        suffix,
                        "%u %u %f %u %u %f %u %f %u%n",
                        &enableExposure,
                        &autoExposure,
                        &rec.postProcessSettings.exposure,
                        &enableToneMapping,
                        &enableGammaCorrection,
                        &rec.postProcessSettings.gamma,
                        &enableColorGrading,
                        &rec.postProcessSettings.saturation,
                        &antiAliasingMode,
                        &postRead) != 9)
                {
                    return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
                }

                suffix += postRead;
                while (*suffix == ' ' || *suffix == '\t')
                {
                    ++suffix;
                }
            }
            else if (sceneVersion >= 15u)
            {
                int postRead = 0;
                if (std::sscanf(
                        suffix,
                        "%u %u %f %u %u %f %u %f %u%n",
                        &enableExposure,
                        &autoExposure,
                        &rec.postProcessSettings.exposure,
                        &enableToneMapping,
                        &enableGammaCorrection,
                        &rec.postProcessSettings.gamma,
                        &enableColorGrading,
                        &rec.postProcessSettings.saturation,
                        &enableFXAA,
                        &postRead) != 9)
                {
                    return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
                }

                suffix += postRead;
                while (*suffix == ' ' || *suffix == '\t')
                {
                    ++suffix;
                }
            }
            else if (sceneVersion >= 14u)
            {
                int postRead = 0;
                if (std::sscanf(
                        suffix,
                        "%u %u %f %u %u %f %u %f%n",
                        &enableExposure,
                        &autoExposure,
                        &rec.postProcessSettings.exposure,
                        &enableToneMapping,
                        &enableGammaCorrection,
                        &rec.postProcessSettings.gamma,
                        &enableColorGrading,
                        &rec.postProcessSettings.saturation,
                        &postRead) != 8)
                {
                    return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
                }

                suffix += postRead;
                while (*suffix == ' ' || *suffix == '\t')
                {
                    ++suffix;
                }
            }

            int suffixRead = 0;
            if (std::sscanf(suffix, "%u %u%n", &hasName, &nameLength, &suffixRead) != 2)
            {
                hasName = 0;
                nameLength = 0;
                suffixRead = 0;
            }

            suffix += suffixRead;
            while (*suffix == ' ' || *suffix == '\t')
            {
                ++suffix;
            }

            if (hasName != 0)
            {
                const usize availableLen = std::strlen(suffix);
                if (nameLength == 0 ||
                    nameLength > NameComponent::kMaxNameLength ||
                    availableLen < static_cast<usize>(nameLength))
                {
                    hasName = 0;
                    nameLength = 0;
                }
                else
                {
                    std::memcpy(rec.name.name, suffix, nameLength);
                    rec.name.name[nameLength] = '\0';
                }
            }

            suffix += static_cast<usize>(nameLength);
            while (*suffix == ' ' || *suffix == '\t')
            {
                ++suffix;
            }

            if (sceneVersion >= 19u)
            {
                unsigned int dynamicDistanceScaling = 0;
                int directionalRead = 0;
                const int directionalParsed = std::sscanf(
                    suffix,
                    "%f %f %f %f %u %f%n",
                    &rec.directionalLight.shadowBias,
                    &rec.directionalLight.shadowNormalBias,
                    &rec.directionalLight.cascadeSplitLambda,
                    &rec.directionalLight.shadowDistance,
                    &dynamicDistanceScaling,
                    &rec.directionalLight.rtShadowMaxDistanceOverride,
                    &directionalRead);
                if (directionalParsed != 6)
                {
                    return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
                }
                rec.directionalLight.dynamicShadowDistanceScaling = (dynamicDistanceScaling != 0u);
                suffix += static_cast<usize>(directionalRead);
                while (*suffix == ' ' || *suffix == '\t')
                {
                    ++suffix;
                }
            }

            if (sceneVersion >= 8u)
            {
                int lightCharsRead = 0;
                const int lightParsed = std::sscanf(
                    suffix,
                    "%u %f %f %f %f %f %u %f "
                    "%u %f %f %f %f %f %f %f %f %f %f %u %f%n",
                    &hasPointLight,
                    &rec.pointLight.color.x,
                    &rec.pointLight.color.y,
                    &rec.pointLight.color.z,
                    &rec.pointLight.intensity,
                    &rec.pointLight.radius,
                    &pointCastShadows,
                    &rec.pointLight.shadowBias,
                    &hasSpotLight,
                    &rec.spotLight.direction.x,
                    &rec.spotLight.direction.y,
                    &rec.spotLight.direction.z,
                    &rec.spotLight.color.x,
                    &rec.spotLight.color.y,
                    &rec.spotLight.color.z,
                    &rec.spotLight.intensity,
                    &rec.spotLight.range,
                    &rec.spotLight.innerAngle,
                    &rec.spotLight.outerAngle,
                    &spotCastShadows,
                    &rec.spotLight.shadowBias,
                    &lightCharsRead);

                if (lightParsed != 21)
                {
                    // Backward compatibility for malformed early v8 files:
                    // spotlight suffix was written with one missing float placeholder,
                    // so outerAngle was consumed as an integer and shadowBias dropped.
                    f32 legacySpotCastShadowAsFloat = 0.0f;
                    unsigned int legacyOuterAsUint = 0;
                    lightCharsRead = 0;
                    const int legacyParsed = std::sscanf(
                        suffix,
                        "%u %f %f %f %f %f %u %f "
                        "%u %f %f %f %f %f %f %f %f %f %u %f%n",
                        &hasPointLight,
                        &rec.pointLight.color.x,
                        &rec.pointLight.color.y,
                        &rec.pointLight.color.z,
                        &rec.pointLight.intensity,
                        &rec.pointLight.radius,
                        &pointCastShadows,
                        &rec.pointLight.shadowBias,
                        &hasSpotLight,
                        &rec.spotLight.direction.x,
                        &rec.spotLight.direction.y,
                        &rec.spotLight.direction.z,
                        &rec.spotLight.color.x,
                        &rec.spotLight.color.y,
                        &rec.spotLight.color.z,
                        &rec.spotLight.intensity,
                        &rec.spotLight.range,
                        &rec.spotLight.innerAngle,
                        &legacyOuterAsUint,
                        &legacySpotCastShadowAsFloat,
                        &lightCharsRead);

                    if (legacyParsed != 20)
                    {
                        hasPointLight = 0;
                        hasSpotLight = 0;
                        pointCastShadows = 0;
                        spotCastShadows = 0;
                    }
                    else
                    {
                        (void)legacyOuterAsUint;
                        rec.spotLight.outerAngle = 0.5236f;
                        spotCastShadows = (legacySpotCastShadowAsFloat != 0.0f) ? 1u : 0u;
                        rec.spotLight.shadowBias = 0.003f;
                    }
                }

                rec.hasPointLight = (hasPointLight != 0);
                rec.hasSpotLight = (hasSpotLight != 0);
                rec.pointLight.castShadows = (pointCastShadows != 0);
                rec.spotLight.castShadows = (spotCastShadows != 0);

                const char* trailingSuffix = suffix + static_cast<usize>(lightCharsRead);
                if (sceneVersion >= 12u)
                {
                    int skyCharsRead = 0;
                    unsigned int skylightSourceType = 0;
                    unsigned int skylightRealtime = 1;
                    const int skyParsed = std::sscanf(
                        trailingSuffix,
                        "%u %f %f %f %f %u %u %u %u %u %u %u %u %u%n",
                        &hasSkylight,
                        &rec.skylight.color.x,
                        &rec.skylight.color.y,
                        &rec.skylight.color.z,
                        &rec.skylight.intensity,
                        &skylightSourceType,
                        &skylightRealtime,
                        &rec.skylight.captureRevision,
                        &rec.skylight.specifiedCubemapTextureIndices[0],
                        &rec.skylight.specifiedCubemapTextureIndices[1],
                        &rec.skylight.specifiedCubemapTextureIndices[2],
                        &rec.skylight.specifiedCubemapTextureIndices[3],
                        &rec.skylight.specifiedCubemapTextureIndices[4],
                        &rec.skylight.specifiedCubemapTextureIndices[5],
                        &skyCharsRead);
                    if (skyParsed == 14)
                    {
                        rec.hasSkylight = (hasSkylight != 0);
                        rec.skylight.sourceType = static_cast<SkylightComponent::SourceType>(skylightSourceType);
                        rec.skylight.realTimeRecapture = (skylightRealtime != 0u);
                        trailingSuffix += static_cast<usize>(skyCharsRead);
                    }
                }
                else if (sceneVersion >= 10u)
                {
                    int skyCharsRead = 0;
                    const int skyParsed = std::sscanf(
                        trailingSuffix,
                        "%u %f %f %f %f%n",
                        &hasSkylight,
                        &rec.skylight.color.x,
                        &rec.skylight.color.y,
                        &rec.skylight.color.z,
                        &rec.skylight.intensity,
                        &skyCharsRead);
                    if (skyParsed == 5)
                    {
                        rec.hasSkylight = (hasSkylight != 0);
                        trailingSuffix += static_cast<usize>(skyCharsRead);
                    }
                }

                if (sceneVersion >= 11u)
                {
                    int skyboxCharsRead = 0;
                    const int skyboxParsed = std::sscanf(
                        trailingSuffix,
                        "%u %u %f %f %f %f %f %f %f %f %f %f "
                        "%u %u %u %u %u %u "
                        "%f %f %f %f %f %f %f %f%n",
                        &hasSkybox,
                        &skyboxMode,
                        &rec.skybox.gradientTopColor.x,
                        &rec.skybox.gradientTopColor.y,
                        &rec.skybox.gradientTopColor.z,
                        &rec.skybox.gradientHorizonColor.x,
                        &rec.skybox.gradientHorizonColor.y,
                        &rec.skybox.gradientHorizonColor.z,
                        &rec.skybox.gradientBottomColor.x,
                        &rec.skybox.gradientBottomColor.y,
                        &rec.skybox.gradientBottomColor.z,
                        &rec.skybox.gradientExponent,
                        &rec.skybox.cubemapTextureIndices[0],
                        &rec.skybox.cubemapTextureIndices[1],
                        &rec.skybox.cubemapTextureIndices[2],
                        &rec.skybox.cubemapTextureIndices[3],
                        &rec.skybox.cubemapTextureIndices[4],
                        &rec.skybox.cubemapTextureIndices[5],
                        &rec.skybox.cubemapTint.x,
                        &rec.skybox.cubemapTint.y,
                        &rec.skybox.cubemapTint.z,
                        &rec.skybox.cubemapExposure,
                        &rec.skybox.ambientColor.x,
                        &rec.skybox.ambientColor.y,
                        &rec.skybox.ambientColor.z,
                        &rec.skybox.ambientIntensity,
                        &skyboxCharsRead);

                    if (skyboxParsed == 26)
                    {
                        rec.hasSkybox = (hasSkybox != 0u);
                        rec.skybox.mode = static_cast<SkyboxMode>(skyboxMode);
                        trailingSuffix += static_cast<usize>(skyboxCharsRead);
                    }
                }

                if (sceneVersion >= 9u)
                {
                    const char* slotsSuffix = trailingSuffix;
                    while (*slotsSuffix == ' ' || *slotsSuffix == '\t')
                    {
                        ++slotsSuffix;
                    }

                    unsigned int slotCount = 0;
                    int slotsPrefixChars = 0;
                    if (std::sscanf(slotsSuffix, "MS %u%n", &slotCount, &slotsPrefixChars) == 1)
                    {
                        rec.mesh.materialSlots.clear();
                        rec.mesh.materialSlots.reserve(static_cast<usize>(slotCount));

                        const char* slotValues = slotsSuffix + static_cast<usize>(slotsPrefixChars);
                        for (u32 slotIndex = 0; slotIndex < slotCount; ++slotIndex)
                        {
                            unsigned long long slotHigh = 0;
                            unsigned long long slotLow = 0;
                            int slotChars = 0;
                            const int slotParsed = std::sscanf(
                                slotValues,
                                " %llu %llu%n",
                                &slotHigh,
                                &slotLow,
                                &slotChars);
                            if (slotParsed != 2)
                            {
                                break;
                            }

                            rec.mesh.materialSlots.push_back(Asset::AssetID{
                                static_cast<u64>(slotHigh),
                                static_cast<u64>(slotLow)});
                            slotValues += static_cast<usize>(slotChars);
                        }

                        rec.mesh.castShadows = true;
                        {
                            unsigned int meshCastShadows = 1u;
                            int shadowChars = 0;
                            if (std::sscanf(slotValues, " SH %u%n", &meshCastShadows, &shadowChars) == 1)
                            {
                                rec.mesh.castShadows = (meshCastShadows != 0u);
                                slotValues += static_cast<usize>(shadowChars);
                            }
                        }

                        rec.mesh.subMeshCastShadows.clear();
                        {
                            unsigned int subMeshShadowCount = 0u;
                            int smsChars = 0;
                            if (std::sscanf(slotValues, " SMS %u%n", &subMeshShadowCount, &smsChars) == 1)
                            {
                                slotValues += static_cast<usize>(smsChars);
                                rec.mesh.subMeshCastShadows.reserve(static_cast<usize>(subMeshShadowCount));
                                for (u32 subMeshShadowIndex = 0; subMeshShadowIndex < subMeshShadowCount; ++subMeshShadowIndex)
                                {
                                    unsigned int subMeshCasts = 1u;
                                    int subMeshChars = 0;
                                    if (std::sscanf(slotValues, " %u%n", &subMeshCasts, &subMeshChars) != 1)
                                    {
                                        break;
                                    }

                                    rec.mesh.subMeshCastShadows.push_back(subMeshCasts != 0u ? 1u : 0u);
                                    slotValues += static_cast<usize>(subMeshChars);
                                }
                            }
                        }

                        rec.mesh.subMeshEnableCollisions.clear();
                        {
                            unsigned int subMeshCollisionCount = 0u;
                            int smcChars = 0;
                            if (sceneVersion >= 37u
                                && std::sscanf(slotValues, " SMC %u%n", &subMeshCollisionCount, &smcChars) == 1)
                            {
                                slotValues += static_cast<usize>(smcChars);
                                rec.mesh.subMeshEnableCollisions.reserve(static_cast<usize>(subMeshCollisionCount));
                                for (u32 subMeshCollisionIndex = 0; subMeshCollisionIndex < subMeshCollisionCount; ++subMeshCollisionIndex)
                                {
                                    unsigned int subMeshCollisionEnabled = 1u;
                                    int subMeshChars = 0;
                                    if (std::sscanf(slotValues, " %u%n", &subMeshCollisionEnabled, &subMeshChars) != 1)
                                    {
                                        break;
                                    }

                                    rec.mesh.subMeshEnableCollisions.push_back(subMeshCollisionEnabled != 0u ? 1u : 0u);
                                    slotValues += static_cast<usize>(subMeshChars);
                                }
                            }
                        }

                        if (sceneVersion >= 20u)
                        {
                            unsigned int hasCharacterController = 0;
                            unsigned int grounded = 0;
                            int ccChars = 0;

                            int ccParsed = 0;
                            if (sceneVersion >= 38u)
                            {
                                ccParsed = std::sscanf(
                                    slotValues,
                                    " CC %u %f %f %f %f %f %f %u %f %f%n",
                                    &hasCharacterController,
                                    &rec.characterController.moveSpeed,
                                    &rec.characterController.jumpVelocity,
                                    &rec.characterController.gravity,
                                    &rec.characterController.velocity.x,
                                    &rec.characterController.velocity.y,
                                    &rec.characterController.velocity.z,
                                    &grounded,
                                    &rec.characterController.lookSensitivity,
                                    &rec.characterController.lookPitchLimitDegrees,
                                    &ccChars);
                            }
                            else if (sceneVersion >= 22u)
                            {
                                ccParsed = std::sscanf(
                                    slotValues,
                                    " CC %u %f %f %f %f %f %f %u%n",
                                    &hasCharacterController,
                                    &rec.characterController.moveSpeed,
                                    &rec.characterController.jumpVelocity,
                                    &rec.characterController.gravity,
                                    &rec.characterController.velocity.x,
                                    &rec.characterController.velocity.y,
                                    &rec.characterController.velocity.z,
                                    &grounded,
                                    &ccChars);
                            }
                            else
                            {
                                f32 legacyRadius = 0.0f;
                                f32 legacyHeight = 0.0f;
                                ccParsed = std::sscanf(
                                    slotValues,
                                    " CC %u %f %f %f %f %f %f %f %f %u%n",
                                    &hasCharacterController,
                                    &legacyRadius,
                                    &legacyHeight,
                                    &rec.characterController.moveSpeed,
                                    &rec.characterController.jumpVelocity,
                                    &rec.characterController.gravity,
                                    &rec.characterController.velocity.x,
                                    &rec.characterController.velocity.y,
                                    &rec.characterController.velocity.z,
                                    &grounded,
                                    &ccChars);
                                (void)legacyRadius;
                                (void)legacyHeight;
                            }

                            if ((sceneVersion >= 38u && ccParsed == 10)
                                || (sceneVersion >= 22u && sceneVersion < 38u && ccParsed == 8)
                                || (sceneVersion < 22u && ccParsed == 10))
                            {
                                rec.hasCharacterController = (hasCharacterController != 0u);
                                rec.characterController.grounded = (grounded != 0u);
                            }

                            if (sceneVersion >= 21u)
                            {
                                unsigned int hasCollider = 0;
                                unsigned int colliderType = 0;
                                unsigned int isTrigger = 0;
                                unsigned int layer = Physics::Layer_Default;
                                unsigned int mask = 0xFFFFFFFFu;
                                unsigned int useMeshBounds = 0;
                                unsigned int hasMeshRuntimePath = 0;
                                char meshRuntimePath[512] = {};
                                int colChars = 0;
                                int colParsed = 0;
                                const char* colliderSuffix = std::strstr(slotValues, " COL ");
                                if (colliderSuffix != nullptr && sceneVersion >= 44u)
                                {
                                    colParsed = std::sscanf(
                                        colliderSuffix,
                                        " COL %u %u %u %u %u %u %f %f %f %f %f %f %f %f %f %f %f %f %f %f %u %511s%n",
                                        &hasCollider,
                                        &colliderType,
                                        &isTrigger,
                                        &layer,
                                        &mask,
                                        &useMeshBounds,
                                        &rec.collider.halfExtents.x,
                                        &rec.collider.halfExtents.y,
                                        &rec.collider.halfExtents.z,
                                        &rec.collider.radius,
                                        &rec.collider.height,
                                        &rec.collider.centerOffset.x,
                                        &rec.collider.centerOffset.y,
                                        &rec.collider.centerOffset.z,
                                        &rec.collider.planeExtents.x,
                                        &rec.collider.planeExtents.y,
                                        &rec.collider.planeExtents.z,
                                        &rec.collider.meshBoundsHalfExtents.x,
                                        &rec.collider.meshBoundsHalfExtents.y,
                                        &rec.collider.meshBoundsHalfExtents.z,
                                        &hasMeshRuntimePath,
                                        meshRuntimePath,
                                        &colChars);
                                }
                                else if (colliderSuffix != nullptr && sceneVersion >= 26u)
                                {
                                    colParsed = std::sscanf(
                                        colliderSuffix,
                                        " COL %u %u %u %u %u %f %f %f %f %f %f %f %f %f %f %f %f %f %f %u %511s%n",
                                        &hasCollider,
                                        &colliderType,
                                        &isTrigger,
                                        &mask,
                                        &useMeshBounds,
                                        &rec.collider.halfExtents.x,
                                        &rec.collider.halfExtents.y,
                                        &rec.collider.halfExtents.z,
                                        &rec.collider.radius,
                                        &rec.collider.height,
                                        &rec.collider.centerOffset.x,
                                        &rec.collider.centerOffset.y,
                                        &rec.collider.centerOffset.z,
                                        &rec.collider.planeExtents.x,
                                        &rec.collider.planeExtents.y,
                                        &rec.collider.planeExtents.z,
                                        &rec.collider.meshBoundsHalfExtents.x,
                                        &rec.collider.meshBoundsHalfExtents.y,
                                        &rec.collider.meshBoundsHalfExtents.z,
                                        &hasMeshRuntimePath,
                                        meshRuntimePath,
                                        &colChars);
                                }
                                else if (colliderSuffix != nullptr)
                                {
                                    colParsed = std::sscanf(
                                        colliderSuffix,
                                        " COL %u %u %u %u %u %f %f %f %f %f %f %f %f %f %f %f %f %f %f%n",
                                        &hasCollider,
                                        &colliderType,
                                        &isTrigger,
                                        &mask,
                                        &useMeshBounds,
                                        &rec.collider.halfExtents.x,
                                        &rec.collider.halfExtents.y,
                                        &rec.collider.halfExtents.z,
                                        &rec.collider.radius,
                                        &rec.collider.height,
                                        &rec.collider.centerOffset.x,
                                        &rec.collider.centerOffset.y,
                                        &rec.collider.centerOffset.z,
                                        &rec.collider.planeExtents.x,
                                        &rec.collider.planeExtents.y,
                                        &rec.collider.planeExtents.z,
                                        &rec.collider.meshBoundsHalfExtents.x,
                                        &rec.collider.meshBoundsHalfExtents.y,
                                        &rec.collider.meshBoundsHalfExtents.z,
                                        &colChars);
                                }

                                const bool colParsedOk = (sceneVersion >= 44u)
                                    ? (colParsed == 22)
                                    : ((sceneVersion >= 26u)
                                        ? (colParsed == 21)
                                        : (colParsed == 19));
                                if (colParsedOk)
                                {
                                    rec.hasCollider = (hasCollider != 0u);
                                    const u32 typeValue = std::min(colliderType, 4u);
                                    rec.collider.type = static_cast<Physics::ColliderType>(typeValue);
                                    rec.collider.isTrigger = (isTrigger != 0u);
                                    if (sceneVersion >= 44u)
                                    {
                                        rec.collider.layers.layer = Physics::NormalizeLayerBit(static_cast<u32>(layer));
                                        rec.collider.layers.mask = static_cast<u32>(mask);
                                    }
                                    else
                                    {
                                        const u32 legacyMask = static_cast<u32>(mask);
                                        const u32 legacyLayer = Physics::FirstLayerBitFromMask(legacyMask);
                                        rec.collider.layers.layer = (legacyLayer != 0u)
                                            ? legacyLayer
                                            : static_cast<u32>(Physics::Layer_Default);
                                        rec.collider.layers.mask = legacyMask;
                                    }
                                    rec.collider.useMeshBounds = (useMeshBounds != 0u);
                                    rec.collider.meshRuntimePath[0] = '\0';
                                    if (sceneVersion >= 26u && hasMeshRuntimePath != 0u
                                        && meshRuntimePath[0] != '\0' && std::strcmp(meshRuntimePath, "-") != 0)
                                    {
                                        std::snprintf(rec.collider.meshRuntimePath,
                                                      sizeof(rec.collider.meshRuntimePath),
                                                      "%s",
                                                      meshRuntimePath);
                                    }
                                }

                                if (sceneVersion >= 24u)
                                {
                                    const char* animSuffix = std::strstr(slotValues, " AN ");
                                    if (animSuffix != nullptr)
                                    {
                                        while (*animSuffix == ' ' || *animSuffix == '\t')
                                        {
                                            ++animSuffix;
                                        }

                                        int animChars = 0;
                                        const int animParsed = (sceneVersion >= 49u)
                                            ? std::sscanf(
                                                animSuffix,
                                                "AN %u %u %u %u %u %f %d %f %llu %llu%n",
                                                &hasSkeletalMesh,
                                                &hasSkeletalPose,
                                                &hasAnimator,
                                                &hasAnimationPlayer,
                                                &animationPlaying,
                                                &animationSpeed,
                                                &animationClipIndex,
                                                &animationCurrentTime,
                                                &animationAssetIdHigh,
                                                &animationAssetIdLow,
                                                &animChars)
                                            : ((sceneVersion >= 46u)
                                            ? std::sscanf(
                                                animSuffix,
                                                "AN %u %u %u %u %u %f %d %f%n",
                                                &hasSkeletalMesh,
                                                &hasSkeletalPose,
                                                &hasAnimator,
                                                &hasAnimationPlayer,
                                                &animationPlaying,
                                                &animationSpeed,
                                                &animationClipIndex,
                                                &animationCurrentTime,
                                                &animChars)
                                            : ((sceneVersion >= 25u)
                                            ? std::sscanf(
                                                animSuffix,
                                                "AN %u %u %u %u %f %d %f%n",
                                                &hasSkeletalMesh,
                                                &hasSkeletalPose,
                                                &hasAnimationPlayer,
                                                &animationPlaying,
                                                &animationSpeed,
                                                &animationClipIndex,
                                                &animationCurrentTime,
                                                &animChars)
                                            : std::sscanf(
                                                animSuffix,
                                                "AN %u %u %u %u %f %d %f",
                                                &hasSkeletalMesh,
                                                &hasSkeletalPose,
                                                &hasAnimationPlayer,
                                                &animationPlaying,
                                                &animationSpeed,
                                                &animationClipIndex,
                                                &animationCurrentTime)));
                                        const bool animParsedOk = (sceneVersion >= 49u)
                                            ? (animParsed == 10)
                                            : ((sceneVersion >= 46u)
                                            ? (animParsed == 8)
                                            : (animParsed == 7));
                                        if (animParsedOk)
                                        {
                                            rec.hasSkeletalMesh = (hasSkeletalMesh != 0u);
                                            rec.hasSkeletalPose = (hasSkeletalPose != 0u);
                                            rec.hasAnimator = (sceneVersion >= 46u) && (hasAnimator != 0u);
                                            rec.hasAnimationPlayer = (hasAnimationPlayer != 0u);
                                            rec.animationPlayer.playing = (animationPlaying != 0u);
                                            rec.animationPlayer.speed = animationSpeed;
                                            rec.animationPlayer.selectedClipIndex = std::max(animationClipIndex, 0);
                                            rec.animationPlayer.currentTime = std::max(animationCurrentTime, 0.0f);
                                            rec.animationPlayer.animationAssetId =
                                                (sceneVersion >= 49u)
                                                ? Asset::AssetID{
                                                    static_cast<u64>(animationAssetIdHigh),
                                                    static_cast<u64>(animationAssetIdLow)}
                                                : Asset::AssetID::Invalid();
                                            rec.animationPlayer.currentClip = nullptr;
                                            rec.animationPlayer.nextClip = nullptr;
                                            rec.animationPlayer.blendDuration = 0.0f;
                                            rec.animationPlayer.blendTime = 0.0f;
                                            rec.animationPlayer.layerSamples.clear();

                                            if (sceneVersion >= 25u)
                                            {
                                                const char* extraSuffix = animSuffix + static_cast<usize>(animChars);

                                                while (*extraSuffix == ' ' || *extraSuffix == '\t')
                                                {
                                                    ++extraSuffix;
                                                }

                                                if (sceneVersion >= 47u)
                                                {
                                                    AnimatorComponent parsedAnimator{};
                                                    int agChars = 0;
                                                    if (ParseAnimatorGraphToken(extraSuffix, sceneVersion, parsedAnimator, agChars))
                                                    {
                                                        rec.hasAnimator = true;
                                                        rec.animator = static_cast<AnimatorComponent&&>(parsedAnimator);
                                                        extraSuffix += static_cast<usize>(agChars);
                                                        while (*extraSuffix == ' ' || *extraSuffix == '\t')
                                                        {
                                                            ++extraSuffix;
                                                        }
                                                    }
                                                }

                                                if (sceneVersion >= 48u && rec.hasAnimator)
                                                {
                                                    Asset::AssetID controllerAssetId = Asset::AssetID::Invalid();
                                                    int arChars = 0;
                                                    if (ParseAnimatorControllerToken(extraSuffix, controllerAssetId, arChars))
                                                    {
                                                        rec.animator.controllerAssetId = controllerAssetId;
                                                        extraSuffix += static_cast<usize>(arChars);
                                                        while (*extraSuffix == ' ' || *extraSuffix == '\t')
                                                        {
                                                            ++extraSuffix;
                                                        }
                                                    }
                                                }

                                                unsigned int hasGameplayTagSet = 0;
                                                unsigned int gameplayTagCount = 0;
                                                int gtChars = 0;
                                                const int gtParsed = std::sscanf(
                                                    extraSuffix,
                                                    "GT %u %u%n",
                                                    &hasGameplayTagSet,
                                                    &gameplayTagCount,
                                                    &gtChars);
                                                if (gtParsed == 2)
                                                {
                                                    rec.hasGameplayTagSet = (hasGameplayTagSet != 0u);
                                                    rec.gameplayTagSet = Gameplay::GameplayTagSetComponent{};

                                                    const u32 maxTagCount = std::min(
                                                        static_cast<u32>(gameplayTagCount),
                                                        Gameplay::GameplayTagSetComponent::kMaxTags);
                                                    Gameplay::GameplayTagRegistry& tagRegistry = Gameplay::GameplayTagRegistry::Get();
                                                    const char* tagValues = extraSuffix + static_cast<usize>(gtChars);
                                                    for (u32 tagIndex = 0; tagIndex < maxTagCount; ++tagIndex)
                                                    {
                                                        int tagValueChars = 0;
                                                        if (sceneVersion >= 43u)
                                                        {
                                                            char tagName[256] = {};
                                                            if (std::sscanf(tagValues, " %255s%n", tagName, &tagValueChars) != 1)
                                                            {
                                                                break;
                                                            }

                                                            const Gameplay::GameplayTag parsedTag = ParseGameplayTagToken(
                                                                tagName,
                                                                tagRegistry);
                                                            if (parsedTag.IsValid())
                                                            {
                                                                rec.gameplayTagSet.tags[rec.gameplayTagSet.tagCount++] = parsedTag;
                                                            }
                                                        }
                                                        else if (sceneVersion >= 42u)
                                                        {
                                                            unsigned int tagId = 0;
                                                            if (std::sscanf(tagValues, " %u%n", &tagId, &tagValueChars) != 1)
                                                            {
                                                                break;
                                                            }

                                                            rec.gameplayTagSet.tags[rec.gameplayTagSet.tagCount++] =
                                                                Gameplay::GameplayTag{static_cast<u32>(tagId)};
                                                        }
                                                        else
                                                        {
                                                            unsigned long long tagHash = 0;
                                                            if (std::sscanf(tagValues, " %llu%n", &tagHash, &tagValueChars) != 1)
                                                            {
                                                                break;
                                                            }

                                                            rec.gameplayTagSet.tags[rec.gameplayTagSet.tagCount++] =
                                                                Gameplay::GameplayTagRegistry::Get().RegisterLegacyHash(
                                                                    static_cast<u64>(tagHash));
                                                        }
                                                        tagValues += static_cast<usize>(tagValueChars);
                                                    }

                                                    unsigned int hasAbility = 0;
                                                    unsigned int abilityEnabled = 1;
                                                    unsigned int abilitySlotCount = 0;
                                                    int abChars = 0;
                                                    const int abParsed = std::sscanf(
                                                        tagValues,
                                                        " AB %u %u %u%n",
                                                        &hasAbility,
                                                        &abilityEnabled,
                                                        &abilitySlotCount,
                                                        &abChars);
                                                    if (abParsed == 3)
                                                    {
                                                        rec.hasAbility = (hasAbility != 0u);
                                                        rec.ability = Gameplay::AbilityComponent{};
                                                        rec.ability.enabled = (abilityEnabled != 0u);

                                                        const u32 maxAbilityCount = std::min(
                                                            static_cast<u32>(abilitySlotCount),
                                                            Gameplay::AbilityComponent::kMaxAbilities);
                                                        const char* abilityValues = tagValues + static_cast<usize>(abChars);
                                                        for (u32 slotIndex = 0; slotIndex < maxAbilityCount; ++slotIndex)
                                                        {
                                                            unsigned long long abilityTagHash = 0;
                                                            unsigned long long inputActionHash = 0;
                                                            unsigned int activateOnPressed = 0;
                                                            unsigned int activateOnHeld = 0;
                                                            unsigned int endOnRelease = 0;
                                                            unsigned int autoActivate = 0;
                                                            int slotChars = 0;

                                                            u32 requiredTagId = 0;
                                                            u32 blockedTagId = 0;
                                                            u32 grantTagId = 0;
                                                            char requiredTagName[256] = {};
                                                            char blockedTagName[256] = {};
                                                            char grantTagName[256] = {};
                                                            unsigned long long requiredTagHash = 0;
                                                            unsigned long long blockedTagHash = 0;
                                                            unsigned long long grantTagHash = 0;

                                                            int slotParsed = 0;
                                                            if (sceneVersion >= 43u)
                                                            {
                                                                slotParsed = std::sscanf(
                                                                    abilityValues,
                                                                    " %llu %llu %f %f %u %u %u %u %255s %255s %255s%n",
                                                                    &abilityTagHash,
                                                                    &inputActionHash,
                                                                    &rec.ability.slots[slotIndex].cooldownSeconds,
                                                                    &rec.ability.slots[slotIndex].durationSeconds,
                                                                    &activateOnPressed,
                                                                    &activateOnHeld,
                                                                    &endOnRelease,
                                                                    &autoActivate,
                                                                    requiredTagName,
                                                                    blockedTagName,
                                                                    grantTagName,
                                                                    &slotChars);
                                                            }
                                                            else if (sceneVersion >= 42u)
                                                            {
                                                                slotParsed = std::sscanf(
                                                                    abilityValues,
                                                                    " %llu %llu %f %f %u %u %u %u %u %u %u%n",
                                                                    &abilityTagHash,
                                                                    &inputActionHash,
                                                                    &rec.ability.slots[slotIndex].cooldownSeconds,
                                                                    &rec.ability.slots[slotIndex].durationSeconds,
                                                                    &activateOnPressed,
                                                                    &activateOnHeld,
                                                                    &endOnRelease,
                                                                    &autoActivate,
                                                                    &requiredTagId,
                                                                    &blockedTagId,
                                                                    &grantTagId,
                                                                    &slotChars);
                                                            }
                                                            else
                                                            {
                                                                slotParsed = std::sscanf(
                                                                    abilityValues,
                                                                    " %llu %llu %f %f %u %u %u %u %llu %llu %llu%n",
                                                                    &abilityTagHash,
                                                                    &inputActionHash,
                                                                    &rec.ability.slots[slotIndex].cooldownSeconds,
                                                                    &rec.ability.slots[slotIndex].durationSeconds,
                                                                    &activateOnPressed,
                                                                    &activateOnHeld,
                                                                    &endOnRelease,
                                                                    &autoActivate,
                                                                    &requiredTagHash,
                                                                    &blockedTagHash,
                                                                    &grantTagHash,
                                                                    &slotChars);
                                                            }

                                                            if (slotParsed != 11)
                                                            {
                                                                break;
                                                            }

                                                            Gameplay::AbilitySlot& slot = rec.ability.slots[slotIndex];
                                                            slot.abilityTag = StringId::FromHash(static_cast<u64>(abilityTagHash));
                                                            slot.inputAction = StringId::FromHash(static_cast<u64>(inputActionHash));
                                                            slot.activateOnPressed = (activateOnPressed != 0u);
                                                            slot.activateOnHeld = (activateOnHeld != 0u);
                                                            slot.endOnRelease = (endOnRelease != 0u);
                                                            slot.autoActivateOnBeginPlay = (autoActivate != 0u);
                                                            if (sceneVersion >= 43u)
                                                            {
                                                                slot.requiredTag = ParseGameplayTagToken(requiredTagName, tagRegistry);
                                                                slot.blockedTag = ParseGameplayTagToken(blockedTagName, tagRegistry);
                                                                slot.grantTagWhileActive = ParseGameplayTagToken(grantTagName, tagRegistry);
                                                            }
                                                            else if (sceneVersion >= 42u)
                                                            {
                                                                slot.requiredTag.id = requiredTagId;
                                                                slot.blockedTag.id = blockedTagId;
                                                                slot.grantTagWhileActive.id = grantTagId;
                                                            }
                                                            else
                                                            {
                                                                slot.requiredTag = Gameplay::GameplayTagRegistry::Get().RegisterLegacyHash(
                                                                    static_cast<u64>(requiredTagHash));
                                                                slot.blockedTag = Gameplay::GameplayTagRegistry::Get().RegisterLegacyHash(
                                                                    static_cast<u64>(blockedTagHash));
                                                                slot.grantTagWhileActive = Gameplay::GameplayTagRegistry::Get().RegisterLegacyHash(
                                                                    static_cast<u64>(grantTagHash));
                                                            }

                                                            ++rec.ability.slotCount;
                                                            abilityValues += static_cast<usize>(slotChars);
                                                        }
                                                    }
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
        else if (sceneVersion >= 6u)
        {
            parsed = std::sscanf(
                line,
                "E %u %u %u %u %u %u %d "
                "%f %f %f %f %f %f %f %f %f %f "
                "%u %f %f %f %f %f %f %f %u %f %f %f %f %f "
                "%u %u %llu %llu %u "
                "%u %llu %llu "
                "%f %f %f %f %f %f %f %u "
                "%u %u %f %f %f %f %f %f %f %f %u "
                "%u %u %u "
                "%u %u %f %f %u %f %f %f %f",
                &hasTransform,
                &hasCamera,
                &hasPrimitive,
                &hasMesh,
                &hasDirectionalLight,
                &hasMaterial,
                &parentSerializedIndex,
                &rec.transform.localPosition.x,
                &rec.transform.localPosition.y,
                &rec.transform.localPosition.z,
                &rec.transform.localRotation.x,
                &rec.transform.localRotation.y,
                &rec.transform.localRotation.z,
                &rec.transform.localRotation.w,
                &rec.transform.localScale.x,
                &rec.transform.localScale.y,
                &rec.transform.localScale.z,
                &camActive,
                &rec.camera.camera.position.x,
                &rec.camera.camera.position.y,
                &rec.camera.camera.position.z,
                &rec.camera.camera.orientation.x,
                &rec.camera.camera.orientation.y,
                &rec.camera.camera.orientation.z,
                &rec.camera.camera.orientation.w,
                &projectionMode,
                &rec.camera.camera.fovY,
                &rec.camera.camera.orthoSize,
                &rec.camera.camera.nearPlane,
                &rec.camera.camera.farPlane,
                &rec.camera.camera.aspectRatio,
                &primitiveType,
                &primitiveHasAssetId,
                &primitiveAssetHigh,
                &primitiveAssetLow,
                &primitiveVisible,
                &meshHasMaterialAssetId,
                &meshMaterialAssetHigh,
                &meshMaterialAssetLow,
                &rec.directionalLight.direction.x,
                &rec.directionalLight.direction.y,
                &rec.directionalLight.direction.z,
                &rec.directionalLight.color.x,
                &rec.directionalLight.color.y,
                &rec.directionalLight.color.z,
                &rec.directionalLight.intensity,
                &castShadows,
                &materialType,
                &alphaType,
                &rec.material.roughness,
                &rec.material.specular,
                &rec.material.metallic,
                &rec.material.alphaCutoff,
                &rec.material.baseColor.x,
                &rec.material.baseColor.y,
                &rec.material.baseColor.z,
                &rec.material.baseColor.w,
                &textureIndex,
                &hasRenderSettings,
                &enableFrustumCulling,
                &enableOcclusionCulling,
                &hasPostProcessSettings,
                &enableSSAO,
                &rec.postProcessSettings.ssaoRadius,
                &rec.postProcessSettings.ssaoBias,
                &enableFog,
                &rec.postProcessSettings.fogColor.x,
                &rec.postProcessSettings.fogColor.y,
                &rec.postProcessSettings.fogColor.z,
                &rec.postProcessSettings.fogDensity);
            if (parsed != 69)
            {
                return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
            }
        }
        else if (sceneVersion >= 5u)
        {
            parsed = std::sscanf(
                line,
                "E %u %u %u %u %u %d "
                "%f %f %f %f %f %f %f %f %f %f "
                "%u %f %f %f %f %f %f %f %u %f %f %f %f %f "
                "%u %u %llu %llu %u "
                "%f %f %f %f %f %f %f %u "
                "%u %u %f %f %f %f %f %f %f %f %u "
                "%u %u %u "
                "%u %u %f %f %u %f %f %f %f",
                &hasTransform,
                &hasCamera,
                &hasPrimitive,
                &hasDirectionalLight,
                &hasMaterial,
                &parentSerializedIndex,
                &rec.transform.localPosition.x,
                &rec.transform.localPosition.y,
                &rec.transform.localPosition.z,
                &rec.transform.localRotation.x,
                &rec.transform.localRotation.y,
                &rec.transform.localRotation.z,
                &rec.transform.localRotation.w,
                &rec.transform.localScale.x,
                &rec.transform.localScale.y,
                &rec.transform.localScale.z,
                &camActive,
                &rec.camera.camera.position.x,
                &rec.camera.camera.position.y,
                &rec.camera.camera.position.z,
                &rec.camera.camera.orientation.x,
                &rec.camera.camera.orientation.y,
                &rec.camera.camera.orientation.z,
                &rec.camera.camera.orientation.w,
                &projectionMode,
                &rec.camera.camera.fovY,
                &rec.camera.camera.orthoSize,
                &rec.camera.camera.nearPlane,
                &rec.camera.camera.farPlane,
                &rec.camera.camera.aspectRatio,
                &primitiveType,
                &primitiveHasAssetId,
                &primitiveAssetHigh,
                &primitiveAssetLow,
                &primitiveVisible,
                &rec.directionalLight.direction.x,
                &rec.directionalLight.direction.y,
                &rec.directionalLight.direction.z,
                &rec.directionalLight.color.x,
                &rec.directionalLight.color.y,
                &rec.directionalLight.color.z,
                &rec.directionalLight.intensity,
                &castShadows,
                &materialType,
                &alphaType,
                &rec.material.roughness,
                &rec.material.specular,
                &rec.material.metallic,
                &rec.material.alphaCutoff,
                &rec.material.baseColor.x,
                &rec.material.baseColor.y,
                &rec.material.baseColor.z,
                &rec.material.baseColor.w,
                &textureIndex,
                &hasRenderSettings,
                &enableFrustumCulling,
                &enableOcclusionCulling,
                &hasPostProcessSettings,
                &enableSSAO,
                &rec.postProcessSettings.ssaoRadius,
                &rec.postProcessSettings.ssaoBias,
                &enableFog,
                &rec.postProcessSettings.fogColor.x,
                &rec.postProcessSettings.fogColor.y,
                &rec.postProcessSettings.fogColor.z,
                &rec.postProcessSettings.fogDensity);
            if (parsed != 65)
            {
                return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
            }
        }
        else if (sceneVersion >= 4u)
        {
            parsed = std::sscanf(
                line,
                "E %u %u %u %u %u %d "
                "%f %f %f %f %f %f %f %f %f %f "
                "%u %f %f %f %f %f %f %f %u %f %f %f %f %f "
                "%u %u %llu %llu %u "
                "%f %f %f %f %f %f %f %u "
                "%u %u %f %f %f %f %f %f %f %f %u "
                "%u %u %u",
                &hasTransform,
                &hasCamera,
                &hasPrimitive,
                &hasDirectionalLight,
                &hasMaterial,
                &parentSerializedIndex,
                &rec.transform.localPosition.x,
                &rec.transform.localPosition.y,
                &rec.transform.localPosition.z,
                &rec.transform.localRotation.x,
                &rec.transform.localRotation.y,
                &rec.transform.localRotation.z,
                &rec.transform.localRotation.w,
                &rec.transform.localScale.x,
                &rec.transform.localScale.y,
                &rec.transform.localScale.z,
                &camActive,
                &rec.camera.camera.position.x,
                &rec.camera.camera.position.y,
                &rec.camera.camera.position.z,
                &rec.camera.camera.orientation.x,
                &rec.camera.camera.orientation.y,
                &rec.camera.camera.orientation.z,
                &rec.camera.camera.orientation.w,
                &projectionMode,
                &rec.camera.camera.fovY,
                &rec.camera.camera.orthoSize,
                &rec.camera.camera.nearPlane,
                &rec.camera.camera.farPlane,
                &rec.camera.camera.aspectRatio,
                &primitiveType,
                &primitiveHasAssetId,
                &primitiveAssetHigh,
                &primitiveAssetLow,
                &primitiveVisible,
                &rec.directionalLight.direction.x,
                &rec.directionalLight.direction.y,
                &rec.directionalLight.direction.z,
                &rec.directionalLight.color.x,
                &rec.directionalLight.color.y,
                &rec.directionalLight.color.z,
                &rec.directionalLight.intensity,
                &castShadows,
                &materialType,
                &alphaType,
                &rec.material.roughness,
                &rec.material.specular,
                &rec.material.metallic,
                &rec.material.alphaCutoff,
                &rec.material.baseColor.x,
                &rec.material.baseColor.y,
                &rec.material.baseColor.z,
                &rec.material.baseColor.w,
                &textureIndex,
                &hasRenderSettings,
                &enableFrustumCulling,
                &enableOcclusionCulling);
            if (parsed != 56)
            {
                return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
            }
        }
        else if (sceneVersion >= 3u)
        {
            parsed = std::sscanf(
                line,
                "E %u %u %u %u %u %d "
                "%f %f %f %f %f %f %f %f %f %f "
                "%u %f %f %f %f %f %f %f %u %f %f %f %f %f "
                "%u %u %llu %llu %u "
                "%f %f %f %f %f %f %f %u "
                "%u %u %f %f %f %f %f %f %f %f %u",
                &hasTransform,
                &hasCamera,
                &hasPrimitive,
                &hasDirectionalLight,
                &hasMaterial,
                &parentSerializedIndex,
                &rec.transform.localPosition.x,
                &rec.transform.localPosition.y,
                &rec.transform.localPosition.z,
                &rec.transform.localRotation.x,
                &rec.transform.localRotation.y,
                &rec.transform.localRotation.z,
                &rec.transform.localRotation.w,
                &rec.transform.localScale.x,
                &rec.transform.localScale.y,
                &rec.transform.localScale.z,
                &camActive,
                &rec.camera.camera.position.x,
                &rec.camera.camera.position.y,
                &rec.camera.camera.position.z,
                &rec.camera.camera.orientation.x,
                &rec.camera.camera.orientation.y,
                &rec.camera.camera.orientation.z,
                &rec.camera.camera.orientation.w,
                &projectionMode,
                &rec.camera.camera.fovY,
                &rec.camera.camera.orthoSize,
                &rec.camera.camera.nearPlane,
                &rec.camera.camera.farPlane,
                &rec.camera.camera.aspectRatio,
                &primitiveType,
                &primitiveHasAssetId,
                &primitiveAssetHigh,
                &primitiveAssetLow,
                &primitiveVisible,
                &rec.directionalLight.direction.x,
                &rec.directionalLight.direction.y,
                &rec.directionalLight.direction.z,
                &rec.directionalLight.color.x,
                &rec.directionalLight.color.y,
                &rec.directionalLight.color.z,
                &rec.directionalLight.intensity,
                &castShadows,
                &materialType,
                &alphaType,
                &rec.material.roughness,
                &rec.material.specular,
                &rec.material.metallic,
                &rec.material.alphaCutoff,
                &rec.material.baseColor.x,
                &rec.material.baseColor.y,
                &rec.material.baseColor.z,
                &rec.material.baseColor.w,
                &textureIndex);
            if (parsed != 53)
            {
                return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
            }
        }
        else if (sceneVersion >= 2u)
        {
            parsed = std::sscanf(
                line,
                "E %u %u %u %u %d "
                "%f %f %f %f %f %f %f %f %f %f "
                "%u %f %f %f %f %f %f %f %u %f %f %f %f %f "
                "%u %u %llu %llu %u "
                "%f %f %f %f %f %f %f %u",
                &hasTransform,
                &hasCamera,
                &hasPrimitive,
                &hasDirectionalLight,
                &parentSerializedIndex,
                &rec.transform.localPosition.x,
                &rec.transform.localPosition.y,
                &rec.transform.localPosition.z,
                &rec.transform.localRotation.x,
                &rec.transform.localRotation.y,
                &rec.transform.localRotation.z,
                &rec.transform.localRotation.w,
                &rec.transform.localScale.x,
                &rec.transform.localScale.y,
                &rec.transform.localScale.z,
                &camActive,
                &rec.camera.camera.position.x,
                &rec.camera.camera.position.y,
                &rec.camera.camera.position.z,
                &rec.camera.camera.orientation.x,
                &rec.camera.camera.orientation.y,
                &rec.camera.camera.orientation.z,
                &rec.camera.camera.orientation.w,
                &projectionMode,
                &rec.camera.camera.fovY,
                &rec.camera.camera.orthoSize,
                &rec.camera.camera.nearPlane,
                &rec.camera.camera.farPlane,
                &rec.camera.camera.aspectRatio,
                &primitiveType,
                &primitiveHasAssetId,
                &primitiveAssetHigh,
                &primitiveAssetLow,
                &primitiveVisible,
                &rec.directionalLight.direction.x,
                &rec.directionalLight.direction.y,
                &rec.directionalLight.direction.z,
                &rec.directionalLight.color.x,
                &rec.directionalLight.color.y,
                &rec.directionalLight.color.z,
                &rec.directionalLight.intensity,
                &castShadows);
            if (parsed != 42)
            {
                return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
            }
        }
        else
        {
            unsigned int primitiveHasPath = 0;
            unsigned long long primitivePathHash = 0;
            parsed = std::sscanf(
                line,
                "E %u %u %u %u %d "
                "%f %f %f %f %f %f %f %f %f %f "
                "%u %f %f %f %f %f %f %f %u %f %f %f %f %f "
                "%u %u %llu %u "
                "%f %f %f %f %f %f %f %u",
                &hasTransform,
                &hasCamera,
                &hasPrimitive,
                &hasDirectionalLight,
                &parentSerializedIndex,
                &rec.transform.localPosition.x,
                &rec.transform.localPosition.y,
                &rec.transform.localPosition.z,
                &rec.transform.localRotation.x,
                &rec.transform.localRotation.y,
                &rec.transform.localRotation.z,
                &rec.transform.localRotation.w,
                &rec.transform.localScale.x,
                &rec.transform.localScale.y,
                &rec.transform.localScale.z,
                &camActive,
                &rec.camera.camera.position.x,
                &rec.camera.camera.position.y,
                &rec.camera.camera.position.z,
                &rec.camera.camera.orientation.x,
                &rec.camera.camera.orientation.y,
                &rec.camera.camera.orientation.z,
                &rec.camera.camera.orientation.w,
                &projectionMode,
                &rec.camera.camera.fovY,
                &rec.camera.camera.orthoSize,
                &rec.camera.camera.nearPlane,
                &rec.camera.camera.farPlane,
                &rec.camera.camera.aspectRatio,
                &primitiveType,
                &primitiveHasPath,
                &primitivePathHash,
                &primitiveVisible,
                &rec.directionalLight.direction.x,
                &rec.directionalLight.direction.y,
                &rec.directionalLight.direction.z,
                &rec.directionalLight.color.x,
                &rec.directionalLight.color.y,
                &rec.directionalLight.color.z,
                &rec.directionalLight.intensity,
                &castShadows);

            if (parsed != 41)
            {
                return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
            }

            primitiveHasAssetId = 0;
            primitiveAssetHigh = 0;
            primitiveAssetLow = 0;
        }

        if (parsed <= 0)
        {
            return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
        }

        const char* activeSuffix = nullptr;
        for (const char* cursor = std::strstr(line, " AC "); cursor != nullptr; cursor = std::strstr(cursor + 1, " AC "))
        {
            activeSuffix = cursor;
        }
        if (activeSuffix != nullptr)
        {
            if (std::sscanf(activeSuffix, " AC %u %u", &hasActiveComponent, &activeComponentEnabled) == 2)
            {
                rec.hasActive = (hasActiveComponent != 0u);
                rec.active.active = (activeComponentEnabled != 0u);
            }
        }

        rec.hasTransform = (hasTransform != 0);
        rec.hasCamera = (hasCamera != 0);
        rec.hasPrimitive = (hasPrimitive != 0);
        rec.hasMesh = (hasMesh != 0);
        rec.hasDirectionalLight = (hasDirectionalLight != 0);
        rec.hasMaterial = (hasMaterial != 0);
        rec.hasName = (hasName != 0);
        rec.hasRenderSettings = (hasRenderSettings != 0);
        rec.hasPostProcessSettings = (hasPostProcessSettings != 0);
        rec.parentSerializedIndex = parentSerializedIndex;
        rec.camera.isActive = (camActive != 0);
        rec.camera.camera.projectionMode = static_cast<ProjectionMode>(projectionMode);
        rec.transform.dirty = true;
        rec.primitive.primitiveType = primitiveType;
        rec.primitive.meshAssetId = primitiveHasAssetId != 0
            ? Asset::AssetID{static_cast<u64>(primitiveAssetHigh), static_cast<u64>(primitiveAssetLow)}
            : Asset::AssetID::Invalid();
        rec.primitive.visible = (primitiveVisible != 0);
        if (rec.hasPrimitive)
        {
            rec.hasMesh = true;
            rec.mesh.geometryType = static_cast<MeshGeometryType>(rec.primitive.primitiveType);
            rec.mesh.meshAssetId = rec.primitive.meshAssetId;
            rec.mesh.visible = rec.primitive.visible;
        }
        rec.mesh.materialAssetId = meshHasMaterialAssetId != 0
            ? Asset::AssetID{static_cast<u64>(meshMaterialAssetHigh), static_cast<u64>(meshMaterialAssetLow)}
            : Asset::AssetID::Invalid();
        if (rec.mesh.materialSlots.empty())
        {
            if (rec.mesh.materialAssetId.IsValid())
            {
                rec.mesh.materialSlots.resize(1);
                rec.mesh.materialSlots[0] = rec.mesh.materialAssetId;
            }
        }
        else
        {
            rec.mesh.materialAssetId = rec.mesh.materialSlots[0];
        }
        rec.directionalLight.castShadows = (castShadows != 0);
        rec.material.materialType = static_cast<MaterialType>(materialType);
        rec.material.alphaType = static_cast<AlphaType>(alphaType);
        rec.material.textureIndex = textureIndex;
        if (sceneVersion >= 27u)
        {
            const char* uvSearchStart = std::strstr(line, " AB ");
            if (uvSearchStart == nullptr)
            {
                uvSearchStart = line;
            }
            const char* uvToken = std::strstr(uvSearchStart, " UV ");
            if (uvToken != nullptr)
            {
                unsigned int uvTypeRaw = static_cast<unsigned int>(UVType::Repeat);
                static_cast<void>(std::sscanf(
                    uvToken,
                    " UV %u %f %f %f %f %f %f %f",
                    &uvTypeRaw,
                    &rec.material.uvTiling.x,
                    &rec.material.uvTiling.y,
                    &rec.material.uvOffset.x,
                    &rec.material.uvOffset.y,
                    &rec.material.uvScrollSpeed.x,
                    &rec.material.uvScrollSpeed.y,
                    &rec.material.uvRotationSpeed));
                rec.material.uvType = static_cast<UVType>(uvTypeRaw);
            }
        }
        if (sceneVersion >= 28u)
        {
            const char* emToken = std::strstr(line, " EM ");
            if (emToken != nullptr)
            {
                unsigned long long emissiveHigh = 0;
                unsigned long long emissiveLow = 0;
                static_cast<void>(std::sscanf(
                    emToken,
                    " EM %f %f %f %f %llu %llu",
                    &rec.material.emissiveColor.x,
                    &rec.material.emissiveColor.y,
                    &rec.material.emissiveColor.z,
                    &rec.material.emissiveIntensity,
                    &emissiveHigh,
                    &emissiveLow));
                rec.material.emissiveTextureAssetId = Asset::AssetID{
                    static_cast<u64>(emissiveHigh),
                    static_cast<u64>(emissiveLow)};
            }
        }
        if (sceneVersion >= 64u)
        {
            const char* fgToken = std::strstr(line, " FG ");
            if (fgToken != nullptr)
            {
                unsigned int foliageGradientEnabled = rec.material.foliageGradientEnabled ? 1u : 0u;
                if (sceneVersion >= 65u)
                {
                    if (std::sscanf(
                            fgToken,
                            " FG %u %f %f %f %f %f %f %f %f",
                            &foliageGradientEnabled,
                            &rec.material.foliageRootColor.x,
                            &rec.material.foliageRootColor.y,
                            &rec.material.foliageRootColor.z,
                            &rec.material.foliageTipColor.x,
                            &rec.material.foliageTipColor.y,
                            &rec.material.foliageTipColor.z,
                            &rec.material.foliageGradientStrength,
                            &rec.material.foliageAlbedoInfluence) == 9)
                    {
                        rec.material.foliageGradientEnabled = (foliageGradientEnabled != 0u);
                        rec.material.foliageGradientStrength = std::clamp(rec.material.foliageGradientStrength, 0.0f, 1.0f);
                        rec.material.foliageAlbedoInfluence = std::clamp(rec.material.foliageAlbedoInfluence, 0.0f, 1.0f);
                    }
                    else if (std::sscanf(
                                 fgToken,
                                 " FG %u %f %f %f %f %f %f %f",
                                 &foliageGradientEnabled,
                                 &rec.material.foliageRootColor.x,
                                 &rec.material.foliageRootColor.y,
                                 &rec.material.foliageRootColor.z,
                                 &rec.material.foliageTipColor.x,
                                 &rec.material.foliageTipColor.y,
                                 &rec.material.foliageTipColor.z,
                                 &rec.material.foliageGradientStrength) == 8)
                    {
                        rec.material.foliageGradientEnabled = (foliageGradientEnabled != 0u);
                        rec.material.foliageGradientStrength = std::clamp(rec.material.foliageGradientStrength, 0.0f, 1.0f);
                    }
                }
                else if (std::sscanf(
                             fgToken,
                             " FG %u %f %f %f %f %f %f %f",
                             &foliageGradientEnabled,
                             &rec.material.foliageRootColor.x,
                             &rec.material.foliageRootColor.y,
                             &rec.material.foliageRootColor.z,
                             &rec.material.foliageTipColor.x,
                             &rec.material.foliageTipColor.y,
                             &rec.material.foliageTipColor.z,
                             &rec.material.foliageGradientStrength) == 8)
                {
                    rec.material.foliageGradientEnabled = (foliageGradientEnabled != 0u);
                    rec.material.foliageGradientStrength = std::clamp(rec.material.foliageGradientStrength, 0.0f, 1.0f);
                }
            }
        }
        rec.renderSettings.enableFrustumCulling = (enableFrustumCulling != 0);
        rec.renderSettings.enableOcclusionCulling = (enableOcclusionCulling != 0);
        if (sceneVersion >= 30u)
        {
            const char* rwToken = std::strstr(line, " RW ");
            if (rwToken != nullptr)
            {
                unsigned int enableWind = rec.renderSettings.enableWind ? 1u : 0u;
                unsigned int freezeWindTime = rec.renderSettings.freezeWindTime ? 1u : 0u;
                static_cast<void>(std::sscanf(
                    rwToken,
                    " RW %u %u %f %f %f %f",
                    &enableWind,
                    &freezeWindTime,
                    &rec.renderSettings.windSpeed,
                    &rec.renderSettings.windStrength,
                    &rec.renderSettings.windDirection.x,
                    &rec.renderSettings.windDirection.y));
                rec.renderSettings.enableWind = (enableWind != 0u);
                rec.renderSettings.freezeWindTime = (freezeWindTime != 0u);
            }
        }
        if (sceneVersion >= 31u)
        {
            const char* pbToken = std::strstr(line, " PB ");
            if (pbToken != nullptr)
            {
                int pbParsed = 0;
                if (sceneVersion >= 53u)
                {
                    pbParsed = std::sscanf(
                        pbToken,
                        " PB %u %f %f %f %f %f %f %f %f %f %f %f %u %u %u",
                        &hasPhysicsBody,
                        &rec.physicsBody.mass,
                        &rec.physicsBody.inverseMass,
                        &rec.physicsBody.friction,
                        &rec.physicsBody.linearDamping,
                        &rec.physicsBody.angularDamping,
                        &rec.physicsBody.velocity.x,
                        &rec.physicsBody.velocity.y,
                        &rec.physicsBody.velocity.z,
                        &rec.physicsBody.angularVelocity.x,
                        &rec.physicsBody.angularVelocity.y,
                        &rec.physicsBody.angularVelocity.z,
                        &physicsBodyType,
                        &physicsBodyUseGravity,
                        &physicsBodyInterpolation);
                }
                else
                {
                    pbParsed = std::sscanf(
                        pbToken,
                        " PB %u %f %f %f %f %f %f %f %f %f %f %f %u %u",
                        &hasPhysicsBody,
                        &rec.physicsBody.mass,
                        &rec.physicsBody.inverseMass,
                        &rec.physicsBody.friction,
                        &rec.physicsBody.linearDamping,
                        &rec.physicsBody.angularDamping,
                        &rec.physicsBody.velocity.x,
                        &rec.physicsBody.velocity.y,
                        &rec.physicsBody.velocity.z,
                        &rec.physicsBody.angularVelocity.x,
                        &rec.physicsBody.angularVelocity.y,
                        &rec.physicsBody.angularVelocity.z,
                        &physicsBodyType,
                        &physicsBodyUseGravity);
                }

                const bool pbParsedOk = (sceneVersion >= 53u)
                    ? (pbParsed == 15)
                    : (pbParsed == 14);
                if (pbParsedOk)
                {
                    rec.hasPhysicsBody = (hasPhysicsBody != 0u);
                    if (sceneVersion >= 32u)
                    {
                        switch (physicsBodyType)
                        {
                            case static_cast<unsigned int>(Physics::BodyType::Static):
                                rec.physicsBody.bodyType = Physics::BodyType::Static;
                                break;
                            case static_cast<unsigned int>(Physics::BodyType::Kinematic):
                                rec.physicsBody.bodyType = Physics::BodyType::Kinematic;
                                break;
                            case static_cast<unsigned int>(Physics::BodyType::Dynamic):
                            default:
                                rec.physicsBody.bodyType = Physics::BodyType::Dynamic;
                                break;
                        }
                    }
                    else
                    {
                        rec.physicsBody.bodyType = (physicsBodyType != 0u)
                            ? Physics::BodyType::Static
                            : Physics::BodyType::Dynamic;
                    }
                    rec.physicsBody.useGravity = (physicsBodyUseGravity != 0u);
                    switch (physicsBodyInterpolation)
                    {
                        case static_cast<unsigned int>(Physics::BodyInterpolation::Interpolate):
                            rec.physicsBody.interpolation = Physics::BodyInterpolation::Interpolate;
                            break;
                        case static_cast<unsigned int>(Physics::BodyInterpolation::Extrapolate):
                            rec.physicsBody.interpolation = Physics::BodyInterpolation::Extrapolate;
                            break;
                        case static_cast<unsigned int>(Physics::BodyInterpolation::None):
                        default:
                            rec.physicsBody.interpolation = Physics::BodyInterpolation::None;
                            break;
                    }
                }
            }
        }
        rec.postProcessSettings.enableSSAO = (enableSSAO != 0);
        rec.postProcessSettings.enableFog = (enableFog != 0);
        rec.postProcessSettings.enableExposure = (enableExposure != 0);
        rec.postProcessSettings.autoExposure = (autoExposure != 0);
        rec.postProcessSettings.enableToneMapping = (enableToneMapping != 0);
        rec.postProcessSettings.enableBloom = (enableBloom != 0);
        rec.postProcessSettings.enableGammaCorrection = (enableGammaCorrection != 0);
        rec.postProcessSettings.enableColorGrading = (enableColorGrading != 0);
        if (sceneVersion >= 16u)
        {
            switch (antiAliasingMode)
            {
                case static_cast<unsigned int>(AntiAliasingMode::FXAA):
                    rec.postProcessSettings.antiAliasingMode = AntiAliasingMode::FXAA;
                    break;
                case static_cast<unsigned int>(AntiAliasingMode::TAA):
                    rec.postProcessSettings.antiAliasingMode = AntiAliasingMode::TAA;
                    break;
                case static_cast<unsigned int>(AntiAliasingMode::SMAA):
                    rec.postProcessSettings.antiAliasingMode = AntiAliasingMode::SMAA;
                    break;
                case 5u: // Legacy SMAA2x
                case 6u: // Legacy SMAA4x
                    rec.postProcessSettings.antiAliasingMode = AntiAliasingMode::SMAA;
                    break;
                case static_cast<unsigned int>(AntiAliasingMode::MSAA):
                    rec.postProcessSettings.antiAliasingMode = AntiAliasingMode::MSAA;
                    break;
                case static_cast<unsigned int>(AntiAliasingMode::MSAA4x):
                    rec.postProcessSettings.antiAliasingMode = AntiAliasingMode::MSAA4x;
                    break;
                case static_cast<unsigned int>(AntiAliasingMode::MSAA8x):
                    rec.postProcessSettings.antiAliasingMode = AntiAliasingMode::MSAA8x;
                    break;
                case static_cast<unsigned int>(AntiAliasingMode::None):
                default:
                    rec.postProcessSettings.antiAliasingMode = AntiAliasingMode::None;
                    break;
            }
        }
        else
        {
            rec.postProcessSettings.antiAliasingMode = (enableFXAA != 0)
                ? AntiAliasingMode::FXAA
                : AntiAliasingMode::None;
        }

        if (sceneVersion < 24u && rec.hasMesh && rec.mesh.meshAssetId.IsValid())
        {
            // Backward compatibility: older scene versions did not serialize
            // skeletal/playback components, so restore the expected defaults.
            rec.hasSkeletalMesh = true;
            rec.hasSkeletalPose = true;
            rec.hasAnimationPlayer = true;
            rec.animationPlayer = AnimationPlayerComponent{};
        }

        if (sceneVersion >= 41u)
        {
            const char* orbitSuffix = std::strstr(line, " OC ");
            if (orbitSuffix != nullptr)
            {
                unsigned int hasOrbitCamera = 0u;
                int targetSerializedIndex = -1;
                unsigned int enableCollision = 1u;
                unsigned int enableLag = 1u;
                const int orbitParsed = std::sscanf(
                    orbitSuffix,
                    " OC %u %d %f %f %f %f %f %u %u %f %f %f %f %f",
                    &hasOrbitCamera,
                    &targetSerializedIndex,
                    &rec.orbitCamera.distance,
                    &rec.orbitCamera.yaw,
                    &rec.orbitCamera.pitch,
                    &rec.orbitCamera.minPitch,
                    &rec.orbitCamera.maxPitch,
                    &enableCollision,
                    &enableLag,
                    &rec.orbitCamera.lagSpeed,
                    &rec.orbitCamera.lookSmoothingSharpness,
                    &rec.orbitCamera.currentPosition.x,
                    &rec.orbitCamera.currentPosition.y,
                    &rec.orbitCamera.currentPosition.z);
                if (orbitParsed == 14)
                {
                    rec.hasOrbitCamera = (hasOrbitCamera != 0u);
                    rec.orbitTargetSerializedIndex = targetSerializedIndex;
                    rec.orbitCamera.target = ECS::Entity::Invalid();
                    rec.orbitCamera.enableCollision = (enableCollision != 0u);
                    rec.orbitCamera.enableLag = (enableLag != 0u);

                    rec.orbitCamera.distance = std::max(rec.orbitCamera.distance, 0.0f);

                    rec.orbitCamera.minPitch = std::clamp(rec.orbitCamera.minPitch, -89.0f, 89.0f);
                    rec.orbitCamera.maxPitch = std::clamp(rec.orbitCamera.maxPitch, rec.orbitCamera.minPitch, 89.0f);
                    rec.orbitCamera.pitch = std::clamp(
                        rec.orbitCamera.pitch,
                        rec.orbitCamera.minPitch,
                        rec.orbitCamera.maxPitch);
                    rec.orbitCamera.lagSpeed = std::max(rec.orbitCamera.lagSpeed, 0.0f);
                    rec.orbitCamera.lookSmoothingSharpness = std::max(rec.orbitCamera.lookSmoothingSharpness, 0.0f);
                }
            }
        }
        else if (sceneVersion >= 40u)
        {
            const char* orbitSuffix = std::strstr(line, " OC ");
            if (orbitSuffix != nullptr)
            {
                unsigned int hasOrbitCamera = 0u;
                int targetSerializedIndex = -1;
                unsigned int enableCollision = 1u;
                unsigned int enableLag = 1u;
                const int orbitParsed = std::sscanf(
                    orbitSuffix,
                    " OC %u %d %f %f %f %f %f %u %u %f %f %f %f",
                    &hasOrbitCamera,
                    &targetSerializedIndex,
                    &rec.orbitCamera.distance,
                    &rec.orbitCamera.yaw,
                    &rec.orbitCamera.pitch,
                    &rec.orbitCamera.minPitch,
                    &rec.orbitCamera.maxPitch,
                    &enableCollision,
                    &enableLag,
                    &rec.orbitCamera.lagSpeed,
                    &rec.orbitCamera.currentPosition.x,
                    &rec.orbitCamera.currentPosition.y,
                    &rec.orbitCamera.currentPosition.z);
                if (orbitParsed == 13)
                {
                    rec.hasOrbitCamera = (hasOrbitCamera != 0u);
                    rec.orbitTargetSerializedIndex = targetSerializedIndex;
                    rec.orbitCamera.target = ECS::Entity::Invalid();
                    rec.orbitCamera.enableCollision = (enableCollision != 0u);
                    rec.orbitCamera.enableLag = (enableLag != 0u);

                    rec.orbitCamera.distance = std::max(rec.orbitCamera.distance, 0.0f);

                    rec.orbitCamera.minPitch = std::clamp(rec.orbitCamera.minPitch, -89.0f, 89.0f);
                    rec.orbitCamera.maxPitch = std::clamp(rec.orbitCamera.maxPitch, rec.orbitCamera.minPitch, 89.0f);
                    rec.orbitCamera.pitch = std::clamp(
                        rec.orbitCamera.pitch,
                        rec.orbitCamera.minPitch,
                        rec.orbitCamera.maxPitch);
                    rec.orbitCamera.lagSpeed = std::max(rec.orbitCamera.lagSpeed, 0.0f);
                    rec.orbitCamera.lookSmoothingSharpness = std::max(rec.orbitCamera.lookSmoothingSharpness, 0.0f);
                }
            }
        }
        else if (sceneVersion >= 39u)
        {
            const char* orbitSuffix = std::strstr(line, " OC ");
            if (orbitSuffix != nullptr)
            {
                unsigned int hasOrbitCamera = 0u;
                int targetSerializedIndex = -1;
                f32 legacyMinDistance = 0.0f;
                f32 legacyMaxDistance = 0.0f;
                unsigned int enableCollision = 1u;
                unsigned int enableLag = 1u;
                const int orbitParsed = std::sscanf(
                    orbitSuffix,
                    " OC %u %d %f %f %f %f %f %f %f %u %u %f %f %f %f",
                    &hasOrbitCamera,
                    &targetSerializedIndex,
                    &rec.orbitCamera.distance,
                    &legacyMinDistance,
                    &legacyMaxDistance,
                    &rec.orbitCamera.yaw,
                    &rec.orbitCamera.pitch,
                    &rec.orbitCamera.minPitch,
                    &rec.orbitCamera.maxPitch,
                    &enableCollision,
                    &enableLag,
                    &rec.orbitCamera.lagSpeed,
                    &rec.orbitCamera.currentPosition.x,
                    &rec.orbitCamera.currentPosition.y,
                    &rec.orbitCamera.currentPosition.z);
                if (orbitParsed == 16)
                {
                    rec.hasOrbitCamera = (hasOrbitCamera != 0u);
                    rec.orbitTargetSerializedIndex = targetSerializedIndex;
                    rec.orbitCamera.target = ECS::Entity::Invalid();
                    rec.orbitCamera.enableCollision = (enableCollision != 0u);
                    rec.orbitCamera.enableLag = (enableLag != 0u);

                    legacyMinDistance = std::max(legacyMinDistance, 0.0f);
                    legacyMaxDistance = std::max(legacyMaxDistance, legacyMinDistance);
                    rec.orbitCamera.distance = std::clamp(rec.orbitCamera.distance, legacyMinDistance, legacyMaxDistance);

                    rec.orbitCamera.minPitch = std::clamp(rec.orbitCamera.minPitch, -89.0f, 89.0f);
                    rec.orbitCamera.maxPitch = std::clamp(rec.orbitCamera.maxPitch, rec.orbitCamera.minPitch, 89.0f);
                    rec.orbitCamera.pitch = std::clamp(
                        rec.orbitCamera.pitch,
                        rec.orbitCamera.minPitch,
                        rec.orbitCamera.maxPitch);
                    rec.orbitCamera.lagSpeed = std::max(rec.orbitCamera.lagSpeed, 0.0f);
                    rec.orbitCamera.lookSmoothingSharpness = std::max(rec.orbitCamera.lookSmoothingSharpness, 0.0f);
                }
            }
        }

        if (sceneVersion >= 33u)
        {
            const char* scriptSuffix = std::strstr(line, " SC ");
            if (scriptSuffix != nullptr)
            {
                unsigned int hasScript = 0u;
                char scriptPath[512] = {};
                if (std::sscanf(scriptSuffix, " SC %u %511s", &hasScript, scriptPath) == 2)
                {
                    rec.hasScript = (hasScript != 0u);
                    rec.script = Gameplay::ScriptComponent{};
                    if (rec.hasScript && scriptPath[0] != '\0' && std::strcmp(scriptPath, "-") != 0)
                    {
                        Gameplay::ScriptComponent::ScriptInstance scriptEntry{};
                        scriptEntry.scriptPath = scriptPath;
                        rec.script.scripts.push_back(std::move(scriptEntry));
                    }
                }
            }
        }

        if (sceneVersion >= 36u)
        {
            const char* scriptListSuffix = std::strstr(line, " SCX ");
            if (scriptListSuffix != nullptr)
            {
                unsigned int scriptCount = 0u;
                int consumed = 0;
                if (std::sscanf(scriptListSuffix, " SCX %u%n", &scriptCount, &consumed) == 1)
                {
                    rec.script = Gameplay::ScriptComponent{};
                    const char* cursor = scriptListSuffix + consumed;
                    for (unsigned int scriptIndex = 0u; scriptIndex < scriptCount; ++scriptIndex)
                    {
                        char scriptPath[512] = {};
                        int tokenConsumed = 0;
                        if (std::sscanf(cursor, " %511s%n", scriptPath, &tokenConsumed) != 1 || tokenConsumed <= 0)
                        {
                            break;
                        }

                        cursor += tokenConsumed;
                        if (scriptPath[0] == '\0' || std::strcmp(scriptPath, "-") == 0)
                        {
                            continue;
                        }

                        Gameplay::ScriptComponent::ScriptInstance scriptEntry{};
                        scriptEntry.scriptPath = scriptPath;
                        rec.script.scripts.push_back(std::move(scriptEntry));
                    }

                    rec.hasScript = (scriptCount > 0u) || rec.hasScript;
                }
            }
        }

        if (sceneVersion >= 51u)
        {
            const char* scriptValuesSuffix = std::strstr(line, " SCV ");
            if (scriptValuesSuffix != nullptr)
            {
                unsigned int scriptCount = 0u;
                int consumed = 0;
                if (std::sscanf(scriptValuesSuffix, " SCV %u%n", &scriptCount, &consumed) == 1)
                {
                    if (rec.script.scripts.size() < static_cast<usize>(scriptCount))
                    {
                        rec.script.scripts.resize(static_cast<usize>(scriptCount));
                    }

                    const char* cursor = scriptValuesSuffix + consumed;
                    bool parseSucceeded = true;

                    for (unsigned int scriptIndex = 0u; scriptIndex < scriptCount; ++scriptIndex)
                    {
                        if (static_cast<usize>(scriptIndex) >= rec.script.scripts.size())
                        {
                            parseSucceeded = false;
                            break;
                        }

                        Gameplay::ScriptComponent::ScriptInstance& scriptEntry =
                            rec.script.scripts[static_cast<usize>(scriptIndex)];
                        scriptEntry.numericState.clear();
                        scriptEntry.privateNumericState.clear();
                        scriptEntry.publicAnimatorAssets.clear();

                        auto parseNumericMap = [&](std::unordered_map<std::string, f64>& outMap) -> bool
                        {
                            unsigned int valueCount = 0u;
                            if (!ParseNextUInt(cursor, valueCount))
                            {
                                return false;
                            }

                            for (unsigned int valueIndex = 0u; valueIndex < valueCount; ++valueIndex)
                            {
                                char nameToken[1024] = {};
                                double value = 0.0;
                                if (!ParseNextToken(cursor, nameToken, sizeof(nameToken))
                                    || !ParseNextDouble(cursor, value))
                                {
                                    return false;
                                }

                                const std::string decodedName = DecodeAnimatorStringToken(nameToken);
                                if (!decodedName.empty())
                                {
                                    outMap[decodedName] = static_cast<f64>(value);
                                }
                            }

                            return true;
                        };

                        if (!parseNumericMap(scriptEntry.numericState)
                            || !parseNumericMap(scriptEntry.privateNumericState))
                        {
                            parseSucceeded = false;
                            break;
                        }

                        unsigned int animatorValueCount = 0u;
                        if (!ParseNextUInt(cursor, animatorValueCount))
                        {
                            parseSucceeded = false;
                            break;
                        }

                        for (unsigned int valueIndex = 0u; valueIndex < animatorValueCount; ++valueIndex)
                        {
                            char nameToken[1024] = {};
                            char pathToken[2048] = {};
                            if (!ParseNextToken(cursor, nameToken, sizeof(nameToken))
                                || !ParseNextToken(cursor, pathToken, sizeof(pathToken)))
                            {
                                parseSucceeded = false;
                                break;
                            }

                            const std::string decodedName = DecodeAnimatorStringToken(nameToken);
                            if (decodedName.empty())
                            {
                                continue;
                            }

                            scriptEntry.publicAnimatorAssets[decodedName] = DecodeAnimatorStringToken(pathToken);
                        }

                        if (!parseSucceeded)
                        {
                            break;
                        }
                    }

                    if (parseSucceeded)
                    {
                        rec.hasScript = (scriptCount > 0u) || rec.hasScript;
                    }
                }
            }
        }

        if (sceneVersion >= 70u)
        {
            const char* visualScriptSuffix = std::strstr(line, " VS ");
            if (visualScriptSuffix != nullptr)
            {
                unsigned int hasVisualScript = 0u;
                unsigned long long assetHigh = 0ull;
                unsigned long long assetLow = 0ull;
                int consumed = 0;
                if (std::sscanf(
                        visualScriptSuffix,
                        " VS %u %llu %llu%n",
                        &hasVisualScript,
                        &assetHigh,
                        &assetLow,
                        &consumed) == 3
                    && consumed > 0)
                {
                    rec.hasVisualScript = (hasVisualScript != 0u);
                    rec.visualScript = VisualScriptComponent{};
                    if (rec.hasVisualScript)
                    {
                        rec.visualScript.scriptAssetId = Asset::AssetID{
                            static_cast<u64>(assetHigh),
                            static_cast<u64>(assetLow)};

                        const char* cursor = visualScriptSuffix + consumed;
                        char pathToken[2048] = {};
                        if (ParseNextToken(cursor, pathToken, sizeof(pathToken)))
                        {
                            const std::string decodedPath = DecodeAnimatorStringToken(pathToken);
                            if (!decodedPath.empty())
                            {
                                std::snprintf(
                                    rec.visualScript.scriptAssetPath,
                                    sizeof(rec.visualScript.scriptAssetPath),
                                    "%s",
                                    decodedPath.c_str());
                            }
                        }
                    }
                }
            }
        }

        if (sceneVersion >= 34u)
        {
            const char* particleSuffix = std::strstr(line, " PS ");
            if (particleSuffix != nullptr)
            {
                unsigned int hasParticleSystem = 0u;
                unsigned int playing = 1u;
                unsigned int looping = 1u;
                unsigned int worldSpace = 0u;
                unsigned int maxParticles = 256u;
                unsigned int randomSeed = 1337u;
                const int psParsed = std::sscanf(
                    particleSuffix,
                    " PS %u %u %u %u %u %f %f %f %f %f %f %f %f %f %f %f %f %f %f %f %f %f %f %f %u",
                    &hasParticleSystem,
                    &playing,
                    &looping,
                    &worldSpace,
                    &maxParticles,
                    &rec.particleSystem.emissionRate,
                    &rec.particleSystem.duration,
                    &rec.particleSystem.lifetimeMin,
                    &rec.particleSystem.lifetimeMax,
                    &rec.particleSystem.startSpeed,
                    &rec.particleSystem.speedRandomness,
                    &rec.particleSystem.gravity.x,
                    &rec.particleSystem.gravity.y,
                    &rec.particleSystem.gravity.z,
                    &rec.particleSystem.startColor.x,
                    &rec.particleSystem.startColor.y,
                    &rec.particleSystem.startColor.z,
                    &rec.particleSystem.startColor.w,
                    &rec.particleSystem.endColor.x,
                    &rec.particleSystem.endColor.y,
                    &rec.particleSystem.endColor.z,
                    &rec.particleSystem.endColor.w,
                    &rec.particleSystem.startSize,
                    &rec.particleSystem.endSize,
                    &randomSeed);
                if (psParsed == 25)
                {
                    rec.hasParticleSystem = (hasParticleSystem != 0u);
                    rec.particleSystem.playing = (playing != 0u);
                    rec.particleSystem.looping = (looping != 0u);
                    rec.particleSystem.worldSpace = (worldSpace != 0u);
                    rec.particleSystem.maxParticles = maxParticles;
                    rec.particleSystem.randomSeed = randomSeed;
                }
            }
        }

        if (sceneVersion >= 35u)
        {
            const char* particleSuffixEx = std::strstr(line, " PSX ");
            if (particleSuffixEx != nullptr)
            {
                unsigned int shapeType = static_cast<unsigned int>(ParticleShapeType::Cone);
                unsigned int coneEmitFromVolume = 1u;
                unsigned int sphereEmitFromVolume = 1u;
                unsigned int cylinderEmitFromVolume = 1u;
                unsigned int hemisphereEmitFromVolume = 1u;
                unsigned int renderType = static_cast<unsigned int>(ParticleRenderType::Billboard);
                unsigned int meshGeometryType = static_cast<unsigned int>(MeshGeometryType::Sphere);
                unsigned long long spriteMaterialHigh = 0ull;
                unsigned long long spriteMaterialLow = 0ull;

                const int psxParsed = std::sscanf(
                    particleSuffixEx,
                    " PSX %u %f %f %f %u %f %u %f %f %f %f %f %u %f %u %u %u %llu %llu",
                    &shapeType,
                    &rec.particleSystem.coneRadius,
                    &rec.particleSystem.coneLength,
                    &rec.particleSystem.coneAngleDegrees,
                    &coneEmitFromVolume,
                    &rec.particleSystem.sphereRadius,
                    &sphereEmitFromVolume,
                    &rec.particleSystem.boxExtents.x,
                    &rec.particleSystem.boxExtents.y,
                    &rec.particleSystem.boxExtents.z,
                    &rec.particleSystem.cylinderRadius,
                    &rec.particleSystem.cylinderHeight,
                    &cylinderEmitFromVolume,
                    &rec.particleSystem.hemisphereRadius,
                    &hemisphereEmitFromVolume,
                    &renderType,
                    &meshGeometryType,
                    &spriteMaterialHigh,
                    &spriteMaterialLow);
                if (psxParsed == 19)
                {
                    rec.particleSystem.shapeType = static_cast<ParticleShapeType>(shapeType);
                    rec.particleSystem.coneEmitFromVolume = (coneEmitFromVolume != 0u);
                    rec.particleSystem.sphereEmitFromVolume = (sphereEmitFromVolume != 0u);
                    rec.particleSystem.cylinderEmitFromVolume = (cylinderEmitFromVolume != 0u);
                    rec.particleSystem.hemisphereEmitFromVolume = (hemisphereEmitFromVolume != 0u);
                    rec.particleSystem.renderType = static_cast<ParticleRenderType>(renderType);
                    rec.particleSystem.meshGeometryType = static_cast<MeshGeometryType>(meshGeometryType);
                    rec.particleSystem.spriteMaterialAssetId.high = spriteMaterialHigh;
                    rec.particleSystem.spriteMaterialAssetId.low = spriteMaterialLow;
                }
            }
        }

        if (rec.hasParticleSystem)
        {
            rec.particleSystem.maxParticles = std::max(rec.particleSystem.maxParticles, 1u);
            rec.particleSystem.emissionRate = std::max(rec.particleSystem.emissionRate, 0.0f);
            rec.particleSystem.duration = std::max(rec.particleSystem.duration, 0.0f);
            rec.particleSystem.lifetimeMin = std::max(rec.particleSystem.lifetimeMin, 0.001f);
            rec.particleSystem.lifetimeMax = std::max(rec.particleSystem.lifetimeMax, rec.particleSystem.lifetimeMin);
            rec.particleSystem.startSpeed = std::max(rec.particleSystem.startSpeed, 0.0f);
            rec.particleSystem.speedRandomness = std::max(rec.particleSystem.speedRandomness, 0.0f);
            rec.particleSystem.startSize = std::max(rec.particleSystem.startSize, 0.0f);
            rec.particleSystem.endSize = std::max(rec.particleSystem.endSize, 0.0f);

            if (static_cast<u32>(rec.particleSystem.shapeType) > static_cast<u32>(ParticleShapeType::Hemisphere))
            {
                rec.particleSystem.shapeType = ParticleShapeType::Cone;
            }
            rec.particleSystem.coneRadius = std::max(rec.particleSystem.coneRadius, 0.001f);
            rec.particleSystem.coneLength = std::max(rec.particleSystem.coneLength, 0.001f);
            rec.particleSystem.coneAngleDegrees = std::max(0.0f, std::min(rec.particleSystem.coneAngleDegrees, 89.0f));
            rec.particleSystem.sphereRadius = std::max(rec.particleSystem.sphereRadius, 0.001f);
            rec.particleSystem.boxExtents.x = std::max(rec.particleSystem.boxExtents.x, 0.0f);
            rec.particleSystem.boxExtents.y = std::max(rec.particleSystem.boxExtents.y, 0.0f);
            rec.particleSystem.boxExtents.z = std::max(rec.particleSystem.boxExtents.z, 0.0f);
            rec.particleSystem.cylinderRadius = std::max(rec.particleSystem.cylinderRadius, 0.001f);
            rec.particleSystem.cylinderHeight = std::max(rec.particleSystem.cylinderHeight, 0.001f);
            rec.particleSystem.hemisphereRadius = std::max(rec.particleSystem.hemisphereRadius, 0.001f);

            if (static_cast<u32>(rec.particleSystem.renderType) > static_cast<u32>(ParticleRenderType::Mesh))
            {
                rec.particleSystem.renderType = ParticleRenderType::Billboard;
            }
            if (static_cast<u32>(rec.particleSystem.meshGeometryType) > static_cast<u32>(MeshGeometryType::Capsule))
            {
                rec.particleSystem.meshGeometryType = MeshGeometryType::Sphere;
            }
        }

        if (sceneVersion < 53u
            && rec.hasCharacterController
            && rec.hasPhysicsBody
            && rec.physicsBody.interpolation == Physics::BodyInterpolation::None)
        {
            rec.physicsBody.interpolation = Physics::BodyInterpolation::Interpolate;
        }

        records.PushBack(rec);
    }

    while ((line = strtok_s(nullptr, "\r\n", &context)) != nullptr)
    {
        if (line[0] == '\0')
        {
            continue;
        }

        if (std::strncmp(line, "TRN ", 4) == 0)
        {
            unsigned int entityIndex = 0u;
            unsigned int terrainTypeRaw = 0u;
            float width = 0.0f;
            float length = 0.0f;
            float maxHeight = 0.0f;
            unsigned int heightResolution = 0u;
            unsigned int detailResolution = 0u;
            unsigned int chunkResolution = 129u;
            float lodDistance = 0.0f;
            unsigned long long materialHigh = 0ull;
            unsigned long long materialLow = 0ull;
            unsigned int castShadows = 1u;
            unsigned int receiveShadows = 1u;
            int selectedPaintLayer = -1;
            unsigned int splatMapResolution = 512u;
            unsigned int enableLOD = 1u;
            float lodDistance0 = 0.0f;
            float lodDistance1 = 80.0f;
            float lodDistance2 = 180.0f;
            float lodDistance3 = 350.0f;
            float lodHysteresis = 25.0f;
            unsigned int useLODSkirts = 1u;
            float skirtDepth = 10.0f;
            float maxRenderDistance = 1500.0f;

            const int parsedFieldCount = (sceneVersion >= 62u)
                ? std::sscanf(
                    line,
                    "TRN %u %u %f %f %f %u %u %u %f %llu %llu %u %u %d %u %u %f %f %f %f %f %u %f %f",
                    &entityIndex,
                    &terrainTypeRaw,
                    &width,
                    &length,
                    &maxHeight,
                    &heightResolution,
                    &detailResolution,
                    &chunkResolution,
                    &lodDistance,
                    &materialHigh,
                    &materialLow,
                    &castShadows,
                    &receiveShadows,
                    &selectedPaintLayer,
                    &splatMapResolution,
                    &enableLOD,
                    &lodDistance0,
                    &lodDistance1,
                    &lodDistance2,
                    &lodDistance3,
                    &lodHysteresis,
                    &useLODSkirts,
                    &skirtDepth,
                    &maxRenderDistance)
                : (sceneVersion >= 59u)
                ? std::sscanf(
                    line,
                    "TRN %u %u %f %f %f %u %u %u %f %llu %llu %u %u %d %u %u %f %f %f %f %f %u %f",
                    &entityIndex,
                    &terrainTypeRaw,
                    &width,
                    &length,
                    &maxHeight,
                    &heightResolution,
                    &detailResolution,
                    &chunkResolution,
                    &lodDistance,
                    &materialHigh,
                    &materialLow,
                    &castShadows,
                    &receiveShadows,
                    &selectedPaintLayer,
                    &splatMapResolution,
                    &enableLOD,
                    &lodDistance0,
                    &lodDistance1,
                    &lodDistance2,
                    &lodDistance3,
                    &lodHysteresis,
                    &useLODSkirts,
                    &skirtDepth)
                : (sceneVersion >= 56u)
                ? std::sscanf(
                    line,
                    "TRN %u %u %f %f %f %u %u %u %f %llu %llu %u %u %d %u",
                    &entityIndex,
                    &terrainTypeRaw,
                    &width,
                    &length,
                    &maxHeight,
                    &heightResolution,
                    &detailResolution,
                    &chunkResolution,
                    &lodDistance,
                    &materialHigh,
                    &materialLow,
                    &castShadows,
                    &receiveShadows,
                    &selectedPaintLayer,
                    &splatMapResolution)
                : (sceneVersion >= 55u)
                ? std::sscanf(
                    line,
                    "TRN %u %u %f %f %f %u %u %u %f %llu %llu %u %u",
                    &entityIndex,
                    &terrainTypeRaw,
                    &width,
                    &length,
                    &maxHeight,
                    &heightResolution,
                    &detailResolution,
                    &chunkResolution,
                    &lodDistance,
                    &materialHigh,
                    &materialLow,
                    &castShadows,
                    &receiveShadows)
                : std::sscanf(
                    line,
                    "TRN %u %u %f %f %f %u %u %f %llu %llu %u %u",
                    &entityIndex,
                    &terrainTypeRaw,
                    &width,
                    &length,
                    &maxHeight,
                    &heightResolution,
                    &detailResolution,
                    &lodDistance,
                    &materialHigh,
                    &materialLow,
                    &castShadows,
                    &receiveShadows);

            const int expectedFieldCount = (sceneVersion >= 62u)
                ? 24
                : (sceneVersion >= 59u)
                ? 23
                : (sceneVersion >= 56u)
                ? 15
                : ((sceneVersion >= 55u) ? 13 : 12);
            if (parsedFieldCount != expectedFieldCount)
            {
                return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
            }

            if (entityIndex >= records.Size()
                || heightResolution <= 1u
                || detailResolution == 0u
                || chunkResolution <= 1u
                || splatMapResolution == 0u)
            {
                return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
            }

            TerrainType terrainType = TerrainType::Static;
            switch (terrainTypeRaw)
            {
                case static_cast<unsigned int>(TerrainType::Static):
                    terrainType = TerrainType::Static;
                    break;
                case static_cast<unsigned int>(TerrainType::Infinite):
                    terrainType = TerrainType::Infinite;
                    break;
                case static_cast<unsigned int>(TerrainType::Voxel):
                    terrainType = TerrainType::Voxel;
                    break;
                case static_cast<unsigned int>(TerrainType::VoxelInfinite):
                    terrainType = TerrainType::VoxelInfinite;
                    break;
                default:
                    return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
            }

            SerializedEntity& rec = records[entityIndex];
            rec.hasTerrain = true;
            rec.terrain = TerrainComponent{};
            rec.terrain.type = terrainType;
            rec.terrain.chunkResolution = chunkResolution;
            rec.terrain.Initialize(heightResolution);
            rec.terrain.SetDimensions(width, length, maxHeight);
            rec.terrain.SetDetailResolution(detailResolution);
            rec.terrain.SetLodDistance(lodDistance);
            if (sceneVersion >= 59u)
            {
                rec.terrain.enableLOD = (enableLOD != 0u);
                rec.terrain.lodDistances[0] = std::max(lodDistance0, 0.0f);
                rec.terrain.lodDistances[1] = std::max(lodDistance1, rec.terrain.lodDistances[0]);
                rec.terrain.lodDistances[2] = std::max(lodDistance2, rec.terrain.lodDistances[1]);
                rec.terrain.lodDistances[3] = std::max(lodDistance3, rec.terrain.lodDistances[2]);
                rec.terrain.lodHysteresis = std::max(lodHysteresis, 0.0f);
                rec.terrain.useLODSkirts = (useLODSkirts != 0u);
                rec.terrain.skirtDepth = std::max(skirtDepth, 0.0f);
                rec.terrain.lodDistance = rec.terrain.lodDistances[1];
                rec.terrain.maxRenderDistance = std::max(maxRenderDistance, 0.0f);
            }
            rec.terrain.material = Asset::AssetID{
                static_cast<u64>(materialHigh),
                static_cast<u64>(materialLow)};
            rec.terrain.castShadows = (castShadows != 0u);
            rec.terrain.receiveShadows = (receiveShadows != 0u);
            rec.terrain.selectedPaintLayer = selectedPaintLayer;
            rec.terrain.splatMapResolution = static_cast<u32>(splatMapResolution);
            rec.terrainSamplesLoaded = 0u;
            continue;
        }

        if (std::strncmp(line, "TPL ", 4) == 0)
        {
            const char* cursor = line + 4;
            unsigned int entityIndex = 0u;
            unsigned int layerIndex = 0u;
            unsigned int layerUsed = 1u;
            char nameToken[512] = {};
            unsigned long long materialHigh = 0ull;
            unsigned long long materialLow = 0ull;
            unsigned long long albedoHigh = 0ull;
            unsigned long long albedoLow = 0ull;
            unsigned long long normalHigh = 0ull;
            unsigned long long normalLow = 0ull;
            unsigned long long ormHigh = 0ull;
            unsigned long long ormLow = 0ull;
            float tiling = 10.0f;
            float normalStrength = 1.0f;
            float roughness = 1.0f;
            float metallic = 0.0f;
            unsigned int visible = 1u;
            unsigned int locked = 0u;
            unsigned int weightmapIndex = 0u;
            unsigned int channelIndex = layerIndex;
            unsigned int autoEnabled = 0u;
            float autoMinWorldHeight = -100000.0f;
            float autoMaxWorldHeight = 100000.0f;
            float autoHeightBlendRange = 10.0f;
            float autoMinSlopeDegrees = 0.0f;
            float autoMaxSlopeDegrees = 90.0f;
            float autoSlopeBlendRange = 5.0f;
            float autoNoiseScale = 0.0f;
            float autoNoiseStrength = 0.0f;
            float autoWeight = 1.0f;
            unsigned int autoPaintMode = static_cast<unsigned int>(TerrainAutoPaintMode::PaintOverridesAuto);
            unsigned int layerType = static_cast<unsigned int>(TerrainLayerType::ManualPaint);
            unsigned int autoPlacementEnabled = 1u;
            float autoPlacementNoiseScale = 0.02f;
            float autoPlacementNoiseStrength = 0.2f;
            float autoPlacementBlendSoftness = 1.0f;
            unsigned int autoPlacementNormalize = 1u;
            unsigned int autoPlacementManualMode = static_cast<unsigned int>(TerrainAutoPaintMode::PaintOverridesAuto);

            if (!ParseNextUInt(cursor, entityIndex)
                || !ParseNextUInt(cursor, layerIndex)
                || ((sceneVersion >= 57u) && !ParseNextUInt(cursor, layerUsed))
                || !ParseNextToken(cursor, nameToken, sizeof(nameToken))
                || !ParseNextUInt64(cursor, materialHigh)
                || !ParseNextUInt64(cursor, materialLow)
                || !ParseNextUInt64(cursor, albedoHigh)
                || !ParseNextUInt64(cursor, albedoLow)
                || !ParseNextUInt64(cursor, normalHigh)
                || !ParseNextUInt64(cursor, normalLow)
                || !ParseNextUInt64(cursor, ormHigh)
                || !ParseNextUInt64(cursor, ormLow)
                || !ParseNextFloat(cursor, tiling)
                || !ParseNextFloat(cursor, normalStrength)
                || !ParseNextFloat(cursor, roughness)
                || !ParseNextFloat(cursor, metallic)
                || !ParseNextUInt(cursor, visible)
                || !ParseNextUInt(cursor, locked)
                || ((sceneVersion >= 58u) && !ParseNextUInt(cursor, weightmapIndex))
                || ((sceneVersion >= 58u) && !ParseNextUInt(cursor, channelIndex))
                || ((sceneVersion >= 68u) && !ParseNextUInt(cursor, autoEnabled))
                || ((sceneVersion >= 68u) && !ParseNextFloat(cursor, autoMinWorldHeight))
                || ((sceneVersion >= 68u) && !ParseNextFloat(cursor, autoMaxWorldHeight))
                || ((sceneVersion >= 68u) && !ParseNextFloat(cursor, autoHeightBlendRange))
                || ((sceneVersion >= 68u) && !ParseNextFloat(cursor, autoMinSlopeDegrees))
                || ((sceneVersion >= 68u) && !ParseNextFloat(cursor, autoMaxSlopeDegrees))
                || ((sceneVersion >= 68u) && !ParseNextFloat(cursor, autoSlopeBlendRange))
                || ((sceneVersion >= 68u) && !ParseNextFloat(cursor, autoNoiseScale))
                || ((sceneVersion >= 68u) && !ParseNextFloat(cursor, autoNoiseStrength))
                || ((sceneVersion >= 68u) && !ParseNextFloat(cursor, autoWeight))
                || ((sceneVersion >= 68u) && !ParseNextUInt(cursor, autoPaintMode))
                || ((sceneVersion >= 69u) && !ParseNextUInt(cursor, layerType))
                || ((sceneVersion >= 69u) && !ParseNextUInt(cursor, autoPlacementEnabled))
                || ((sceneVersion >= 69u) && !ParseNextFloat(cursor, autoPlacementNoiseScale))
                || ((sceneVersion >= 69u) && !ParseNextFloat(cursor, autoPlacementNoiseStrength))
                || ((sceneVersion >= 69u) && !ParseNextFloat(cursor, autoPlacementBlendSoftness))
                || ((sceneVersion >= 69u) && !ParseNextUInt(cursor, autoPlacementNormalize))
                || ((sceneVersion >= 69u) && !ParseNextUInt(cursor, autoPlacementManualMode)))
            {
                return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
            }

            if (entityIndex >= records.Size()
                || !records[entityIndex].hasTerrain
                || layerIndex >= kMaxTerrainPaintLayers)
            {
                return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
            }

            TerrainComponent& terrain = records[entityIndex].terrain;
            TerrainMaterialLayer& layer = terrain.paintLayers[layerIndex];
            layer.type = (sceneVersion >= 69u && layerType == static_cast<unsigned int>(TerrainLayerType::AutoPlacement))
                ? TerrainLayerType::AutoPlacement
                : TerrainLayerType::ManualPaint;
            layer.name = DecodeAnimatorStringToken(nameToken);
            if (layer.name.empty())
            {
                layer.name = "Layer";
            }
            layer.material = Asset::AssetID{static_cast<u64>(materialHigh), static_cast<u64>(materialLow)};
            layer.albedoTexture = Asset::AssetID{static_cast<u64>(albedoHigh), static_cast<u64>(albedoLow)};
            layer.normalTexture = Asset::AssetID{static_cast<u64>(normalHigh), static_cast<u64>(normalLow)};
            layer.ormTexture = Asset::AssetID{static_cast<u64>(ormHigh), static_cast<u64>(ormLow)};
            layer.tiling = std::max(tiling, 0.01f);
            layer.normalStrength = std::max(normalStrength, 0.0f);
            layer.roughness = std::clamp(roughness, 0.0f, 1.0f);
            layer.metallic = std::clamp(metallic, 0.0f, 1.0f);
            layer.visible = visible != 0u;
            layer.locked = locked != 0u;
            layer.weightmapIndex = (sceneVersion >= 58u) ? static_cast<u32>(weightmapIndex) : 0u;
            layer.channelIndex = (sceneVersion >= 58u)
                ? static_cast<u32>(std::min(channelIndex, static_cast<unsigned int>(kMaxTerrainPaintLayers - 1u)))
                : layerIndex;
            layer.autoRule.enabled = false;
            layer.autoRule.minWorldHeight = autoMinWorldHeight;
            layer.autoRule.maxWorldHeight = std::max(autoMaxWorldHeight, layer.autoRule.minWorldHeight);
            layer.autoRule.heightBlendRange = std::max(autoHeightBlendRange, 0.0f);
            layer.autoRule.minSlopeDegrees = std::clamp(autoMinSlopeDegrees, 0.0f, 90.0f);
            layer.autoRule.maxSlopeDegrees = std::clamp(autoMaxSlopeDegrees, layer.autoRule.minSlopeDegrees, 90.0f);
            layer.autoRule.slopeBlendRange = std::max(autoSlopeBlendRange, 0.0f);
            layer.autoRule.noiseScale = std::max(autoNoiseScale, 0.0f);
            layer.autoRule.noiseStrength = std::clamp(autoNoiseStrength, 0.0f, 1.0f);
            layer.autoRule.weight = std::clamp(autoWeight, 0.0f, 1.0f);
            layer.autoPaintMode = (autoPaintMode <= static_cast<unsigned int>(TerrainAutoPaintMode::AutoWithPaintExclusion))
                ? static_cast<TerrainAutoPaintMode>(autoPaintMode)
                : TerrainAutoPaintMode::PaintOverridesAuto;
            layer.autoPlacement.enabled = autoPlacementEnabled != 0u;
            layer.autoPlacement.name = layer.name;
            layer.autoPlacement.noiseScale = std::max(autoPlacementNoiseScale, 0.0f);
            layer.autoPlacement.noiseStrength = std::clamp(autoPlacementNoiseStrength, 0.0f, 1.0f);
            layer.autoPlacement.globalBlendSoftness = std::max(autoPlacementBlendSoftness, 0.05f);
            layer.autoPlacement.normalizeSlotWeights = autoPlacementNormalize != 0u;
            layer.autoPlacement.manualInteractionMode =
                (autoPlacementManualMode <= static_cast<unsigned int>(TerrainAutoPaintMode::AutoWithPaintExclusion))
                    ? static_cast<TerrainAutoPaintMode>(autoPlacementManualMode)
                    : TerrainAutoPaintMode::PaintOverridesAuto;
            if (layer.type == TerrainLayerType::AutoPlacement)
            {
                layer.autoPlacement.slots.clear();
            }

            if (sceneVersion >= 57u)
            {
                terrain.paintLayerUsed[layerIndex] = (layerUsed != 0u);
            }
            else
            {
                terrain.paintLayerUsed[layerIndex] = IsTerrainPaintLayerMeaningfullyAssigned(layer);
            }
            continue;
        }

        if (std::strncmp(line, "TAP ", 4) == 0)
        {
            const char* cursor = line + 4;
            unsigned int entityIndex = 0u;
            unsigned int layerIndex = 0u;
            unsigned int slotIndex = 0u;
            char nameToken[512] = {};
            unsigned long long materialHigh = 0ull;
            unsigned long long materialLow = 0ull;
            float minHeight = -100000.0f;
            float maxHeight = 100000.0f;
            float heightBlendRange = 20.0f;
            float minSlopeDegrees = 0.0f;
            float maxSlopeDegrees = 90.0f;
            float slopeBlendRange = 8.0f;
            float weight = 1.0f;

            if (!ParseNextUInt(cursor, entityIndex)
                || !ParseNextUInt(cursor, layerIndex)
                || !ParseNextUInt(cursor, slotIndex)
                || !ParseNextToken(cursor, nameToken, sizeof(nameToken))
                || !ParseNextUInt64(cursor, materialHigh)
                || !ParseNextUInt64(cursor, materialLow)
                || !ParseNextFloat(cursor, minHeight)
                || !ParseNextFloat(cursor, maxHeight)
                || !ParseNextFloat(cursor, heightBlendRange)
                || !ParseNextFloat(cursor, minSlopeDegrees)
                || !ParseNextFloat(cursor, maxSlopeDegrees)
                || !ParseNextFloat(cursor, slopeBlendRange)
                || !ParseNextFloat(cursor, weight))
            {
                return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
            }

            if (entityIndex >= records.Size()
                || !records[entityIndex].hasTerrain
                || layerIndex >= kMaxTerrainPaintLayers)
            {
                return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
            }

            TerrainMaterialLayer& layer = records[entityIndex].terrain.paintLayers[layerIndex];
            layer.type = TerrainLayerType::AutoPlacement;
            if (layer.autoPlacement.slots.size() <= slotIndex)
            {
                layer.autoPlacement.slots.resize(static_cast<usize>(slotIndex) + 1u);
            }

            TerrainAutoPlacementMaterialSlot& slot = layer.autoPlacement.slots[slotIndex];
            slot.name = DecodeAnimatorStringToken(nameToken);
            if (slot.name.empty())
            {
                slot.name = "Material";
            }
            slot.material = Asset::AssetID{static_cast<u64>(materialHigh), static_cast<u64>(materialLow)};
            slot.minHeight = minHeight;
            slot.maxHeight = std::max(maxHeight, slot.minHeight);
            slot.heightBlendRange = std::max(heightBlendRange, 0.0f);
            slot.minSlopeDegrees = std::clamp(minSlopeDegrees, 0.0f, 90.0f);
            slot.maxSlopeDegrees = std::clamp(maxSlopeDegrees, slot.minSlopeDegrees, 90.0f);
            slot.slopeBlendRange = std::clamp(slopeBlendRange, 0.0f, 90.0f);
            slot.weight = std::clamp(weight, 0.0f, 1.0f);
            continue;
        }

        if (std::strncmp(line, "THD ", 4) == 0)
        {
            unsigned int entityIndex = 0u;
            unsigned int sampleStart = 0u;
            unsigned int sampleCount = 0u;
            int charsReadForPrefix = 0;
            if (std::sscanf(
                    line,
                    "THD %u %u %u%n",
                    &entityIndex,
                    &sampleStart,
                    &sampleCount,
                    &charsReadForPrefix) != 3
                || charsReadForPrefix <= 0)
            {
                return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
            }

            if (entityIndex >= records.Size() || !records[entityIndex].hasTerrain)
            {
                return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
            }

            TerrainComponent& terrain = records[entityIndex].terrain;
            const usize totalSampleCount = terrain.heightData.size();
            if (static_cast<usize>(sampleStart) + static_cast<usize>(sampleCount) > totalSampleCount)
            {
                return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
            }

            const char* cursor = line + charsReadForPrefix;
            for (u32 sampleOffset = 0; sampleOffset < sampleCount; ++sampleOffset)
            {
                float value = 0.0f;
                if (!ParseNextFloat(cursor, value))
                {
                    return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
                }

                terrain.heightData[static_cast<usize>(sampleStart + sampleOffset)] = std::clamp(value, -1.0f, 1.0f);
            }

            records[entityIndex].terrainSamplesLoaded += sampleCount;
            continue;
        }

        if (std::strncmp(line, "TSM ", 4) == 0)
        {
            unsigned int entityIndex = 0u;
            unsigned int splatMapIndex = 0u;
            unsigned int width = 0u;
            unsigned int height = 0u;
            unsigned int weightCount = 0u;
            if (std::sscanf(
                    line,
                    "TSM %u %u %u %u %u",
                    &entityIndex,
                    &splatMapIndex,
                    &width,
                    &height,
                    &weightCount) != 5)
            {
                return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
            }

            if (entityIndex >= records.Size()
                || !records[entityIndex].hasTerrain
                || width == 0u
                || height == 0u
                || static_cast<usize>(width) * static_cast<usize>(height) != static_cast<usize>(weightCount))
            {
                return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
            }

            TerrainComponent& terrain = records[entityIndex].terrain;
            if (terrain.weightmaps.size() <= splatMapIndex)
            {
                terrain.weightmaps.resize(static_cast<usize>(splatMapIndex) + 1u);
            }

            TerrainWeightmap& weightmap = terrain.weightmaps[splatMapIndex];
            weightmap.resolution = static_cast<u32>(width);
            weightmap.weights.assign(static_cast<usize>(weightCount), glm::vec4(0.0f));
            weightmap.gpuTexture = Asset::AssetHandleBase::Invalid();
            weightmap.dirty = true;
            ClearWeightmapDirtyRegion(weightmap);
            continue;
        }

        if (std::strncmp(line, "TSW ", 4) == 0)
        {
            unsigned int entityIndex = 0u;
            unsigned int splatMapIndex = 0u;
            unsigned int texelStart = 0u;
            unsigned int texelCount = 0u;
            int charsReadForPrefix = 0;
            if (std::sscanf(
                    line,
                    "TSW %u %u %u %u%n",
                    &entityIndex,
                    &splatMapIndex,
                    &texelStart,
                    &texelCount,
                    &charsReadForPrefix) != 4
                || charsReadForPrefix <= 0)
            {
                return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
            }

            if (entityIndex >= records.Size()
                || !records[entityIndex].hasTerrain
                || splatMapIndex >= records[entityIndex].terrain.weightmaps.size())
            {
                return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
            }

            TerrainWeightmap& weightmap = records[entityIndex].terrain.weightmaps[splatMapIndex];
            if (static_cast<usize>(texelStart) + static_cast<usize>(texelCount) > weightmap.weights.size())
            {
                return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
            }

            const char* cursor = line + charsReadForPrefix;
            for (u32 texelOffset = 0; texelOffset < texelCount; ++texelOffset)
            {
                glm::vec4 weight{};
                if (!ParseNextFloat(cursor, weight.x)
                    || !ParseNextFloat(cursor, weight.y)
                    || !ParseNextFloat(cursor, weight.z)
                    || !ParseNextFloat(cursor, weight.w))
                {
                    return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
                }

                weightmap.weights[static_cast<usize>(texelStart + texelOffset)] = weight;
            }
            weightmap.dirty = true;
            ClearWeightmapDirtyRegion(weightmap);
            continue;
        }

        if (std::strncmp(line, "TFH ", 4) == 0)
        {
            unsigned int entityIndex = 0u;
            unsigned long long nextInstanceId = 1ull;
            unsigned int foliageTypeCount = 0u;
            unsigned int foliageInstanceCount = 0u;
            if (std::sscanf(
                    line,
                    "TFH %u %llu %u %u",
                    &entityIndex,
                    &nextInstanceId,
                    &foliageTypeCount,
                    &foliageInstanceCount) != 4)
            {
                return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
            }

            if (entityIndex >= records.Size() || !records[entityIndex].hasTerrain)
            {
                return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
            }

            TerrainFoliageComponent& foliage = records[entityIndex].terrain.foliage;
            foliage.foliageTypes.clear();
            foliage.instances.clear();
            foliage.cells.clear();
            foliage.instanceIdToIndex.clear();
            foliage.dirtyCellKeys.clear();
            foliage.dirtyCellSet.clear();
            foliage.foliageTypes.reserve(static_cast<usize>(foliageTypeCount));
            foliage.instances.reserve(static_cast<usize>(foliageInstanceCount));
            foliage.nextInstanceId = std::max<u64>(static_cast<u64>(nextInstanceId), 1ull);
            foliage.dirty = true;
            foliage.dirtyAllBatches = true;
            foliage.cellsDirty = true;

            records[entityIndex].terrainFoliageSourceSurfaceSerializedIndices.clear();
            records[entityIndex].terrainFoliageSourceSurfaceSerializedIndices.reserve(static_cast<usize>(foliageInstanceCount));
            continue;
        }

        if (std::strncmp(line, "TFT ", 4) == 0)
        {
            const char* cursor = line + 4;
            unsigned int entityIndex = 0u;
            unsigned int foliageTypeIndex = 0u;
            char nameToken[512] = {};
            unsigned int renderTypeRaw = 0u;
            unsigned long long meshHigh = 0ull;
            unsigned long long meshLow = 0ull;
            unsigned long long materialHigh = 0ull;
            unsigned long long materialLow = 0ull;
            unsigned long long shaderHigh = 0ull;
            unsigned long long shaderLow = 0ull;
            unsigned int enabled = 1u;
            float density = 1.0f;
            float minScale = 0.8f;
            float maxScale = 1.2f;
            float minSpacing = 0.0f;
            unsigned int randomYaw = 1u;
            unsigned int alignToSurface = 1u;
            unsigned int paintOnTerrain = 1u;
            unsigned int paintOnStaticMeshes = 1u;
            float minSlope = 0.0f;
            float maxSlope = 45.0f;
            float minHeight = -100000.0f;
            float maxHeight = 100000.0f;
            float cullStartDistance = 500.0f;
            float cullEndDistance = 1500.0f;
            unsigned int useLayerMask = 0u;
            int terrainLayerIndex = -1;
            float minLayerWeight = 0.5f;
            unsigned int grassFloatCount = 0u;
            unsigned int grassVectorCount = 0u;
            unsigned int grassTextureCount = 0u;

            if (!ParseNextUInt(cursor, entityIndex)
                || !ParseNextUInt(cursor, foliageTypeIndex)
                || !ParseNextToken(cursor, nameToken, sizeof(nameToken))
                || !ParseNextUInt(cursor, renderTypeRaw)
                || !ParseNextUInt64(cursor, meshHigh)
                || !ParseNextUInt64(cursor, meshLow)
                || !ParseNextUInt64(cursor, materialHigh)
                || !ParseNextUInt64(cursor, materialLow)
                || !ParseNextUInt64(cursor, shaderHigh)
                || !ParseNextUInt64(cursor, shaderLow)
                || !ParseNextUInt(cursor, enabled)
                || !ParseNextFloat(cursor, density)
                || !ParseNextFloat(cursor, minScale)
                || !ParseNextFloat(cursor, maxScale)
                || !ParseNextFloat(cursor, minSpacing)
                || !ParseNextUInt(cursor, randomYaw)
                || !ParseNextUInt(cursor, alignToSurface)
                || !ParseNextUInt(cursor, paintOnTerrain)
                || !ParseNextUInt(cursor, paintOnStaticMeshes)
                || !ParseNextFloat(cursor, minSlope)
                || !ParseNextFloat(cursor, maxSlope)
                || !ParseNextFloat(cursor, minHeight)
                || !ParseNextFloat(cursor, maxHeight)
                || !ParseNextFloat(cursor, cullStartDistance)
                || !ParseNextFloat(cursor, cullEndDistance)
                || !ParseNextUInt(cursor, useLayerMask)
                || !ParseNextInt(cursor, terrainLayerIndex)
                || !ParseNextFloat(cursor, minLayerWeight)
                || !ParseNextUInt(cursor, grassFloatCount)
                || !ParseNextUInt(cursor, grassVectorCount)
                || !ParseNextUInt(cursor, grassTextureCount))
            {
                return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
            }

            if (entityIndex >= records.Size() || !records[entityIndex].hasTerrain)
            {
                return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
            }

            FoliageRenderType renderType = FoliageRenderType::Mesh;
            switch (renderTypeRaw)
            {
                case static_cast<unsigned int>(FoliageRenderType::Mesh):
                    renderType = FoliageRenderType::Mesh;
                    break;
                case static_cast<unsigned int>(FoliageRenderType::Grass):
                    renderType = FoliageRenderType::Grass;
                    break;
                case static_cast<unsigned int>(FoliageRenderType::ProceduralGrass):
                    renderType = FoliageRenderType::ProceduralGrass;
                    break;
                default:
                    return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
            }

            TerrainFoliageComponent& foliage = records[entityIndex].terrain.foliage;
            if (foliage.foliageTypes.size() <= foliageTypeIndex)
            {
                foliage.foliageTypes.resize(static_cast<usize>(foliageTypeIndex) + 1u);
            }

            FoliageType& type = foliage.foliageTypes[foliageTypeIndex];
            type.name = DecodeAnimatorStringToken(nameToken);
            if (type.name.empty())
            {
                type.name = "Foliage";
            }
            type.renderType = renderType;
            type.mesh = Asset::AssetID{static_cast<u64>(meshHigh), static_cast<u64>(meshLow)};
            type.material = Asset::AssetID{static_cast<u64>(materialHigh), static_cast<u64>(materialLow)};
            type.materialSlots.clear();
            type.grassShader = Asset::AssetID{static_cast<u64>(shaderHigh), static_cast<u64>(shaderLow)};
            type.enabled = (enabled != 0u);
            type.castShadows = (renderType == FoliageRenderType::Grass || renderType == FoliageRenderType::ProceduralGrass) ? false : true;
            type.receiveShadows = true;
            type.enableCollisions = true;
            type.density = std::max(density, 0.0f);
            type.minScale = std::max(minScale, 0.0f);
            type.maxScale = std::max(maxScale, type.minScale);
            type.minSpacing = std::max(minSpacing, 0.0f);
            type.randomYaw = (randomYaw != 0u);
            type.alignToSurface = (alignToSurface != 0u);
            type.paintOnTerrain = (paintOnTerrain != 0u);
            type.paintOnStaticMeshes = (paintOnStaticMeshes != 0u);
            type.minSlope = std::clamp(minSlope, 0.0f, 90.0f);
            type.maxSlope = std::clamp(maxSlope, type.minSlope, 90.0f);
            type.minHeight = minHeight;
            type.maxHeight = std::max(maxHeight, type.minHeight);
            type.cullStartDistance = std::max(cullStartDistance, 0.0f);
            type.cullEndDistance = std::max(cullEndDistance, type.cullStartDistance);
            type.useLayerMask = (useLayerMask != 0u);
            type.terrainLayerIndex = terrainLayerIndex;
            type.minLayerWeight = std::clamp(minLayerWeight, 0.0f, 1.0f);
            type.grassFloatParameters.clear();
            type.grassVectorParameters.clear();
            type.grassTextureParameters.clear();
            type.grassFloatParameters.reserve(static_cast<usize>(grassFloatCount));
            type.grassVectorParameters.reserve(static_cast<usize>(grassVectorCount));
            type.grassTextureParameters.reserve(static_cast<usize>(grassTextureCount));
            continue;
        }

        if (std::strncmp(line, "TFS ", 4) == 0)
        {
            const char* cursor = line + 4;
            unsigned int entityIndex = 0u;
            unsigned int foliageTypeIndex = 0u;
            unsigned int castShadows = 1u;
            unsigned int receiveShadows = 1u;
            unsigned int enableCollisions = 1u;

            if (!ParseNextUInt(cursor, entityIndex)
                || !ParseNextUInt(cursor, foliageTypeIndex)
                || !ParseNextUInt(cursor, castShadows)
                || !ParseNextUInt(cursor, receiveShadows)
                || !ParseNextUInt(cursor, enableCollisions))
            {
                return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
            }

            if (entityIndex >= records.Size() || !records[entityIndex].hasTerrain)
            {
                return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
            }

            TerrainFoliageComponent& foliage = records[entityIndex].terrain.foliage;
            if (foliage.foliageTypes.size() <= foliageTypeIndex)
            {
                foliage.foliageTypes.resize(static_cast<usize>(foliageTypeIndex) + 1u);
            }

            FoliageType& type = foliage.foliageTypes[foliageTypeIndex];
            type.castShadows = (castShadows != 0u);
            type.receiveShadows = (receiveShadows != 0u);
            type.enableCollisions = (enableCollisions != 0u);
            continue;
        }

        if (std::strncmp(line, "TFM ", 4) == 0)
        {
            const char* cursor = line + 4;
            unsigned int entityIndex = 0u;
            unsigned int foliageTypeIndex = 0u;
            unsigned int materialSlotCount = 0u;

            if (!ParseNextUInt(cursor, entityIndex)
                || !ParseNextUInt(cursor, foliageTypeIndex)
                || !ParseNextUInt(cursor, materialSlotCount))
            {
                return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
            }

            if (entityIndex >= records.Size() || !records[entityIndex].hasTerrain)
            {
                return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
            }

            TerrainFoliageComponent& foliage = records[entityIndex].terrain.foliage;
            if (foliage.foliageTypes.size() <= foliageTypeIndex)
            {
                foliage.foliageTypes.resize(static_cast<usize>(foliageTypeIndex) + 1u);
            }

            FoliageType& type = foliage.foliageTypes[foliageTypeIndex];
            type.materialSlots.clear();
            type.materialSlots.reserve(static_cast<usize>(materialSlotCount));

            for (u32 slotIndex = 0u; slotIndex < materialSlotCount; ++slotIndex)
            {
                unsigned long long materialHigh = 0ull;
                unsigned long long materialLow = 0ull;
                if (!ParseNextUInt64(cursor, materialHigh)
                    || !ParseNextUInt64(cursor, materialLow))
                {
                    return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
                }

                type.materialSlots.push_back(Asset::AssetID{
                    static_cast<u64>(materialHigh),
                    static_cast<u64>(materialLow)});
            }

            continue;
        }

        if (std::strncmp(line, "TFF ", 4) == 0)
        {
            const char* cursor = line + 4;
            unsigned int entityIndex = 0u;
            unsigned int foliageTypeIndex = 0u;
            unsigned int parameterIndex = 0u;
            char nameToken[512] = {};
            float value = 0.0f;

            if (!ParseNextUInt(cursor, entityIndex)
                || !ParseNextUInt(cursor, foliageTypeIndex)
                || !ParseNextUInt(cursor, parameterIndex)
                || !ParseNextToken(cursor, nameToken, sizeof(nameToken))
                || !ParseNextFloat(cursor, value))
            {
                return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
            }

            if (entityIndex >= records.Size() || !records[entityIndex].hasTerrain)
            {
                return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
            }

            TerrainFoliageComponent& foliage = records[entityIndex].terrain.foliage;
            if (foliage.foliageTypes.size() <= foliageTypeIndex)
            {
                foliage.foliageTypes.resize(static_cast<usize>(foliageTypeIndex) + 1u);
            }

            FoliageType& type = foliage.foliageTypes[foliageTypeIndex];
            if (type.grassFloatParameters.size() <= parameterIndex)
            {
                type.grassFloatParameters.resize(static_cast<usize>(parameterIndex) + 1u);
            }

            FoliageType::GrassFloatParameter& parameter = type.grassFloatParameters[parameterIndex];
            parameter.name = DecodeAnimatorStringToken(nameToken);
            if (parameter.name.empty())
            {
                parameter.name = "Float";
            }
            parameter.value = value;
            continue;
        }

        if (std::strncmp(line, "TFV ", 4) == 0)
        {
            const char* cursor = line + 4;
            unsigned int entityIndex = 0u;
            unsigned int foliageTypeIndex = 0u;
            unsigned int parameterIndex = 0u;
            char nameToken[512] = {};
            float valueX = 0.0f;
            float valueY = 0.0f;
            float valueZ = 0.0f;
            float valueW = 0.0f;

            if (!ParseNextUInt(cursor, entityIndex)
                || !ParseNextUInt(cursor, foliageTypeIndex)
                || !ParseNextUInt(cursor, parameterIndex)
                || !ParseNextToken(cursor, nameToken, sizeof(nameToken))
                || !ParseNextFloat(cursor, valueX)
                || !ParseNextFloat(cursor, valueY)
                || !ParseNextFloat(cursor, valueZ)
                || !ParseNextFloat(cursor, valueW))
            {
                return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
            }

            if (entityIndex >= records.Size() || !records[entityIndex].hasTerrain)
            {
                return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
            }

            TerrainFoliageComponent& foliage = records[entityIndex].terrain.foliage;
            if (foliage.foliageTypes.size() <= foliageTypeIndex)
            {
                foliage.foliageTypes.resize(static_cast<usize>(foliageTypeIndex) + 1u);
            }

            FoliageType& type = foliage.foliageTypes[foliageTypeIndex];
            if (type.grassVectorParameters.size() <= parameterIndex)
            {
                type.grassVectorParameters.resize(static_cast<usize>(parameterIndex) + 1u);
            }

            FoliageType::GrassVectorParameter& parameter = type.grassVectorParameters[parameterIndex];
            parameter.name = DecodeAnimatorStringToken(nameToken);
            if (parameter.name.empty())
            {
                parameter.name = "Vector";
            }
            parameter.value = glm::vec4(valueX, valueY, valueZ, valueW);
            continue;
        }

        if (std::strncmp(line, "TFX ", 4) == 0)
        {
            const char* cursor = line + 4;
            unsigned int entityIndex = 0u;
            unsigned int foliageTypeIndex = 0u;
            unsigned int parameterIndex = 0u;
            char nameToken[512] = {};
            unsigned long long textureHigh = 0ull;
            unsigned long long textureLow = 0ull;

            if (!ParseNextUInt(cursor, entityIndex)
                || !ParseNextUInt(cursor, foliageTypeIndex)
                || !ParseNextUInt(cursor, parameterIndex)
                || !ParseNextToken(cursor, nameToken, sizeof(nameToken))
                || !ParseNextUInt64(cursor, textureHigh)
                || !ParseNextUInt64(cursor, textureLow))
            {
                return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
            }

            if (entityIndex >= records.Size() || !records[entityIndex].hasTerrain)
            {
                return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
            }

            TerrainFoliageComponent& foliage = records[entityIndex].terrain.foliage;
            if (foliage.foliageTypes.size() <= foliageTypeIndex)
            {
                foliage.foliageTypes.resize(static_cast<usize>(foliageTypeIndex) + 1u);
            }

            FoliageType& type = foliage.foliageTypes[foliageTypeIndex];
            if (type.grassTextureParameters.size() <= parameterIndex)
            {
                type.grassTextureParameters.resize(static_cast<usize>(parameterIndex) + 1u);
            }

            FoliageType::GrassTextureParameter& parameter = type.grassTextureParameters[parameterIndex];
            parameter.name = DecodeAnimatorStringToken(nameToken);
            if (parameter.name.empty())
            {
                parameter.name = "Texture";
            }
            parameter.texture = Asset::AssetID{
                static_cast<u64>(textureHigh),
                static_cast<u64>(textureLow)};
            continue;
        }

        if (std::strncmp(line, "TFP ", 4) == 0)
        {
            const char* cursor = line + 4;
            auto CountRemainingTokens = [](const char* tokenCursor) -> unsigned int
            {
                unsigned int tokenCount = 0u;
                const char* it = tokenCursor;
                while (it != nullptr && *it != '\0')
                {
                    while (*it == ' ' || *it == '\t' || *it == '\r' || *it == '\n')
                    {
                        ++it;
                    }

                    if (*it == '\0')
                    {
                        break;
                    }

                    ++tokenCount;

                    while (*it != '\0' && *it != ' ' && *it != '\t' && *it != '\r' && *it != '\n')
                    {
                        ++it;
                    }
                }

                return tokenCount;
            };

            unsigned int entityIndex = 0u;
            unsigned int foliageTypeIndex = 0u;
            unsigned int proceduralSeed = 0u;
            float proceduralCellSize = 8.0f;
            float proceduralCullDistance = 80.0f;
            float proceduralPatchScale = 0.05f;
            float proceduralPatchThreshold = 0.25f;
            unsigned int proceduralCandidatesPerAxis = 8u;
            float proceduralJitterStrength = 0.35f;
            unsigned int proceduralDensityMapResolution = 512u;
            unsigned int proceduralLayerBlendModeRaw = 0u;
            unsigned int proceduralSpawnModeRaw = 0u;
            unsigned int proceduralLayerMaskCount = 0u;
            float proceduralBaseDensity = -1.0f;

            if (!ParseNextUInt(cursor, entityIndex)
                || !ParseNextUInt(cursor, foliageTypeIndex)
                || !ParseNextUInt(cursor, proceduralSeed)
                || !ParseNextFloat(cursor, proceduralCellSize)
                || !ParseNextFloat(cursor, proceduralCullDistance)
                || !ParseNextFloat(cursor, proceduralPatchScale)
                || !ParseNextFloat(cursor, proceduralPatchThreshold)
                || !ParseNextUInt(cursor, proceduralCandidatesPerAxis))
            {
                return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
            }

            const unsigned int trailingTokenCount = CountRemainingTokens(cursor);
            if (trailingTokenCount >= 4u)
            {
                const char* optionalCursor = cursor;
                if (!ParseNextFloat(optionalCursor, proceduralJitterStrength))
                {
                    return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
                }

                cursor = optionalCursor;
            }

            if (!ParseNextUInt(cursor, proceduralDensityMapResolution)
                || !ParseNextUInt(cursor, proceduralLayerBlendModeRaw)
                || !ParseNextUInt(cursor, proceduralLayerMaskCount))
            {
                return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
            }

            {
                const unsigned int remainingTokens = CountRemainingTokens(cursor);
                if (remainingTokens >= 1u)
                {
                    float parsedBaseDensity = -1.0f;
                    if (!ParseNextFloat(cursor, parsedBaseDensity))
                    {
                        return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
                    }
                    if (parsedBaseDensity >= 0.0f)
                    {
                        proceduralBaseDensity = parsedBaseDensity;
                    }
                }
                if (remainingTokens >= 2u)
                {
                    unsigned int parsedSpawnMode = 0u;
                    if (!ParseNextUInt(cursor, parsedSpawnMode))
                    {
                        return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
                    }
                    if (parsedSpawnMode <= static_cast<unsigned int>(GrassSpawnMode::AutomaticWithInclusionAndExclusion))
                    {
                        proceduralSpawnModeRaw = parsedSpawnMode;
                    }
                }
            }

            {
                const unsigned int remainingTokens = CountRemainingTokens(cursor);
                if (remainingTokens >= 1u)
                {
                    float parsedBaseDensity = -1.0f;
                    if (!ParseNextFloat(cursor, parsedBaseDensity))
                    {
                        return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
                    }
                    if (parsedBaseDensity >= 0.0f)
                    {
                        proceduralBaseDensity = parsedBaseDensity;
                    }
                }
                if (remainingTokens >= 2u)
                {
                    unsigned int parsedSpawnMode = 0u;
                    if (!ParseNextUInt(cursor, parsedSpawnMode))
                    {
                        return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
                    }
                    if (parsedSpawnMode <= static_cast<unsigned int>(GrassSpawnMode::AutomaticWithInclusionAndExclusion))
                    {
                        proceduralSpawnModeRaw = parsedSpawnMode;
                    }
                }
            }

            if (entityIndex >= records.Size() || !records[entityIndex].hasTerrain)
            {
                return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
            }

            if (proceduralLayerBlendModeRaw > static_cast<unsigned int>(GrassLayerBlendMode::WeightedSum))
            {
                return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
            }

            TerrainFoliageComponent& foliage = records[entityIndex].terrain.foliage;
            if (foliage.foliageTypes.size() <= foliageTypeIndex)
            {
                foliage.foliageTypes.resize(static_cast<usize>(foliageTypeIndex) + 1u);
            }

            FoliageType& type = foliage.foliageTypes[foliageTypeIndex];
            type.proceduralSeed = proceduralSeed;
            type.proceduralCellSize = std::max(proceduralCellSize, 1.0f);
            type.proceduralCullDistance = std::max(proceduralCullDistance, 0.0f);
            type.proceduralPatchScale = std::max(proceduralPatchScale, 0.001f);
            type.proceduralPatchThreshold = std::clamp(proceduralPatchThreshold, 0.0f, 1.0f);
            if (proceduralCandidatesPerAxis > 64u)
            {
                const float legacyCount = static_cast<float>(std::max(proceduralCandidatesPerAxis, 1u));
                proceduralCandidatesPerAxis = static_cast<unsigned int>(std::max(1.0f, std::ceil(std::sqrt(legacyCount))));
            }
            type.proceduralCandidatesPerAxis = std::clamp(proceduralCandidatesPerAxis, 1u, 64u);
            type.proceduralJitterStrength = std::clamp(proceduralJitterStrength, 0.0f, 1.0f);
            type.proceduralDensityMapResolution = std::max(proceduralDensityMapResolution, 1u);
            type.proceduralLayerBlendMode = static_cast<GrassLayerBlendMode>(proceduralLayerBlendModeRaw);
            if (proceduralBaseDensity >= 0.0f)
            {
                type.proceduralBaseDensity = proceduralBaseDensity;
            }
            type.proceduralSpawnMode = static_cast<GrassSpawnMode>(proceduralSpawnModeRaw);
            if (proceduralBaseDensity >= 0.0f)
            {
                type.proceduralBaseDensity = proceduralBaseDensity;
            }
            type.proceduralSpawnMode = static_cast<GrassSpawnMode>(proceduralSpawnModeRaw);
            type.proceduralAllowedTerrainLayers.clear();
            type.proceduralAllowedTerrainLayers.resize(static_cast<usize>(proceduralLayerMaskCount));
            continue;
        }

        if (std::strncmp(line, "TFC ", 4) == 0)
        {
            const char* cursor = line + 4;
            unsigned int entityIndex = 0u;
            unsigned int foliageTypeIndex = 0u;
            unsigned int cellsPerRenderChunk = 4u;
            unsigned int enableChunkFrustumCulling = 1u;
            unsigned int enableChunkLOD = 1u;
            float cellRandomOffsetStrength = 0.5f;
            float cellRotationRangeDegrees = 180.0f;
            unsigned int randomYaw = 1u;
            float densityVariationScale = 0.035f;
            float densityVariationStrength = 0.35f;
            float proceduralSurfaceOffset = 0.0f;
            float proceduralGenerationRadiusExtra = 16.0f;
            float proceduralChunkUnloadHysteresis = 12.0f;
            float proceduralChunkBoundsPadding = 2.0f;
            float proceduralFadeDistance = 24.0f;

            if (!ParseNextUInt(cursor, entityIndex)
                || !ParseNextUInt(cursor, foliageTypeIndex)
                || !ParseNextUInt(cursor, cellsPerRenderChunk)
                || !ParseNextUInt(cursor, enableChunkFrustumCulling)
                || !ParseNextUInt(cursor, enableChunkLOD)
                || !ParseNextFloat(cursor, cellRandomOffsetStrength)
                || !ParseNextFloat(cursor, cellRotationRangeDegrees)
                || !ParseNextUInt(cursor, randomYaw)
                || !ParseNextFloat(cursor, densityVariationScale)
                || !ParseNextFloat(cursor, densityVariationStrength))
            {
                return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
            }

            if (entityIndex >= records.Size() || !records[entityIndex].hasTerrain)
            {
                return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
            }

            TerrainFoliageComponent& foliage = records[entityIndex].terrain.foliage;
            if (foliage.foliageTypes.size() <= foliageTypeIndex)
            {
                foliage.foliageTypes.resize(static_cast<usize>(foliageTypeIndex) + 1u);
            }

            FoliageType& type = foliage.foliageTypes[foliageTypeIndex];
            type.cellsPerRenderChunk = std::max(cellsPerRenderChunk, 1u);
            type.enableChunkFrustumCulling = (enableChunkFrustumCulling != 0u);
            type.enableChunkLOD = (enableChunkLOD != 0u);
            type.cellRandomOffsetStrength = std::clamp(cellRandomOffsetStrength, 0.0f, 2.0f);
            type.cellRotationRangeDegrees = std::clamp(cellRotationRangeDegrees, 0.0f, 360.0f);
            type.randomYaw = (randomYaw != 0u);
            type.densityVariationScale = std::max(densityVariationScale, 0.0f);
            type.densityVariationStrength = std::clamp(densityVariationStrength, 0.0f, 1.0f);
            const char* optionalCursor = cursor;
            if (ParseNextFloat(optionalCursor, proceduralSurfaceOffset))
            {
                cursor = optionalCursor;
                optionalCursor = cursor;
                if (ParseNextFloat(optionalCursor, proceduralGenerationRadiusExtra))
                {
                    cursor = optionalCursor;
                    optionalCursor = cursor;
                    if (ParseNextFloat(optionalCursor, proceduralChunkUnloadHysteresis))
                    {
                        cursor = optionalCursor;
                        optionalCursor = cursor;
                        if (ParseNextFloat(optionalCursor, proceduralChunkBoundsPadding))
                        {
                            cursor = optionalCursor;
                            optionalCursor = cursor;
                            if (ParseNextFloat(optionalCursor, proceduralFadeDistance))
                            {
                                cursor = optionalCursor;
                            }
                        }
                    }
                }
            }
            else
            {
                while (*cursor != '\0' && std::isspace(static_cast<unsigned char>(*cursor)) != 0)
                {
                    ++cursor;
                }
                if (*cursor != '\0')
                {
                    return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
                }
            }
            type.proceduralSurfaceOffset = std::clamp(proceduralSurfaceOffset, 0.0f, 0.05f);
            type.proceduralGenerationRadiusExtra = std::max(proceduralGenerationRadiusExtra, 0.0f);
            type.proceduralChunkUnloadHysteresis = std::max(proceduralChunkUnloadHysteresis, 0.0f);
            type.proceduralChunkBoundsPadding = std::max(proceduralChunkBoundsPadding, 0.0f);
            type.proceduralFadeDistance = std::max(proceduralFadeDistance, 0.0f);
            continue;
        }

        if (std::strncmp(line, "TFG ", 4) == 0)
        {
            const char* cursor = line + 4;
            unsigned int entityIndex = 0u;
            unsigned int foliageTypeIndex = 0u;
            unsigned int maxTotalGpuGrassInstances = 250000u;

            if (!ParseNextUInt(cursor, entityIndex)
                || !ParseNextUInt(cursor, foliageTypeIndex)
                || !ParseNextUInt(cursor, maxTotalGpuGrassInstances))
            {
                return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
            }

            if (entityIndex >= records.Size() || !records[entityIndex].hasTerrain)
            {
                return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
            }

            TerrainFoliageComponent& foliage = records[entityIndex].terrain.foliage;
            if (foliage.foliageTypes.size() <= foliageTypeIndex)
            {
                foliage.foliageTypes.resize(static_cast<usize>(foliageTypeIndex) + 1u);
            }

            foliage.foliageTypes[foliageTypeIndex].maxTotalGpuGrassInstances = std::max(maxTotalGpuGrassInstances, 1u);
            continue;
        }

        if (std::strncmp(line, "TFO ", 4) == 0)
        {
            const char* cursor = line + 4;
            unsigned int entityIndex = 0u;
            unsigned int foliageTypeIndex = 0u;
            unsigned int lodIndex = 0u;
            char lodNameToken[512] = {};
            float startDistance = 0.0f;
            unsigned int candidatesPerAxis = 8u;
            float densityMultiplier = 1.0f;
            float jitterMultiplier = 1.0f;
            unsigned int maxInstancesPerChunk = 4096u;
            unsigned int enabled = 1u;
            float minScale = -1.0f;
            float maxScale = -1.0f;

            if (!ParseNextUInt(cursor, entityIndex)
                || !ParseNextUInt(cursor, foliageTypeIndex)
                || !ParseNextUInt(cursor, lodIndex)
                || !ParseNextToken(cursor, lodNameToken, sizeof(lodNameToken))
                || !ParseNextFloat(cursor, startDistance)
                || !ParseNextUInt(cursor, candidatesPerAxis)
                || !ParseNextFloat(cursor, densityMultiplier)
                || !ParseNextFloat(cursor, jitterMultiplier)
                || !ParseNextUInt(cursor, maxInstancesPerChunk)
                || !ParseNextUInt(cursor, enabled))
            {
                return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
            }

            if (entityIndex >= records.Size() || !records[entityIndex].hasTerrain)
            {
                return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
            }

            TerrainFoliageComponent& foliage = records[entityIndex].terrain.foliage;
            if (foliage.foliageTypes.size() <= foliageTypeIndex)
            {
                foliage.foliageTypes.resize(static_cast<usize>(foliageTypeIndex) + 1u);
            }

            FoliageType& type = foliage.foliageTypes[foliageTypeIndex];
            if (type.lodLevels.size() <= lodIndex)
            {
                type.lodLevels.resize(static_cast<usize>(lodIndex) + 1u);
            }

            ProceduralGrassLODLevel& lod = type.lodLevels[lodIndex];
            const char* optionalCursor = cursor;
            if (ParseNextFloat(optionalCursor, minScale))
            {
                cursor = optionalCursor;
                optionalCursor = cursor;
                if (ParseNextFloat(optionalCursor, maxScale))
                {
                    cursor = optionalCursor;
                }
            }
            lod.name = DecodeAnimatorStringToken(lodNameToken);
            lod.startDistance = std::max(startDistance, 0.0f);
            lod.candidatesPerAxis = std::clamp(candidatesPerAxis, 1u, 64u);
            lod.densityMultiplier = std::max(densityMultiplier, 0.0f);
            lod.jitterMultiplier = std::clamp(jitterMultiplier, 0.0f, 4.0f);
            lod.maxInstancesPerChunk = std::max(maxInstancesPerChunk, 1u);
            lod.enabled = (enabled != 0u);
            lod.minScale = (minScale >= 0.0f) ? std::max(minScale, 0.0f) : std::max(type.maxScale, 0.0f);
            lod.maxScale = (maxScale >= 0.0f) ? std::max(maxScale, lod.minScale) : std::max(type.maxScale, lod.minScale);
            continue;
        }

        if (std::strncmp(line, "TFR ", 4) == 0)
        {
            const char* cursor = line + 4;
            unsigned int entityIndex = 0u;
            unsigned int foliageTypeIndex = 0u;
            unsigned int lodIndex = 0u;
            unsigned long long meshHigh = 0ull;
            unsigned long long meshLow = 0ull;
            unsigned long long materialHigh = 0ull;
            unsigned long long materialLow = 0ull;
            unsigned int materialSlotCount = 0u;

            if (!ParseNextUInt(cursor, entityIndex)
                || !ParseNextUInt(cursor, foliageTypeIndex)
                || !ParseNextUInt(cursor, lodIndex)
                || !ParseNextUInt64(cursor, meshHigh)
                || !ParseNextUInt64(cursor, meshLow)
                || !ParseNextUInt64(cursor, materialHigh)
                || !ParseNextUInt64(cursor, materialLow)
                || !ParseNextUInt(cursor, materialSlotCount))
            {
                return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
            }

            if (entityIndex >= records.Size() || !records[entityIndex].hasTerrain)
            {
                return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
            }

            TerrainFoliageComponent& foliage = records[entityIndex].terrain.foliage;
            if (foliage.foliageTypes.size() <= foliageTypeIndex)
            {
                foliage.foliageTypes.resize(static_cast<usize>(foliageTypeIndex) + 1u);
            }

            FoliageType& type = foliage.foliageTypes[foliageTypeIndex];
            if (type.lodLevels.size() <= lodIndex)
            {
                type.lodLevels.resize(static_cast<usize>(lodIndex) + 1u);
            }

            ProceduralGrassLODLevel& lod = type.lodLevels[lodIndex];
            lod.mesh = Asset::AssetID{ static_cast<u64>(meshHigh), static_cast<u64>(meshLow) };
            lod.material = Asset::AssetID{ static_cast<u64>(materialHigh), static_cast<u64>(materialLow) };
            lod.materialSlots.clear();
            lod.materialSlots.reserve(static_cast<usize>(materialSlotCount));
            for (u32 slotIndex = 0u; slotIndex < materialSlotCount; ++slotIndex)
            {
                unsigned long long slotHigh = 0ull;
                unsigned long long slotLow = 0ull;
                if (!ParseNextUInt64(cursor, slotHigh)
                    || !ParseNextUInt64(cursor, slotLow))
                {
                    return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
                }

                lod.materialSlots.push_back(Asset::AssetID{
                    static_cast<u64>(slotHigh),
                    static_cast<u64>(slotLow)});
            }
            continue;
        }

        if (std::strncmp(line, "TFL ", 4) == 0)
        {
            const char* cursor = line + 4;
            unsigned int entityIndex = 0u;
            unsigned int foliageTypeIndex = 0u;
            unsigned int layerMaskIndex = 0u;
            int layerIndex = -1;
            float minWeight = 0.25f;
            float influence = 1.0f;
            unsigned int mode = static_cast<unsigned int>(GrassLayerMaskMode::Include);

            if (!ParseNextUInt(cursor, entityIndex)
                || !ParseNextUInt(cursor, foliageTypeIndex)
                || !ParseNextUInt(cursor, layerMaskIndex)
                || !ParseNextInt(cursor, layerIndex)
                || !ParseNextFloat(cursor, minWeight)
                || !ParseNextFloat(cursor, influence))
            {
                return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
            }
            const char* optionalCursor = cursor;
            if (ParseNextUInt(optionalCursor, mode))
            {
                cursor = optionalCursor;
            }
            else
            {
                while (*cursor != '\0' && std::isspace(static_cast<unsigned char>(*cursor)) != 0)
                {
                    ++cursor;
                }
                if (*cursor != '\0')
                {
                    return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
                }
            }
            if (mode > static_cast<unsigned int>(GrassLayerMaskMode::Exclude))
            {
                return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
            }

            if (entityIndex >= records.Size() || !records[entityIndex].hasTerrain)
            {
                return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
            }

            TerrainFoliageComponent& foliage = records[entityIndex].terrain.foliage;
            if (foliage.foliageTypes.size() <= foliageTypeIndex)
            {
                foliage.foliageTypes.resize(static_cast<usize>(foliageTypeIndex) + 1u);
            }

            FoliageType& type = foliage.foliageTypes[foliageTypeIndex];
            if (type.proceduralAllowedTerrainLayers.size() <= layerMaskIndex)
            {
                type.proceduralAllowedTerrainLayers.resize(static_cast<usize>(layerMaskIndex) + 1u);
            }

            GrassLayerMask& layerMask = type.proceduralAllowedTerrainLayers[layerMaskIndex];
            layerMask.layerIndex = layerIndex;
            layerMask.minWeight = std::clamp(minWeight, 0.0f, 1.0f);
            layerMask.influence = std::max(influence, 0.0f);
            layerMask.mode = static_cast<GrassLayerMaskMode>(mode);
            continue;
        }

        if (std::strncmp(line, "TFD ", 4) == 0)
        {
            const char* cursor = line + 4;
            unsigned int entityIndex = 0u;
            unsigned int foliageTypeIndex = 0u;
            unsigned int texelStart = 0u;
            unsigned int chunkCount = 0u;

            if (!ParseNextUInt(cursor, entityIndex)
                || !ParseNextUInt(cursor, foliageTypeIndex)
                || !ParseNextUInt(cursor, texelStart)
                || !ParseNextUInt(cursor, chunkCount))
            {
                return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
            }

            if (entityIndex >= records.Size() || !records[entityIndex].hasTerrain)
            {
                return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
            }

            TerrainFoliageComponent& foliage = records[entityIndex].terrain.foliage;
            if (foliage.foliageTypes.size() <= foliageTypeIndex)
            {
                foliage.foliageTypes.resize(static_cast<usize>(foliageTypeIndex) + 1u);
            }

            FoliageType& type = foliage.foliageTypes[foliageTypeIndex];
            const u32 resolution = std::max(type.proceduralDensityMapResolution, 1u);
            const usize texelCount = static_cast<usize>(resolution) * resolution;
            std::vector<float>& densityMap = foliage.proceduralDensityMaps[foliageTypeIndex];
            if (densityMap.size() != texelCount)
            {
                densityMap.assign(texelCount, 0.0f);
            }

            if (static_cast<usize>(texelStart) + static_cast<usize>(chunkCount) > densityMap.size())
            {
                return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
            }

            for (u32 chunkOffset = 0u; chunkOffset < chunkCount; ++chunkOffset)
            {
                unsigned int quantizedValue = 0u;
                if (!ParseNextUInt(cursor, quantizedValue))
                {
                    return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
                }

                densityMap[static_cast<usize>(texelStart + chunkOffset)] =
                    std::clamp(static_cast<f32>(quantizedValue) / 255.0f, 0.0f, 1.0f);
            }
            continue;
        }

        if (std::strncmp(line, "TFI ", 4) == 0)
        {
            const char* cursor = line + 4;
            unsigned int entityIndex = 0u;
            unsigned int instanceIndex = 0u;
            unsigned long long instanceId = 0ull;
            float positionX = 0.0f;
            float positionY = 0.0f;
            float positionZ = 0.0f;
            float rotationX = 0.0f;
            float rotationY = 0.0f;
            float rotationZ = 0.0f;
            float rotationW = 1.0f;
            float scaleX = 1.0f;
            float scaleY = 1.0f;
            float scaleZ = 1.0f;
            float normalX = 0.0f;
            float normalY = 1.0f;
            float normalZ = 0.0f;
            unsigned int foliageTypeIndex = 0u;
            unsigned int sourceSurfaceTypeRaw = 0u;
            int sourceSurfaceSerializedIndex = -1;

            if (!ParseNextUInt(cursor, entityIndex)
                || !ParseNextUInt(cursor, instanceIndex)
                || !ParseNextUInt64(cursor, instanceId)
                || !ParseNextFloat(cursor, positionX)
                || !ParseNextFloat(cursor, positionY)
                || !ParseNextFloat(cursor, positionZ)
                || !ParseNextFloat(cursor, rotationX)
                || !ParseNextFloat(cursor, rotationY)
                || !ParseNextFloat(cursor, rotationZ)
                || !ParseNextFloat(cursor, rotationW)
                || !ParseNextFloat(cursor, scaleX)
                || !ParseNextFloat(cursor, scaleY)
                || !ParseNextFloat(cursor, scaleZ)
                || !ParseNextFloat(cursor, normalX)
                || !ParseNextFloat(cursor, normalY)
                || !ParseNextFloat(cursor, normalZ)
                || !ParseNextUInt(cursor, foliageTypeIndex)
                || !ParseNextUInt(cursor, sourceSurfaceTypeRaw)
                || !ParseNextInt(cursor, sourceSurfaceSerializedIndex))
            {
                return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
            }

            if (entityIndex >= records.Size() || !records[entityIndex].hasTerrain)
            {
                return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
            }

            TerrainFoliageComponent& foliage = records[entityIndex].terrain.foliage;
            if (foliage.instances.size() <= instanceIndex)
            {
                foliage.instances.resize(static_cast<usize>(instanceIndex) + 1u);
            }

            std::vector<i32>& sourceIndices = records[entityIndex].terrainFoliageSourceSurfaceSerializedIndices;
            if (sourceIndices.size() <= instanceIndex)
            {
                sourceIndices.resize(static_cast<usize>(instanceIndex) + 1u, -1);
            }

            FoliageInstance& instance = foliage.instances[instanceIndex];
            instance.id = static_cast<u64>(instanceId);
            instance.position = glm::vec3(positionX, positionY, positionZ);
            instance.rotation = glm::quat(rotationW, rotationX, rotationY, rotationZ);
            instance.scale = glm::vec3(scaleX, scaleY, scaleZ);
            instance.normal = glm::vec3(normalX, normalY, normalZ);
            instance.foliageTypeIndex = foliageTypeIndex;
            instance.sourceSurface = ECS::Entity::Invalid();
            switch (sourceSurfaceTypeRaw)
            {
                case static_cast<unsigned int>(FoliageSurfaceType::Terrain):
                    instance.sourceSurfaceType = FoliageSurfaceType::Terrain;
                    break;
                case static_cast<unsigned int>(FoliageSurfaceType::StaticMesh):
                    instance.sourceSurfaceType = FoliageSurfaceType::StaticMesh;
                    break;
                default:
                    return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
            }

            sourceIndices[instanceIndex] = sourceSurfaceSerializedIndex;
            continue;
        }

        return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
    }

    for (usize i = 0; i < records.Size(); ++i)
    {
        SerializedEntity& rec = records[i];
        RecoverTerrainFromTerrainPatchRecord(rec);

        if (rec.hasTerrain)
        {
            if (!rec.terrain.IsValid()
                || rec.terrainSamplesLoaded != rec.terrain.GetSampleCount())
            {
                return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
            }

            if (rec.terrain.splatMapResolution == 0u)
            {
                return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
            }

            for (u32 layerIndex = 0u; layerIndex < kMaxTerrainPaintLayers; ++layerIndex)
            {
                TerrainMaterialLayer& layer = rec.terrain.paintLayers[layerIndex];
                if (rec.terrain.paintLayerUsed[layerIndex]
                    && layer.type == TerrainLayerType::AutoPlacement
                    && layer.autoPlacement.slots.empty())
                {
                    InitializeDefaultTerrainAutoPlacementLayer(layer);
                }
            }

            EnsureTerrainSplatMaps(rec.terrain);
            NormalizeAllSplatWeights(rec.terrain);
            SelectTerrainPaintLayer(rec.terrain, rec.terrain.selectedPaintLayer);

            for (u32 foliageTypeIdx = 0u; foliageTypeIdx < static_cast<u32>(rec.terrain.foliage.foliageTypes.size()); ++foliageTypeIdx)
            {
                FoliageType& foliageType = rec.terrain.foliage.foliageTypes[foliageTypeIdx];

                if (foliageType.materialSlots.empty() && foliageType.material.IsValid())
                {
                    foliageType.materialSlots.push_back(foliageType.material);
                }

                foliageType.material = !foliageType.materialSlots.empty()
                    ? foliageType.materialSlots[0]
                    : Asset::AssetID::Invalid();

                if (IsProceduralGrassRenderType(foliageType.renderType))
                {
                    const auto densityIt = rec.terrain.foliage.proceduralDensityMaps.find(foliageTypeIdx);
                    if (densityIt == rec.terrain.foliage.proceduralDensityMaps.end())
                    {
                        if (foliageType.renderType == FoliageRenderType::ProceduralGrass)
                        {
                            const u32 res = std::max(foliageType.proceduralDensityMapResolution, 1u);
                            rec.terrain.foliage.proceduralDensityMaps[foliageTypeIdx].assign(
                                static_cast<usize>(res) * res,
                                1.0f);
                        }
                    }
                    else
                    {
                        const u32 res = std::max(foliageType.proceduralDensityMapResolution, 1u);
                        const usize expectedTexelCount = static_cast<usize>(res) * res;
                        if (densityIt->second.size() != expectedTexelCount)
                        {
                            rec.terrain.foliage.proceduralDensityMaps[foliageTypeIdx].resize(
                                expectedTexelCount,
                                0.0f);
                        }
                    }
                }
            }

            if (rec.terrain.foliage.nextInstanceId == 0u)
            {
                rec.terrain.foliage.nextInstanceId = 1u;
            }
            if (rec.terrainFoliageSourceSurfaceSerializedIndices.size()
                < rec.terrain.foliage.instances.size())
            {
                rec.terrainFoliageSourceSurfaceSerializedIndices.resize(
                    rec.terrain.foliage.instances.size(),
                    -1);
            }
            for (const FoliageInstance& instance : rec.terrain.foliage.instances)
            {
                if (instance.id != 0u && rec.terrain.foliage.nextInstanceId <= instance.id)
                {
                    rec.terrain.foliage.nextInstanceId = instance.id + 1u;
                    if (rec.terrain.foliage.nextInstanceId == 0u)
                    {
                        rec.terrain.foliage.nextInstanceId = 1u;
                    }
                }
            }
            rec.terrain.foliage.dirty = true;
            rec.terrain.foliage.dirtyAllBatches = true;
            rec.terrain.foliage.cellsDirty = true;
        }

        if (rec.hasTerrain)
        {
            NormalizeLegacyTerrainTransformScale(rec, rec.terrain);
            EnsureTerrainSerializedMeshInvariant(rec);
        }
    }

    ECS::Registry& registry = world.GetRegistry();
    Array<ECS::Entity> entities(world.GetAllocator());
    entities.Reserve(records.Size());

    for (usize i = 0; i < records.Size(); ++i)
    {
        ECS::Entity entity = registry.CreateEntity();
        entities.PushBack(entity);
    }

    for (usize i = 0; i < records.Size(); ++i)
    {
        const SerializedEntity& rec = records[i];
        ECS::Entity entity = entities[i];

        if (rec.hasTransform)
        {
            TransformComponent transform = rec.transform;
            transform.parent = ECS::Entity::Invalid();
            registry.AddComponent<TransformComponent>(entity, transform);
        }

        if (rec.hasActive)
        {
            registry.AddComponent<ActiveComponent>(entity, rec.active);
        }

        if (rec.hasCamera)
        {
            registry.AddComponent<CameraComponent>(entity, rec.camera);
        }

        if (rec.hasMesh)
        {
            registry.AddComponent<MeshComponent>(entity, rec.mesh);
        }

        if (rec.hasTerrain)
        {
            registry.AddComponent<TerrainComponent>(entity, rec.terrain);
        }

        if (rec.hasSkeletalMesh)
        {
            registry.AddComponent<SkeletalMeshComponent>(entity);
        }

        if (rec.hasSkeletalPose)
        {
            registry.AddComponent<SkeletalPoseComponent>(entity);
        }

        if (rec.hasAnimator)
        {
            AnimatorComponent animator = rec.animator;
            PrepareAnimatorForSerialization(animator);
            registry.AddComponent<AnimatorComponent>(entity, animator);
        }

        if (rec.hasAnimationPlayer)
        {
            AnimationPlayerComponent animationPlayer = rec.animationPlayer;
            animationPlayer.currentClip = nullptr;
            animationPlayer.nextClip = nullptr;
            animationPlayer.selectedClipIndex = std::max(animationPlayer.selectedClipIndex, 0);
            animationPlayer.currentTime = std::max(animationPlayer.currentTime, 0.0f);
            animationPlayer.layerSamples.clear();
            registry.AddComponent<AnimationPlayerComponent>(entity, animationPlayer);
        }

        if (rec.hasDirectionalLight)
        {
            registry.AddComponent<DirectionalLightComponent>(entity, rec.directionalLight);
        }

        if (rec.hasMaterial)
        {
            registry.AddComponent<MaterialComponent>(entity, rec.material);
        }

        if (rec.hasPointLight)
        {
            registry.AddComponent<PointLightComponent>(entity, rec.pointLight);
        }

        if (rec.hasSpotLight)
        {
            registry.AddComponent<SpotLightComponent>(entity, rec.spotLight);
        }

        if (rec.hasSkylight)
        {
            registry.AddComponent<SkylightComponent>(entity, rec.skylight);
        }

        if (rec.hasSkybox)
        {
            registry.AddComponent<SkyboxComponent>(entity, rec.skybox);
        }

        if (rec.hasName)
        {
            registry.AddComponent<NameComponent>(entity, rec.name);
        }

        if (rec.hasRenderSettings)
        {
            registry.AddComponent<RenderSettingsComponent>(entity, rec.renderSettings);
        }

        if (rec.hasPostProcessSettings)
        {
            registry.AddComponent<PostProcessSettingsComponent>(entity, rec.postProcessSettings);
        }

        if (rec.hasCharacterController)
        {
            registry.AddComponent<Gameplay::CharacterControllerComponent>(entity, rec.characterController);
        }

        if (rec.hasOrbitCamera)
        {
            registry.AddComponent<Gameplay::OrbitCameraComponent>(entity, rec.orbitCamera);
        }

        if (rec.hasGameplayTagSet)
        {
            registry.AddComponent<Gameplay::GameplayTagSetComponent>(entity, rec.gameplayTagSet);
        }

        if (rec.hasAbility)
        {
            registry.AddComponent<Gameplay::AbilityComponent>(entity, rec.ability);
        }

        if (rec.hasScript)
        {
            registry.AddComponent<Gameplay::ScriptComponent>(entity, rec.script);
        }

        if (rec.hasVisualScript)
        {
            VisualScriptComponent visualScript = rec.visualScript;
            visualScript.graph = FlowScriptGraph{};
            registry.AddComponent<VisualScriptComponent>(entity, visualScript);
        }

        if (rec.hasCollider)
        {
            registry.AddComponent<Physics::ColliderComponent>(entity, rec.collider);
        }

        if (rec.hasPhysicsBody)
        {
            Physics::PhysicsBodyComponent physicsBody = rec.physicsBody;
            Physics::UpdateInverseMass(physicsBody);
            registry.AddComponent<Physics::PhysicsBodyComponent>(entity, physicsBody);
        }

        if (rec.hasParticleSystem)
        {
            registry.AddComponent<ParticleSystemComponent>(entity, rec.particleSystem);
        }
    }

    for (usize i = 0; i < records.Size(); ++i)
    {
        const SerializedEntity& rec = records[i];
        if (!rec.hasTransform)
        {
            continue;
        }

        if (rec.parentSerializedIndex < 0)
        {
            continue;
        }

        if (static_cast<u32>(rec.parentSerializedIndex) >= entities.Size())
        {
            return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
        }

        TransformComponent& transform = registry.GetComponent<TransformComponent>(entities[i]);
        transform.parent = entities[static_cast<usize>(rec.parentSerializedIndex)];
        transform.dirty = true;
    }

    for (usize i = 0; i < records.Size(); ++i)
    {
        const SerializedEntity& rec = records[i];
        if (!rec.hasOrbitCamera)
        {
            continue;
        }

        Gameplay::OrbitCameraComponent* orbit =
            registry.TryGetComponent<Gameplay::OrbitCameraComponent>(entities[i]);
        if (orbit == nullptr)
        {
            continue;
        }

        orbit->target = ECS::Entity::Invalid();
        if (rec.orbitTargetSerializedIndex < 0)
        {
            continue;
        }

        if (static_cast<u32>(rec.orbitTargetSerializedIndex) >= entities.Size())
        {
            return Result<void, SceneSerializerError>::Err(SceneSerializerError::InvalidFormat);
        }

        orbit->target = entities[static_cast<usize>(rec.orbitTargetSerializedIndex)];
    }

    for (usize i = 0; i < records.Size(); ++i)
    {
        const SerializedEntity& rec = records[i];
        if (!rec.hasTerrain)
        {
            continue;
        }

        TerrainComponent* terrain = registry.TryGetComponent<TerrainComponent>(entities[i]);
        if (terrain == nullptr)
        {
            continue;
        }

        if (rec.terrainFoliageSourceSurfaceSerializedIndices.empty()
            || terrain->foliage.instances.empty())
        {
            terrain->foliage.dirty = true;
            terrain->foliage.dirtyAllBatches = true;
            terrain->foliage.cellsDirty = true;
            continue;
        }

        const usize resolveCount = std::min(
            terrain->foliage.instances.size(),
            rec.terrainFoliageSourceSurfaceSerializedIndices.size());
        for (usize instanceIndex = 0; instanceIndex < resolveCount; ++instanceIndex)
        {
            FoliageInstance& instance = terrain->foliage.instances[instanceIndex];
            instance.sourceSurface = ECS::Entity::Invalid();

            const i32 sourceSerializedIndex = rec.terrainFoliageSourceSurfaceSerializedIndices[instanceIndex];
            if (sourceSerializedIndex < 0
                || static_cast<u32>(sourceSerializedIndex) >= entities.Size())
            {
                continue;
            }

            instance.sourceSurface = entities[static_cast<usize>(sourceSerializedIndex)];
        }

        terrain->foliage.dirty = true;
        terrain->foliage.dirtyAllBatches = true;
        terrain->foliage.cellsDirty = true;
    }

    world.SetName(StringId::FromHash(static_cast<u64>(worldHash)));
    world.SetActive(worldActive != 0);

    return Result<void, SceneSerializerError>::Ok();
}

} // namespace Genesis::Scene
