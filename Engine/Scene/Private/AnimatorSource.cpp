/// @file AnimatorSource.cpp
/// @brief Engine-owned helpers for resolving and writing `.ganimator` source files.

#include <Genesis/Scene/AnimatorSource.h>

#include <Genesis/Asset/AssetDatabase.h>
#include <Genesis/Asset/AssetDescriptor.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>

namespace Genesis::Scene
{

namespace
{

static constexpr const char* kGanimatorHeaderPrefix = "GENESIS_GANIMATOR";
static constexpr u32 kGanimatorVersionLegacy = 1u;
static constexpr u32 kGanimatorVersionNodeGraph = 3u;
static constexpr u32 kGanimatorVersionStateMotionGraphs = 4u;
static constexpr u32 kGanimatorVersionStateGraphMachinePayloads = 5u;
static constexpr u32 kGanimatorVersionStateGraphOutputPoseSeedDefaults = 6u;
static constexpr u32 kGanimatorVersionBlend1DFadeDuration = 7u;
static constexpr i32 kOutputPoseStateIndex = -2;

[[nodiscard]] bool IsAbsolutePath(const char* path)
{
    if (path == nullptr || path[0] == '\0')
    {
        return false;
    }

    if (path[0] == '/' || path[0] == '\\')
    {
        return true;
    }

    return (((path[0] >= 'A' && path[0] <= 'Z') || (path[0] >= 'a' && path[0] <= 'z'))
        && path[1] == ':');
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
    animator.stateGraphRuntimeInstances.clear();
    animator.runtimeEvaluationGeneration = 0ull;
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

[[nodiscard]] usize ComputeAnimatorAuthoringScore(const AnimatorComponent& animator)
{
    usize score = 0u;

    score += animator.parameters.size() * 13u;
    score += animator.layers.size() * 11u;

    score += animator.stateMachine.states.size() * 17u;
    score += animator.stateMachine.transitions.size() * 7u;
    for (const AnimatorState& state : animator.stateMachine.states)
    {
        if (state.motionGraphId.IsValid())
        {
            score += 19u;
        }

        if (state.blendTree.clipAssetId.IsValid() || state.blendTree.clipIndex >= 0)
        {
            score += 5u;
        }

        score += state.blendTree.points1D.size() * 3u;
        score += state.blendTree.points2D.size() * 5u;
    }

    score += animator.graphAsset.graphAsset.graphs.size() * 23u;
    score += animator.graphAsset.stateGraphNodes.size() * 29u;
    score += animator.graphAsset.poseSourceNodes.size() * 17u;
    score += animator.graphAsset.outputPoseNodes.size() * 5u;

    for (const StateGraphNode& stateGraphNode : animator.graphAsset.stateGraphNodes)
    {
        score += stateGraphNode.stateMachine.states.size() * 19u;
        score += stateGraphNode.stateMachine.transitions.size() * 7u;
        for (const AnimatorState& state : stateGraphNode.stateMachine.states)
        {
            if (state.motionGraphId.IsValid())
            {
                score += 23u;
            }

            if (state.blendTree.clipAssetId.IsValid() || state.blendTree.clipIndex >= 0)
            {
                score += 5u;
            }

            score += state.blendTree.points1D.size() * 3u;
            score += state.blendTree.points2D.size() * 5u;
        }
    }

    for (const PoseSourceNode& poseSourceNode : animator.graphAsset.poseSourceNodes)
    {
        if (poseSourceNode.blendTree.clipAssetId.IsValid() || poseSourceNode.blendTree.clipIndex >= 0)
        {
            score += 11u;
        }

        score += poseSourceNode.blendTree.points1D.size() * 3u;
        score += poseSourceNode.blendTree.points2D.size() * 5u;
    }

    return score;
}

[[nodiscard]] bool IsRiskyAuthoringRegression(const AnimatorComponent& existingAnimator,
                                              const AnimatorComponent& candidateAnimator)
{
    const usize existingScore = ComputeAnimatorAuthoringScore(existingAnimator);
    const usize candidateScore = ComputeAnimatorAuthoringScore(candidateAnimator);

    if (existingScore == 0u)
    {
        return false;
    }

    if (candidateScore == 0u)
    {
        return true;
    }

    if (!existingAnimator.graphAsset.stateGraphNodes.empty()
        && candidateAnimator.graphAsset.stateGraphNodes.empty())
    {
        return true;
    }

    if (!existingAnimator.graphAsset.poseSourceNodes.empty()
        && candidateAnimator.graphAsset.poseSourceNodes.empty())
    {
        return true;
    }

    if (!existingAnimator.stateMachine.states.empty()
        && candidateAnimator.stateMachine.states.empty())
    {
        return true;
    }

    // Keep an explicit regression floor so accidental writer bugs cannot silently flatten complex controllers.
    return (candidateScore * 3u) < existingScore;
}

[[nodiscard]] bool CopyFileBytes(const char* sourcePath, const char* destinationPath)
{
    if (sourcePath == nullptr || destinationPath == nullptr)
    {
        return false;
    }

    std::FILE* sourceFile = nullptr;
    fopen_s(&sourceFile, sourcePath, "rb");
    if (sourceFile == nullptr)
    {
        return false;
    }

    std::FILE* destinationFile = nullptr;
    fopen_s(&destinationFile, destinationPath, "wb");
    if (destinationFile == nullptr)
    {
        std::fclose(sourceFile);
        return false;
    }

    char buffer[8192] = {};
    bool copied = true;
    while (copied)
    {
        const usize readCount = std::fread(buffer, 1u, sizeof(buffer), sourceFile);
        if (readCount > 0u)
        {
            if (std::fwrite(buffer, 1u, readCount, destinationFile) != readCount)
            {
                copied = false;
                break;
            }
        }

        if (readCount < sizeof(buffer))
        {
            if (std::ferror(sourceFile) != 0)
            {
                copied = false;
            }
            break;
        }
    }

    std::fclose(sourceFile);
    if (std::fclose(destinationFile) != 0)
    {
        copied = false;
    }

    if (!copied)
    {
        std::remove(destinationPath);
    }

    return copied;
}

[[nodiscard]] bool WriteGanimatorFile(const char* path,
                                      const char* graphLine,
                                      const char* nodeGraphLine)
{
    if (path == nullptr || path[0] == '\0' || graphLine == nullptr || nodeGraphLine == nullptr)
    {
        return false;
    }

    std::FILE* file = nullptr;
    fopen_s(&file, path, "wb");
    if (file == nullptr)
    {
        return false;
    }

    const int headerResult = std::fprintf(file, "%s %u\n", kGanimatorHeaderPrefix, kGanimatorVersionBlend1DFadeDuration);
    const int graphResult = std::fprintf(file, "%s\n", graphLine);
    const int nodeGraphResult = std::fprintf(file, "%s\n", nodeGraphLine);
    const int closeResult = std::fclose(file);

    return headerResult >= 0
        && graphResult >= 0
        && nodeGraphResult >= 0
        && closeResult == 0;
}

[[nodiscard]] bool HasStateOutputPoseLink(const AnimatorStateMachine& stateMachine, i32 stateIndex)
{
    for (const AnimatorTransition& transition : stateMachine.transitions)
    {
        if (transition.fromStateIndex == stateIndex
            && transition.toStateIndex == kOutputPoseStateIndex)
        {
            return true;
        }
    }

    return false;
}

[[nodiscard]] bool StateHasAuthoredMotion(const AnimatorState& state)
{
    if (state.motionGraphId.IsValid())
    {
        return true;
    }

    const AnimatorBlendTree& tree = state.blendTree;
    return tree.clipAssetId.IsValid()
        || tree.clipIndex >= 0
        || !tree.points1D.empty()
        || !tree.points2D.empty();
}

void AddStateOutputPoseLink(AnimatorStateMachine& stateMachine, i32 stateIndex)
{
    if (stateIndex < 0
        || static_cast<usize>(stateIndex) >= stateMachine.states.size()
        || HasStateOutputPoseLink(stateMachine, stateIndex))
    {
        return;
    }

    AnimatorTransition outputLink{};
    outputLink.fromStateIndex = stateIndex;
    outputLink.toStateIndex = kOutputPoseStateIndex;
    outputLink.duration = 0.0f;
    outputLink.hasExitTime = false;
    outputLink.exitTime = 0.0f;
    outputLink.canInterrupt = false;
    stateMachine.transitions.push_back(static_cast<AnimatorTransition&&>(outputLink));
}

void RepairLegacyStateGraphOutputPoseLinks(AnimationGraphAsset& graphAsset, u32 formatVersion)
{
    if (formatVersion > kGanimatorVersionStateGraphMachinePayloads)
    {
        return;
    }

    for (StateGraphNode& stateGraphNode : graphAsset.stateGraphNodes)
    {
        AnimatorStateMachine& stateMachine = stateGraphNode.stateMachine;
        for (i32 stateIndex = 0; stateIndex < static_cast<i32>(stateMachine.states.size()); ++stateIndex)
        {
            if (!StateHasAuthoredMotion(stateMachine.states[static_cast<usize>(stateIndex)]))
            {
                continue;
            }

            AddStateOutputPoseLink(stateMachine, stateIndex);
        }
    }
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

[[nodiscard]] bool ParseNextAssetId(const char*& cursor, Asset::AssetID& outAssetId)
{
    unsigned long long high = 0ull;
    unsigned long long low = 0ull;
    if (!ParseNextUInt64(cursor, high) || !ParseNextUInt64(cursor, low))
    {
        return false;
    }

    outAssetId = Asset::AssetID{
        static_cast<u64>(high),
        static_cast<u64>(low)};
    return true;
}

void AppendAssetIdToken(char* line, usize lineSize, Asset::AssetID assetId)
{
    const usize valueStart = std::strlen(line);
    std::snprintf(
        line + valueStart,
        lineSize - valueStart,
        " %llu %llu",
        static_cast<unsigned long long>(assetId.high),
        static_cast<unsigned long long>(assetId.low));
}

[[nodiscard]] bool ParseAnimatorStateToken(const char*& cursor,
                                           u32 formatVersion,
                                           AnimatorState& outState)
{
    char stateNameToken[512] = {};
    Asset::AssetID motionGraphId = Asset::AssetID::Invalid();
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

    if (!ParseNextToken(cursor, stateNameToken, sizeof(stateNameToken))
        || (formatVersion >= kGanimatorVersionStateMotionGraphs && !ParseNextAssetId(cursor, motionGraphId))
        || !ParseNextFloat(cursor, speedMultiplier)
        || !ParseNextUInt(cursor, loop)
        || !ParseNextUInt(cursor, treeTypeRaw)
        || !ParseNextInt(cursor, clipIndex)
        || !ParseNextUInt64(cursor, clipAssetIdHigh)
        || !ParseNextUInt64(cursor, clipAssetIdLow)
        || !ParseNextToken(cursor, parameterXToken, sizeof(parameterXToken))
        || !ParseNextToken(cursor, parameterYToken, sizeof(parameterYToken))
        || (formatVersion >= kGanimatorVersionBlend1DFadeDuration && !ParseNextFloat(cursor, blendFadeDuration))
        || !ParseNextUInt(cursor, points1DCount))
    {
        return false;
    }

    AnimatorState state{};
    state.name = DecodeAnimatorStringToken(stateNameToken);
    state.motionGraphId = motionGraphId;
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
        if (!ParseNextFloat(cursor, point.threshold)
            || !ParseNextInt(cursor, pointClipIndex)
            || !ParseNextUInt64(cursor, pointAssetIdHigh)
            || !ParseNextUInt64(cursor, pointAssetIdLow))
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
        if (!ParseNextFloat(cursor, point.position.x)
            || !ParseNextFloat(cursor, point.position.y)
            || !ParseNextInt(cursor, pointClipIndex)
            || !ParseNextUInt64(cursor, pointAssetIdHigh)
            || !ParseNextUInt64(cursor, pointAssetIdLow))
        {
            return false;
        }

        point.clipIndex = pointClipIndex;
        point.animationAssetId = Asset::AssetID{
            static_cast<u64>(pointAssetIdHigh),
            static_cast<u64>(pointAssetIdLow)};
        state.blendTree.points2D.push_back(point);
    }

    outState = static_cast<AnimatorState&&>(state);
    return true;
}

void AppendAnimatorStateToken(char* line, usize lineSize, const AnimatorState& state)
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
        " %s",
        stateNameToken);
    AppendAssetIdToken(line, lineSize, state.motionGraphId);

    const usize stateDataStart = std::strlen(line);
    std::snprintf(
        line + stateDataStart,
        lineSize - stateDataStart,
        " %.9g %u %u %d %llu %llu %s %s %.9g %u",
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

[[nodiscard]] bool ParseAnimatorTransitionToken(const char*& cursor, AnimatorTransition& outTransition)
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

    outTransition = static_cast<AnimatorTransition&&>(transition);
    return true;
}

void AppendAnimatorTransitionToken(char* line, usize lineSize, const AnimatorTransition& transition)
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

[[nodiscard]] bool ParseAnimatorStateMachineContents(const char*& cursor,
                                                     u32 formatVersion,
                                                     AnimatorStateMachine& outStateMachine)
{
    unsigned int stateCount = 0u;
    if (!ParseNextUInt(cursor, stateCount))
    {
        return false;
    }

    for (u32 stateIndex = 0u; stateIndex < static_cast<u32>(stateCount); ++stateIndex)
    {
        AnimatorState state{};
        if (!ParseAnimatorStateToken(cursor, formatVersion, state))
        {
            return false;
        }

        outStateMachine.states.push_back(static_cast<AnimatorState&&>(state));
    }

    unsigned int transitionCount = 0u;
    if (!ParseNextUInt(cursor, transitionCount))
    {
        return false;
    }

    for (u32 transitionIndex = 0u; transitionIndex < static_cast<u32>(transitionCount); ++transitionIndex)
    {
        AnimatorTransition transition{};
        if (!ParseAnimatorTransitionToken(cursor, transition))
        {
            return false;
        }

        outStateMachine.transitions.push_back(static_cast<AnimatorTransition&&>(transition));
    }

    if (outStateMachine.states.empty())
    {
        outStateMachine.defaultStateIndex = 0;
    }
    else
    {
        outStateMachine.defaultStateIndex = std::clamp(
            outStateMachine.defaultStateIndex,
            0,
            static_cast<int>(outStateMachine.states.size()) - 1);
    }

    return true;
}

void AppendAnimatorStateMachineContents(char* line,
                                        usize lineSize,
                                        const AnimatorStateMachine& stateMachine)
{
    const usize stateCountStart = std::strlen(line);
    std::snprintf(
        line + stateCountStart,
        lineSize - stateCountStart,
        " %u",
        static_cast<u32>(stateMachine.states.size()));

    for (const AnimatorState& state : stateMachine.states)
    {
        AppendAnimatorStateToken(line, lineSize, state);
    }

    const usize transitionCountStart = std::strlen(line);
    std::snprintf(
        line + transitionCountStart,
        lineSize - transitionCountStart,
        " %u",
        static_cast<u32>(stateMachine.transitions.size()));

    for (const AnimatorTransition& transition : stateMachine.transitions)
    {
        AppendAnimatorTransitionToken(line, lineSize, transition);
    }
}

[[nodiscard]] bool ParseAnimatorStateMachinePayload(const char*& cursor,
                                                    u32 formatVersion,
                                                    AnimatorStateMachine& outStateMachine)
{
    int defaultStateIndex = 0;
    if (!ParseNextInt(cursor, defaultStateIndex))
    {
        return false;
    }

    outStateMachine.defaultStateIndex = defaultStateIndex;
    return ParseAnimatorStateMachineContents(cursor, formatVersion, outStateMachine);
}

void AppendAnimatorStateMachinePayload(char* line,
                                       usize lineSize,
                                       const AnimatorStateMachine& stateMachine)
{
    const usize payloadStart = std::strlen(line);
    std::snprintf(
        line + payloadStart,
        lineSize - payloadStart,
        " %d",
        stateMachine.defaultStateIndex);
    AppendAnimatorStateMachineContents(line, lineSize, stateMachine);
}

[[nodiscard]] bool IsGraphDefaultSeedOnly(const AnimatorComponent& animator)
{
    const NodeGraph* rootGraph = animator.graphAsset.graphAsset.GetRootGraph();
    if (rootGraph == nullptr)
    {
        return true;
    }

    if (animator.graphAsset.graphAsset.graphs.size() != 1u)
    {
        return false;
    }

    if (!rootGraph->links.empty())
    {
        return false;
    }

    if (rootGraph->nodes.size() != 1u)
    {
        return false;
    }

    const GraphNode& node = rootGraph->nodes[0];
    return node.type == OutputPoseNode::kTypeName;
}

void RebuildAnimationGraphNodeCaches(AnimationGraphAsset& graphAsset)
{
    const std::vector<StateGraphNode> previousStateGraphNodes = graphAsset.stateGraphNodes;
    const std::vector<PoseSourceNode> previousPoseSourceNodes = graphAsset.poseSourceNodes;

    graphAsset.outputPoseNodes.clear();
    graphAsset.poseSourceNodes.clear();
    graphAsset.stateGraphNodes.clear();

    for (const NodeGraph& graph : graphAsset.graphAsset.graphs)
    {
        for (const GraphNode& node : graph.nodes)
        {
            if (node.type == OutputPoseNode::kTypeName)
            {
                OutputPoseNode output{};
                output.nodeId = node.id;
                for (const GraphPin& pin : node.inputs)
                {
                    if (pin.direction == PinDirection::Input && pin.type == PinType::Pose)
                    {
                        output.poseInputPinId = pin.id;
                        break;
                    }
                }

                if (!output.poseInputPinId.IsValid())
                {
                    output.poseInputPinId = GenerateGraphId();
                }

                graphAsset.outputPoseNodes.push_back(static_cast<OutputPoseNode&&>(output));
                continue;
            }

            if (node.type == StateGraphNode::kTypeName)
            {
                StateGraphNode stateGraph{};
                stateGraph.nodeId = node.id;
                stateGraph.subGraphId = node.subGraphId;
                stateGraph.name = node.name;
                if (stateGraph.name.empty() && stateGraph.subGraphId.IsValid())
                {
                    if (const NodeGraph* subGraph = graphAsset.graphAsset.FindGraph(stateGraph.subGraphId))
                    {
                        stateGraph.name = subGraph->name;
                    }
                }
                if (stateGraph.name.empty())
                {
                    stateGraph.name = "State Graph";
                }
                for (const GraphPin& pin : node.outputs)
                {
                    if (pin.direction == PinDirection::Output && pin.type == PinType::Pose)
                    {
                        stateGraph.poseOutputPinId = pin.id;
                        break;
                    }
                }

                if (!stateGraph.poseOutputPinId.IsValid())
                {
                    stateGraph.poseOutputPinId = GenerateGraphId();
                }

                for (const StateGraphNode& previousStateGraph : previousStateGraphNodes)
                {
                    if (previousStateGraph.nodeId == node.id)
                    {
                        stateGraph.stateMachine = previousStateGraph.stateMachine;
                        break;
                    }
                }

                graphAsset.stateGraphNodes.push_back(static_cast<StateGraphNode&&>(stateGraph));
                continue;
            }

            if (IsPoseSourceNodeType(node.type))
            {
                PoseSourceNode poseSource{};
                poseSource.nodeId = node.id;
                poseSource.name = node.name;
                poseSource.blendTree.type = PoseSourceBlendTreeTypeFromNodeType(node.type);
                for (const PoseSourceNode& previousPoseSource : previousPoseSourceNodes)
                {
                    if (previousPoseSource.nodeId == node.id)
                    {
                        poseSource.blendTree = previousPoseSource.blendTree;
                        break;
                    }
                }
                poseSource.blendTree.type = PoseSourceBlendTreeTypeFromNodeType(node.type);
                if (poseSource.name.empty())
                {
                    poseSource.name = "State";
                }

                for (const GraphPin& pin : node.outputs)
                {
                    if (pin.direction == PinDirection::Output && pin.type == PinType::Pose)
                    {
                        poseSource.poseOutputPinId = pin.id;
                        break;
                    }
                }

                if (!poseSource.poseOutputPinId.IsValid())
                {
                    poseSource.poseOutputPinId = GenerateGraphId();
                }

                graphAsset.poseSourceNodes.push_back(static_cast<PoseSourceNode&&>(poseSource));
            }
        }
    }
}

void EnsureAnimatorGraphAssetDefaults(AnimatorComponent& animator)
{
    if (animator.graphAsset.graphAsset.GetRootGraph() == nullptr)
    {
        animator.graphAsset = CreateDefaultAnimationGraphAsset();
    }

    RebuildAnimationGraphNodeCaches(animator.graphAsset);
    if (animator.graphAsset.outputPoseNodes.empty())
    {
        animator.graphAsset = CreateDefaultAnimationGraphAsset();
    }

    if (!animator.graphAsset.stateGraphNodes.empty())
    {
        return;
    }

    if (animator.stateMachine.states.empty() && animator.stateMachine.transitions.empty())
    {
        return;
    }

    NodeGraph* rootGraph = animator.graphAsset.graphAsset.GetRootGraph();
    if (rootGraph == nullptr)
    {
        return;
    }

    StateGraphNode stateGraphNode{};
    stateGraphNode.nodeId = GenerateGraphId();
    stateGraphNode.poseOutputPinId = GenerateGraphId();
    stateGraphNode.subGraphId = GenerateGraphId();
    stateGraphNode.name = "State Graph";
    stateGraphNode.stateMachine = animator.stateMachine;

    GraphNode graphNode = BuildStateGraphGraphNode(stateGraphNode);
    if (!animator.graphAsset.outputPoseNodes.empty())
    {
        if (const GraphNode* outputNode = rootGraph->FindNode(animator.graphAsset.outputPoseNodes[0].nodeId))
        {
            graphNode.position = Vec2(outputNode->position.x - 280.0f, outputNode->position.y);
        }
    }

    rootGraph->nodes.push_back(static_cast<GraphNode&&>(graphNode));
    const bool linkAdded = rootGraph->AddLink(stateGraphNode.poseOutputPinId,
                                              animator.graphAsset.outputPoseNodes[0].poseInputPinId);
    (void)linkAdded;

    NodeGraph subGraph{};
    subGraph.id = stateGraphNode.subGraphId;
    subGraph.name = stateGraphNode.name;
    animator.graphAsset.graphAsset.graphs.push_back(static_cast<NodeGraph&&>(subGraph));

    animator.graphAsset.stateGraphNodes.push_back(static_cast<StateGraphNode&&>(stateGraphNode));
}

void SyncStateGraphNodeLegacyMachine(AnimatorComponent& animator)
{
    if (animator.graphAsset.stateGraphNodes.empty())
    {
        return;
    }

    StateGraphNode& firstNode = animator.graphAsset.stateGraphNodes[0];
    const bool firstNodeHasMachine = !firstNode.stateMachine.states.empty()
        || !firstNode.stateMachine.transitions.empty();
    const bool legacyHasMachine = !animator.stateMachine.states.empty()
        || !animator.stateMachine.transitions.empty();

    if (firstNodeHasMachine)
    {
        animator.stateMachine = firstNode.stateMachine;
        return;
    }

    if (legacyHasMachine)
    {
        firstNode.stateMachine = animator.stateMachine;
    }
}

[[nodiscard]] bool ParseNodeGraphToken(const char* tokenStart,
                                       AnimationGraphAsset& outGraphAsset,
                                       u32 formatVersion,
                                       int& outCharsConsumed)
{
    outCharsConsumed = 0;
    if (tokenStart == nullptr)
    {
        return false;
    }

    int headerChars = 0;
    unsigned long long rootHigh = 0ull;
    unsigned long long rootLow = 0ull;
    unsigned int graphCount = 0u;
    if (std::sscanf(tokenStart, "NG %llu %llu %u%n", &rootHigh, &rootLow, &graphCount, &headerChars) != 3
        || headerChars <= 0)
    {
        return false;
    }

    const char* cursor = tokenStart + static_cast<usize>(headerChars);
    AnimationGraphAsset parsedAsset{};
    parsedAsset.graphAsset.graphs.clear();
    parsedAsset.graphAsset.rootGraphId = Asset::AssetID{
        static_cast<u64>(rootHigh),
        static_cast<u64>(rootLow)};

    for (u32 graphIndex = 0u; graphIndex < graphCount; ++graphIndex)
    {
        NodeGraph graph{};
        char graphNameToken[512] = {};
        unsigned int nodeCount = 0u;
        unsigned int linkCount = 0u;
        if (!ParseNextAssetId(cursor, graph.id)
            || !ParseNextToken(cursor, graphNameToken, sizeof(graphNameToken))
            || !ParseNextUInt(cursor, nodeCount)
            || !ParseNextUInt(cursor, linkCount))
        {
            return false;
        }

        graph.name = DecodeAnimatorStringToken(graphNameToken);

        for (u32 nodeIndex = 0u; nodeIndex < nodeCount; ++nodeIndex)
        {
            GraphNode node{};
            char nodeTypeToken[512] = {};
            char nodeNameToken[512] = {};
            unsigned int deletable = 1u;
            unsigned int inputCount = 0u;
            unsigned int outputCount = 0u;
            if (!ParseNextAssetId(cursor, node.id)
                || !ParseNextToken(cursor, nodeTypeToken, sizeof(nodeTypeToken))
                || !ParseNextToken(cursor, nodeNameToken, sizeof(nodeNameToken))
                || !ParseNextUInt(cursor, deletable)
                || !ParseNextAssetId(cursor, node.subGraphId))
            {
                return false;
            }

            node.type = DecodeAnimatorStringToken(nodeTypeToken);
            node.name = DecodeAnimatorStringToken(nodeNameToken);
            node.deletable = (deletable != 0u);

            if (formatVersion >= kGanimatorVersionNodeGraph)
            {
                if (!ParseNextFloat(cursor, node.position.x)
                    || !ParseNextFloat(cursor, node.position.y)
                    || !ParseNextFloat(cursor, node.size.x)
                    || !ParseNextFloat(cursor, node.size.y)
                    || !ParseNextUInt(cursor, inputCount)
                    || !ParseNextUInt(cursor, outputCount))
                {
                    return false;
                }
            }
            else
            {
                if (!ParseNextUInt(cursor, inputCount)
                    || !ParseNextUInt(cursor, outputCount))
                {
                    return false;
                }

                node.size = Vec2(220.0f, 94.0f);
                if (node.type == OutputPoseNode::kTypeName)
                {
                    node.position = Vec2(640.0f, 180.0f);
                }
                else if (node.type == StateGraphNode::kTypeName)
                {
                    node.position = Vec2(300.0f + (static_cast<float>(nodeIndex) * 24.0f), 180.0f);
                }
                else
                {
                    node.position = Vec2(120.0f + (static_cast<float>(nodeIndex) * 260.0f), 180.0f);
                }
            }
            if (node.size.x <= 1.0f || node.size.y <= 1.0f)
            {
                node.size = Vec2(220.0f, 94.0f);
            }

            for (u32 inputIndex = 0u; inputIndex < inputCount; ++inputIndex)
            {
                GraphPin pin{};
                char pinNameToken[512] = {};
                unsigned int direction = 0u;
                unsigned int type = 0u;
                if (!ParseNextAssetId(cursor, pin.id)
                    || !ParseNextToken(cursor, pinNameToken, sizeof(pinNameToken))
                    || !ParseNextUInt(cursor, direction)
                    || !ParseNextUInt(cursor, type))
                {
                    return false;
                }

                pin.name = DecodeAnimatorStringToken(pinNameToken);
                pin.direction = static_cast<PinDirection>(std::min(direction, static_cast<unsigned int>(PinDirection::Output)));
                pin.type = static_cast<PinType>(std::min(type, static_cast<unsigned int>(PinType::Trigger)));
                pin.nodeId = node.id;
                node.inputs.push_back(static_cast<GraphPin&&>(pin));
            }

            for (u32 outputIndex = 0u; outputIndex < outputCount; ++outputIndex)
            {
                GraphPin pin{};
                char pinNameToken[512] = {};
                unsigned int direction = 0u;
                unsigned int type = 0u;
                if (!ParseNextAssetId(cursor, pin.id)
                    || !ParseNextToken(cursor, pinNameToken, sizeof(pinNameToken))
                    || !ParseNextUInt(cursor, direction)
                    || !ParseNextUInt(cursor, type))
                {
                    return false;
                }

                pin.name = DecodeAnimatorStringToken(pinNameToken);
                pin.direction = static_cast<PinDirection>(std::min(direction, static_cast<unsigned int>(PinDirection::Output)));
                pin.type = static_cast<PinType>(std::min(type, static_cast<unsigned int>(PinType::Trigger)));
                pin.nodeId = node.id;
                node.outputs.push_back(static_cast<GraphPin&&>(pin));
            }

            if (formatVersion >= kGanimatorVersionStateGraphMachinePayloads
                && node.type == StateGraphNode::kTypeName)
            {
                StateGraphNode stateGraph{};
                stateGraph.nodeId = node.id;
                stateGraph.subGraphId = node.subGraphId;
                stateGraph.name = node.name;
                if (!node.outputs.empty())
                {
                    stateGraph.poseOutputPinId = node.outputs[0].id;
                }

                if (!ParseAnimatorStateMachinePayload(cursor, formatVersion, stateGraph.stateMachine))
                {
                    return false;
                }

                parsedAsset.stateGraphNodes.push_back(static_cast<StateGraphNode&&>(stateGraph));
            }

            if (formatVersion >= kGanimatorVersionStateMotionGraphs && IsPoseSourceNodeType(node.type))
            {
                PoseSourceNode poseSource{};
                poseSource.nodeId = node.id;
                poseSource.name = node.name;
                poseSource.blendTree.type = PoseSourceBlendTreeTypeFromNodeType(node.type);
                if (!node.outputs.empty())
                {
                    poseSource.poseOutputPinId = node.outputs[0].id;
                }

                int clipIndex = -1;
                unsigned long long clipAssetIdHigh = 0ull;
                unsigned long long clipAssetIdLow = 0ull;
                char parameterXToken[512] = {};
                char parameterYToken[512] = {};
                float blendFadeDuration = 0.15f;
                unsigned int points1DCount = 0u;
                if (!ParseNextInt(cursor, clipIndex)
                    || !ParseNextUInt64(cursor, clipAssetIdHigh)
                    || !ParseNextUInt64(cursor, clipAssetIdLow)
                    || !ParseNextToken(cursor, parameterXToken, sizeof(parameterXToken))
                    || !ParseNextToken(cursor, parameterYToken, sizeof(parameterYToken))
                    || (formatVersion >= kGanimatorVersionBlend1DFadeDuration && !ParseNextFloat(cursor, blendFadeDuration))
                    || !ParseNextUInt(cursor, points1DCount))
                {
                    return false;
                }

                poseSource.blendTree.clipIndex = clipIndex;
                poseSource.blendTree.clipAssetId = Asset::AssetID{
                    static_cast<u64>(clipAssetIdHigh),
                    static_cast<u64>(clipAssetIdLow)};
                poseSource.blendTree.parameterX = DecodeAnimatorStringToken(parameterXToken);
                poseSource.blendTree.parameterY = DecodeAnimatorStringToken(parameterYToken);
                poseSource.blendTree.blendFadeDuration = std::max(blendFadeDuration, 0.0f);

                for (u32 pointIndex = 0u; pointIndex < points1DCount; ++pointIndex)
                {
                    AnimatorBlendTree1DPoint point{};
                    int pointClipIndex = -1;
                    unsigned long long pointAssetIdHigh = 0ull;
                    unsigned long long pointAssetIdLow = 0ull;
                    if (!ParseNextFloat(cursor, point.threshold)
                        || !ParseNextInt(cursor, pointClipIndex)
                        || !ParseNextUInt64(cursor, pointAssetIdHigh)
                        || !ParseNextUInt64(cursor, pointAssetIdLow))
                    {
                        return false;
                    }

                    point.clipIndex = pointClipIndex;
                    point.animationAssetId = Asset::AssetID{
                        static_cast<u64>(pointAssetIdHigh),
                        static_cast<u64>(pointAssetIdLow)};
                    poseSource.blendTree.points1D.push_back(point);
                }

                unsigned int points2DCount = 0u;
                if (!ParseNextUInt(cursor, points2DCount))
                {
                    return false;
                }

                for (u32 pointIndex = 0u; pointIndex < points2DCount; ++pointIndex)
                {
                    AnimatorBlendTree2DPoint point{};
                    int pointClipIndex = -1;
                    unsigned long long pointAssetIdHigh = 0ull;
                    unsigned long long pointAssetIdLow = 0ull;
                    if (!ParseNextFloat(cursor, point.position.x)
                        || !ParseNextFloat(cursor, point.position.y)
                        || !ParseNextInt(cursor, pointClipIndex)
                        || !ParseNextUInt64(cursor, pointAssetIdHigh)
                        || !ParseNextUInt64(cursor, pointAssetIdLow))
                    {
                        return false;
                    }

                    point.clipIndex = pointClipIndex;
                    point.animationAssetId = Asset::AssetID{
                        static_cast<u64>(pointAssetIdHigh),
                        static_cast<u64>(pointAssetIdLow)};
                    poseSource.blendTree.points2D.push_back(point);
                }

                parsedAsset.poseSourceNodes.push_back(static_cast<PoseSourceNode&&>(poseSource));
            }

            graph.nodes.push_back(static_cast<GraphNode&&>(node));
        }

        for (u32 linkIndex = 0u; linkIndex < linkCount; ++linkIndex)
        {
            GraphLink link{};
            if (!ParseNextAssetId(cursor, link.id)
                || !ParseNextAssetId(cursor, link.outputPinId)
                || !ParseNextAssetId(cursor, link.inputPinId))
            {
                return false;
            }

            graph.links.push_back(static_cast<GraphLink&&>(link));
        }

        parsedAsset.graphAsset.graphs.push_back(static_cast<NodeGraph&&>(graph));
    }

    if (!parsedAsset.graphAsset.rootGraphId.IsValid() && !parsedAsset.graphAsset.graphs.empty())
    {
        parsedAsset.graphAsset.rootGraphId = parsedAsset.graphAsset.graphs[0].id;
    }

    RebuildAnimationGraphNodeCaches(parsedAsset);
    outGraphAsset = static_cast<AnimationGraphAsset&&>(parsedAsset);
    outCharsConsumed = static_cast<int>(cursor - tokenStart);
    return true;
}

void AppendNodeGraphToken(char* line, usize lineSize, const AnimationGraphAsset& graphAsset)
{
    if (line == nullptr || lineSize == 0)
    {
        return;
    }

    const usize headerStart = std::strlen(line);
    std::snprintf(
        line + headerStart,
        lineSize - headerStart,
        " NG %llu %llu %u",
        static_cast<unsigned long long>(graphAsset.graphAsset.rootGraphId.high),
        static_cast<unsigned long long>(graphAsset.graphAsset.rootGraphId.low),
        static_cast<unsigned int>(graphAsset.graphAsset.graphs.size()));

    for (const NodeGraph& graph : graphAsset.graphAsset.graphs)
    {
        char graphNameToken[512] = {};
        EncodeAnimatorStringToken(graph.name, graphNameToken, sizeof(graphNameToken));

        AppendAssetIdToken(line, lineSize, graph.id);
        const usize graphHeaderStart = std::strlen(line);
        std::snprintf(
            line + graphHeaderStart,
            lineSize - graphHeaderStart,
            " %s %u %u",
            graphNameToken,
            static_cast<unsigned int>(graph.nodes.size()),
            static_cast<unsigned int>(graph.links.size()));

        for (const GraphNode& node : graph.nodes)
        {
            char nodeTypeToken[512] = {};
            char nodeNameToken[512] = {};
            EncodeAnimatorStringToken(node.type, nodeTypeToken, sizeof(nodeTypeToken));
            EncodeAnimatorStringToken(node.name, nodeNameToken, sizeof(nodeNameToken));

            AppendAssetIdToken(line, lineSize, node.id);
            const usize nodeHeaderStart = std::strlen(line);
            std::snprintf(
                line + nodeHeaderStart,
                lineSize - nodeHeaderStart,
                " %s %s %u",
                nodeTypeToken,
                nodeNameToken,
                node.deletable ? 1u : 0u);
            AppendAssetIdToken(line, lineSize, node.subGraphId);

            const usize pinCountsStart = std::strlen(line);
            std::snprintf(
                line + pinCountsStart,
                lineSize - pinCountsStart,
                " %.6g %.6g %.6g %.6g %u %u",
                static_cast<double>(node.position.x),
                static_cast<double>(node.position.y),
                static_cast<double>(node.size.x),
                static_cast<double>(node.size.y),
                static_cast<unsigned int>(node.inputs.size()),
                static_cast<unsigned int>(node.outputs.size()));

            for (const GraphPin& input : node.inputs)
            {
                char pinNameToken[512] = {};
                EncodeAnimatorStringToken(input.name, pinNameToken, sizeof(pinNameToken));
                AppendAssetIdToken(line, lineSize, input.id);
                const usize pinStart = std::strlen(line);
                std::snprintf(
                    line + pinStart,
                    lineSize - pinStart,
                    " %s %u %u",
                    pinNameToken,
                    static_cast<unsigned int>(input.direction),
                    static_cast<unsigned int>(input.type));
            }

            for (const GraphPin& output : node.outputs)
            {
                char pinNameToken[512] = {};
                EncodeAnimatorStringToken(output.name, pinNameToken, sizeof(pinNameToken));
                AppendAssetIdToken(line, lineSize, output.id);
                const usize pinStart = std::strlen(line);
                std::snprintf(
                    line + pinStart,
                    lineSize - pinStart,
                    " %s %u %u",
                    pinNameToken,
                    static_cast<unsigned int>(output.direction),
                    static_cast<unsigned int>(output.type));
            }

            if (const StateGraphNode* stateGraphNode = graphAsset.FindStateGraphNode(node.id))
            {
                AppendAnimatorStateMachinePayload(line, lineSize, stateGraphNode->stateMachine);
            }

            if (const PoseSourceNode* poseSourceNode = graphAsset.FindPoseSourceNode(node.id))
            {
                char parameterXToken[512] = {};
                char parameterYToken[512] = {};
                EncodeAnimatorStringToken(poseSourceNode->blendTree.parameterX, parameterXToken, sizeof(parameterXToken));
                EncodeAnimatorStringToken(poseSourceNode->blendTree.parameterY, parameterYToken, sizeof(parameterYToken));

                const usize poseDataStart = std::strlen(line);
                std::snprintf(
                    line + poseDataStart,
                    lineSize - poseDataStart,
                    " %d %llu %llu %s %s %.9g %u",
                    poseSourceNode->blendTree.clipIndex,
                    static_cast<unsigned long long>(poseSourceNode->blendTree.clipAssetId.high),
                    static_cast<unsigned long long>(poseSourceNode->blendTree.clipAssetId.low),
                    parameterXToken,
                    parameterYToken,
                    std::max(poseSourceNode->blendTree.blendFadeDuration, 0.0f),
                    static_cast<unsigned int>(poseSourceNode->blendTree.points1D.size()));

                for (const AnimatorBlendTree1DPoint& point : poseSourceNode->blendTree.points1D)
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
                    static_cast<unsigned int>(poseSourceNode->blendTree.points2D.size()));

                for (const AnimatorBlendTree2DPoint& point : poseSourceNode->blendTree.points2D)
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
        }

        for (const GraphLink& link : graph.links)
        {
            AppendAssetIdToken(line, lineSize, link.id);
            AppendAssetIdToken(line, lineSize, link.outputPinId);
            AppendAssetIdToken(line, lineSize, link.inputPinId);
        }
    }
}

[[nodiscard]] bool ParseAnimatorGraphToken(const char* tokenStart,
                                           u32 formatVersion,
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
        parameter.type = static_cast<AnimatorParameterType>(
            std::min(typeRaw, static_cast<unsigned int>(AnimatorParameterType::Trigger)));
        parameter.floatValue = floatValue;
        parameter.intValue = intValue;
        parameter.boolValue = (boolValue != 0u);
        parameter.triggerArmed = (triggerArmed != 0u);
        parsed.parameters.push_back(static_cast<AnimatorParameter&&>(parameter));
    }

    if (!ParseAnimatorStateMachineContents(cursor, formatVersion, parsed.stateMachine))
    {
        return false;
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

    AppendAnimatorStateMachineContents(line, lineSize, animator.stateMachine);
}

} // namespace

bool ResolveAnimatorSourcePath(const Asset::AssetDatabase* assetDatabase,
                               const char* projectRoot,
                               Asset::AssetID animatorAssetId,
                               char* outPath,
                               usize outPathSize)
{
    if (assetDatabase == nullptr || outPath == nullptr || outPathSize == 0)
    {
        return false;
    }

    outPath[0] = '\0';
    if (!animatorAssetId.IsValid())
    {
        return false;
    }

    const Asset::AssetDescriptor* descriptor = assetDatabase->FindByID(animatorAssetId);
    if (descriptor == nullptr || descriptor->sourcePath[0] == '\0')
    {
        return false;
    }

    if (IsAbsolutePath(descriptor->sourcePath))
    {
        std::snprintf(outPath, outPathSize, "%s", descriptor->sourcePath);
        return true;
    }

    if (projectRoot == nullptr || projectRoot[0] == '\0')
    {
        return false;
    }

    std::snprintf(outPath, outPathSize, "%s/%s", projectRoot, descriptor->sourcePath);
    return true;
}

bool IsAnimatorAuthoringEmpty(const AnimatorComponent& animator)
{
    const bool hasGraphAuthoring = !IsGraphDefaultSeedOnly(animator)
        || !animator.graphAsset.stateGraphNodes.empty();

    return animator.parameters.empty()
        && animator.layers.empty()
        && animator.stateMachine.states.empty()
        && animator.stateMachine.transitions.empty()
        && animator.graph.clipNodes.empty()
        && animator.graph.stateMachineNodes.empty()
        && animator.graph.rootClipNodeIndex < 0
        && animator.graph.rootStateMachineNodeIndex < 0
        && !hasGraphAuthoring;
}

bool LoadAnimatorFromControllerAsset(const Asset::AssetDatabase* assetDatabase,
                                     const char* projectRoot,
                                     Asset::AssetID animatorAssetId,
                                     AnimatorComponent& outAnimator)
{
    if (!animatorAssetId.IsValid())
    {
        return false;
    }

    char sourcePath[1024] = {};
    if (!ResolveAnimatorSourcePath(assetDatabase, projectRoot, animatorAssetId, sourcePath, sizeof(sourcePath)))
    {
        return false;
    }

    if (!LoadAnimatorFromGanimator(sourcePath, outAnimator))
    {
        return false;
    }

    outAnimator.controllerAssetId = animatorAssetId;
    return true;
}

bool HydrateAnimatorFromControllerAsset(const Asset::AssetDatabase* assetDatabase,
                                        const char* projectRoot,
                                        AnimatorComponent& inOutAnimator,
                                        bool onlyWhenEmpty)
{
    if (!inOutAnimator.controllerAssetId.IsValid())
    {
        return false;
    }

    if (onlyWhenEmpty && !IsAnimatorAuthoringEmpty(inOutAnimator))
    {
        return false;
    }

    AnimatorComponent loadedAnimator{};
    if (!LoadAnimatorFromControllerAsset(assetDatabase,
                                         projectRoot,
                                         inOutAnimator.controllerAssetId,
                                         loadedAnimator))
    {
        return false;
    }

    inOutAnimator = static_cast<AnimatorComponent&&>(loadedAnimator);
    inOutAnimator.controllerAssetId = loadedAnimator.controllerAssetId;
    return true;
}

bool SaveAnimatorToGanimator(const char* absolutePath,
                             const AnimatorComponent& animator)
{
    if (absolutePath == nullptr || absolutePath[0] == '\0')
    {
        return false;
    }

    AnimatorComponent serializedAnimator = animator;
    PrepareAnimatorForSerialization(serializedAnimator);
    EnsureAnimatorGraphAssetDefaults(serializedAnimator);
    SyncStateGraphNodeLegacyMachine(serializedAnimator);

    char graphLine[32768] = {};
    AppendAnimatorGraphToken(graphLine, sizeof(graphLine), serializedAnimator);
    if (graphLine[0] == ' ')
    {
        const usize lineLength = std::strlen(graphLine);
        std::memmove(graphLine, graphLine + 1, lineLength);
    }

    char nodeGraphLine[32768] = {};
    AppendNodeGraphToken(nodeGraphLine, sizeof(nodeGraphLine), serializedAnimator.graphAsset);
    if (nodeGraphLine[0] == ' ')
    {
        const usize lineLength = std::strlen(nodeGraphLine);
        std::memmove(nodeGraphLine, nodeGraphLine + 1, lineLength);
    }

    AnimatorComponent existingAnimator{};
    const bool existingLoaded = LoadAnimatorFromGanimator(absolutePath, existingAnimator);
    if (existingLoaded)
    {
        PrepareAnimatorForSerialization(existingAnimator);
        EnsureAnimatorGraphAssetDefaults(existingAnimator);
        SyncStateGraphNodeLegacyMachine(existingAnimator);

        if (IsRiskyAuthoringRegression(existingAnimator, serializedAnimator))
        {
            return false;
        }
    }

    char backupPath[1152] = {};
    std::snprintf(backupPath, sizeof(backupPath), "%s.bak", absolutePath);
    if (existingLoaded && !CopyFileBytes(absolutePath, backupPath))
    {
        return false;
    }

    char tempPath[1152] = {};
    std::snprintf(tempPath, sizeof(tempPath), "%s.tmp", absolutePath);
    if (!WriteGanimatorFile(tempPath, graphLine, nodeGraphLine))
    {
        std::remove(tempPath);
        return false;
    }

    AnimatorComponent roundTripAnimator{};
    if (!LoadAnimatorFromGanimator(tempPath, roundTripAnimator))
    {
        std::remove(tempPath);
        return false;
    }

    const std::filesystem::path destinationPath(absolutePath);
    const std::filesystem::path temporaryPath(tempPath);
    std::error_code renameError{};
    std::filesystem::rename(temporaryPath, destinationPath, renameError);
    if (!renameError)
    {
        return true;
    }

    // Windows rename can fail when destination exists; fall back to replace sequence.
    std::error_code removeError{};
    std::filesystem::remove(destinationPath, removeError);
    if (removeError)
    {
        std::remove(tempPath);
        return false;
    }

    renameError.clear();
    std::filesystem::rename(temporaryPath, destinationPath, renameError);
    if (renameError)
    {
        std::remove(tempPath);
        return false;
    }

    return true;
}

bool LoadAnimatorFromGanimator(const char* absolutePath,
                               AnimatorComponent& outAnimator)
{
    if (absolutePath == nullptr || absolutePath[0] == '\0')
    {
        return false;
    }

    std::FILE* file = nullptr;
    fopen_s(&file, absolutePath, "rb");
    if (file == nullptr)
    {
        return false;
    }

    bool headerSeen = false;
    bool parsedGraph = false;
    bool parsedNodeGraph = false;
    u32 parsedVersion = kGanimatorVersionLegacy;
    AnimatorComponent parsedAnimator{};

    char line[65536] = {};
    while (std::fgets(line, static_cast<int>(sizeof(line)), file) != nullptr)
    {
        usize lineLength = std::strlen(line);
        while (lineLength > 0
               && (line[lineLength - 1] == '\n'
                   || line[lineLength - 1] == '\r'))
        {
            line[--lineLength] = '\0';
        }

        const char* cursor = line;
        while (*cursor != '\0' && std::isspace(static_cast<unsigned char>(*cursor)) != 0)
        {
            ++cursor;
        }

        if (*cursor == '\0' || *cursor == '#')
        {
            continue;
        }

        if (!headerSeen)
        {
            unsigned int version = kGanimatorVersionLegacy;
            int consumedChars = 0;
            if (std::sscanf(cursor, "GENESIS_GANIMATOR %u%n", &version, &consumedChars) != 1
                || consumedChars <= 0)
            {
                std::fclose(file);
                return false;
            }

            parsedVersion = static_cast<u32>(version);
            headerSeen = true;
            continue;
        }

        if (cursor[0] == 'A'
            && cursor[1] == 'G'
            && std::isspace(static_cast<unsigned char>(cursor[2])) != 0)
        {
            int charsConsumed = 0;
            if (!ParseAnimatorGraphToken(cursor, parsedVersion, parsedAnimator, charsConsumed))
            {
                std::fclose(file);
                return false;
            }
            parsedGraph = true;
        }

        if (cursor[0] == 'N'
            && cursor[1] == 'G'
            && std::isspace(static_cast<unsigned char>(cursor[2])) != 0)
        {
            int charsConsumed = 0;
            if (!ParseNodeGraphToken(cursor, parsedAnimator.graphAsset, parsedVersion, charsConsumed))
            {
                std::fclose(file);
                return false;
            }

            parsedNodeGraph = true;
        }
    }

    std::fclose(file);
    if (!headerSeen)
    {
        return false;
    }

    if (!parsedGraph)
    {
        outAnimator = AnimatorComponent{};
        PrepareAnimatorForSerialization(outAnimator);
        EnsureAnimatorGraphAssetDefaults(outAnimator);
        return true;
    }

    if (!parsedNodeGraph)
    {
        if (parsedVersion <= kGanimatorVersionLegacy)
        {
            parsedAnimator.graphAsset = CreateDefaultAnimationGraphAsset();
            EnsureAnimatorGraphAssetDefaults(parsedAnimator);
        }
    }
    else
    {
        EnsureAnimatorGraphAssetDefaults(parsedAnimator);
    }

    RepairLegacyStateGraphOutputPoseLinks(parsedAnimator.graphAsset, parsedVersion);
    SyncStateGraphNodeLegacyMachine(parsedAnimator);

    outAnimator = static_cast<AnimatorComponent&&>(parsedAnimator);
    outAnimator.graphInstance.graphInstance.rootGraphId = outAnimator.graphAsset.graphAsset.rootGraphId;
    return true;
}

} // namespace Genesis::Scene
