/// @file AnimatorSource.cpp
/// @brief Engine-owned helpers for resolving and writing `.ganimator` source files.

#include <Genesis/Scene/AnimatorSource.h>

#include <Genesis/Asset/AssetDatabase.h>
#include <Genesis/Asset/AssetDescriptor.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <string>

namespace Genesis::Scene
{

namespace
{

static constexpr const char* kGanimatorHeader = "GENESIS_GANIMATOR 1";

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
    animator.clipLibrary.clear();
    animator.currentStateIndex = -1;
    animator.sourceStateIndex = -1;
    animator.targetStateIndex = -1;
    animator.stateTime = 0.0f;
    animator.transitionTime = 0.0f;
    animator.transitionDuration = 0.0f;
    animator.transitioning = false;
    animator.initialized = false;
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

[[nodiscard]] bool ParseAnimatorGraphToken(const char* tokenStart,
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
        unsigned int points1DCount = 0u;

        if (!ParseNextToken(cursor, stateNameToken, sizeof(stateNameToken))
            || !ParseNextFloat(cursor, speedMultiplier)
            || !ParseNextUInt(cursor, loop)
            || !ParseNextUInt(cursor, treeTypeRaw)
            || !ParseNextInt(cursor, clipIndex)
            || !ParseNextUInt64(cursor, clipAssetIdHigh)
            || !ParseNextUInt64(cursor, clipAssetIdLow)
            || !ParseNextToken(cursor, parameterXToken, sizeof(parameterXToken))
            || !ParseNextToken(cursor, parameterYToken, sizeof(parameterYToken))
            || !ParseNextUInt(cursor, points1DCount))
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
            " %s %.9g %u %u %d %llu %llu %s %s %u",
            stateNameToken,
            state.speedMultiplier,
            state.loop ? 1u : 0u,
            static_cast<u32>(state.blendTree.type),
            state.blendTree.clipIndex,
            static_cast<unsigned long long>(state.blendTree.clipAssetId.high),
            static_cast<unsigned long long>(state.blendTree.clipAssetId.low),
            parameterXToken,
            parameterYToken,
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

bool SaveAnimatorToGanimator(const char* absolutePath,
                             const AnimatorComponent& animator)
{
    if (absolutePath == nullptr || absolutePath[0] == '\0')
    {
        return false;
    }

    AnimatorComponent serializedAnimator = animator;
    PrepareAnimatorForSerialization(serializedAnimator);

    char graphLine[32768] = {};
    AppendAnimatorGraphToken(graphLine, sizeof(graphLine), serializedAnimator);
    if (graphLine[0] == ' ')
    {
        const usize lineLength = std::strlen(graphLine);
        std::memmove(graphLine, graphLine + 1, lineLength);
    }

    std::FILE* file = nullptr;
    fopen_s(&file, absolutePath, "wb");
    if (file == nullptr)
    {
        return false;
    }

    const int headerResult = std::fprintf(file, "%s\n", kGanimatorHeader);
    const int graphResult = std::fprintf(file, "%s\n", graphLine);
    std::fclose(file);

    return headerResult >= 0 && graphResult >= 0;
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
            if (std::strncmp(cursor, kGanimatorHeader, std::strlen(kGanimatorHeader)) != 0)
            {
                std::fclose(file);
                return false;
            }
            headerSeen = true;
            continue;
        }

        if (cursor[0] == 'A'
            && cursor[1] == 'G'
            && std::isspace(static_cast<unsigned char>(cursor[2])) != 0)
        {
            int charsConsumed = 0;
            if (!ParseAnimatorGraphToken(cursor, parsedAnimator, charsConsumed))
            {
                std::fclose(file);
                return false;
            }
            parsedGraph = true;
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
        return true;
    }

    outAnimator = static_cast<AnimatorComponent&&>(parsedAnimator);
    return true;
}

} // namespace Genesis::Scene
