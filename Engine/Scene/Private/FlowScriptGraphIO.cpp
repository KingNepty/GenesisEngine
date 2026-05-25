/// @file FlowScriptGraphIO.cpp
/// @brief Simple text serialization for Flow Graph (.gscript) files.

#include <Genesis/Scene/FlowScriptGraphIO.h>

#include <Genesis/Core/Log/Log.h>
#include <Genesis/Scene/NodeGraph.h>

#include <cstdio>
#include <cstring>
#include <cctype>
#include <sstream>
#include <string>
#include <vector>

namespace Genesis::Scene
{

namespace
{

static constexpr auto kLogCategory = Core::Log::Category::Scene;
static constexpr u32 kGscriptVersion = 2;

[[nodiscard]] GraphPinType ParsePinType(const char* text);

[[nodiscard]] bool ParsePinLinePayload(const char* payload,
                                       char* outDirBuf,
                                       char* outTypeBuf,
                                       f32& outPinFloat,
                                       int& outPinBool,
                                       Vec3& outPinVec3,
                                       Quat& outPinRotation)
{
    return std::sscanf(payload,
                       "%15s %15s %f %d %f %f %f %f %f %f %f",
                       outDirBuf,
                       outTypeBuf,
                       &outPinFloat,
                       &outPinBool,
                       &outPinVec3.x,
                       &outPinVec3.y,
                       &outPinVec3.z,
                       &outPinRotation.x,
                       &outPinRotation.y,
                       &outPinRotation.z,
                       &outPinRotation.w) >= 2;
}

[[nodiscard]] bool ParseQuotedPinLine(const char* line,
                                      GraphPinDirection direction,
                                      GraphPin& outPin)
{
    char pinName[64] = {};
    char dirBuf[16] = {};
    char typeBuf[16] = {};
    int pinBool = 0;

    const int parsed = std::sscanf(line,
                                   "PIN %llu %llu \"%63[^\"]\" %15s %15s %f %d %f %f %f %f %f %f %f",
                                   &outPin.id.high,
                                   &outPin.id.low,
                                   pinName,
                                   dirBuf,
                                   typeBuf,
                                   &outPin.pinFloat,
                                   &pinBool,
                                   &outPin.pinVec3.x,
                                   &outPin.pinVec3.y,
                                   &outPin.pinVec3.z,
                                   &outPin.pinRotation.x,
                                   &outPin.pinRotation.y,
                                   &outPin.pinRotation.z,
                                   &outPin.pinRotation.w);
    if (parsed < 5)
    {
        return false;
    }

    outPin.name = pinName;
    outPin.direction = direction;
    outPin.type = ParsePinType(typeBuf);
    if (parsed >= 7)
    {
        outPin.pinBool = (pinBool != 0);
    }
    return true;
}

[[nodiscard]] bool ParseLegacyPinLine(const char* line,
                                      GraphPinDirection direction,
                                      GraphPin& outPin)
{
    std::string text = (line != nullptr) ? line : "";
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r'))
    {
        text.pop_back();
    }

    if (text.rfind("PIN ", 0) != 0)
    {
        return false;
    }

    const char* cursor = text.c_str() + 4;
    char* endPtr = nullptr;

    const unsigned long long high = std::strtoull(cursor, &endPtr, 10);
    if (endPtr == cursor)
    {
        return false;
    }
    cursor = endPtr;
    while (*cursor != '\0' && std::isspace(static_cast<unsigned char>(*cursor)) != 0)
    {
        ++cursor;
    }

    const unsigned long long low = std::strtoull(cursor, &endPtr, 10);
    if (endPtr == cursor)
    {
        return false;
    }
    cursor = endPtr;
    while (*cursor != '\0' && std::isspace(static_cast<unsigned char>(*cursor)) != 0)
    {
        ++cursor;
    }

    std::istringstream tokenStream(cursor);
    std::vector<std::string> tokens{};
    std::string token{};
    while (tokenStream >> token)
    {
        tokens.push_back(token);
    }

    static constexpr usize kPinPayloadTokenCount = 11;
    if (tokens.size() < kPinPayloadTokenCount + 1)
    {
        return false;
    }

    const usize nameTokenCount = tokens.size() - kPinPayloadTokenCount;
    std::string pinName = tokens[0];
    for (usize i = 1; i < nameTokenCount; ++i)
    {
        pinName += ' ';
        pinName += tokens[i];
    }

    std::string payload = tokens[nameTokenCount];
    for (usize i = nameTokenCount + 1; i < tokens.size(); ++i)
    {
        payload += ' ';
        payload += tokens[i];
    }

    char dirBuf[16] = {};
    char typeBuf[16] = {};
    int pinBool = 0;
    if (!ParsePinLinePayload(payload.c_str(),
                             dirBuf,
                             typeBuf,
                             outPin.pinFloat,
                             pinBool,
                             outPin.pinVec3,
                             outPin.pinRotation))
    {
        return false;
    }

    outPin.id.high = high;
    outPin.id.low = low;
    outPin.name = pinName;
    outPin.direction = direction;
    outPin.type = ParsePinType(typeBuf);
    outPin.pinBool = (pinBool != 0);
    return true;
}

[[nodiscard]] bool ParsePinLine(const char* line,
                                GraphPinDirection direction,
                                GraphPin& outPin)
{
    return ParseQuotedPinLine(line, direction, outPin)
        || ParseLegacyPinLine(line, direction, outPin);
}

[[nodiscard]] GraphPinType ParsePinType(const char* text)
{
    if (text == nullptr)
    {
        return GraphPinType::Float;
    }

    if (std::strcmp(text, "Pose") == 0) return GraphPinType::Pose;
    if (std::strcmp(text, "Float") == 0) return GraphPinType::Float;
    if (std::strcmp(text, "Bool") == 0) return GraphPinType::Bool;
    if (std::strcmp(text, "Int") == 0) return GraphPinType::Int;
    if (std::strcmp(text, "Trigger") == 0) return GraphPinType::Trigger;
    if (std::strcmp(text, "Exec") == 0) return GraphPinType::Exec;
    if (std::strcmp(text, "Vec2") == 0) return GraphPinType::Vec2;
    if (std::strcmp(text, "Vec3") == 0) return GraphPinType::Vec3;
    if (std::strcmp(text, "Rotation") == 0) return GraphPinType::Rotation;
    if (std::strcmp(text, "Quaternion") == 0) return GraphPinType::Rotation;
    if (std::strcmp(text, "Vec4") == 0) return GraphPinType::Vec4;
    if (std::strcmp(text, "String") == 0) return GraphPinType::String;
    if (std::strcmp(text, "Object") == 0) return GraphPinType::Object;
    if (std::strcmp(text, "AssetID") == 0) return GraphPinType::AssetID;
    if (std::strcmp(text, "Color") == 0) return GraphPinType::Color;

    return GraphPinType::Float;
}

} // namespace

bool SaveFlowScriptGraph(const FlowScriptGraph& graph, const char* filePath)
{
    if (filePath == nullptr || filePath[0] == '\0')
    {
        return false;
    }

    std::FILE* file = nullptr;
    fopen_s(&file, filePath, "w");
    if (file == nullptr)
    {
        return false;
    }

    std::fprintf(file, "GSCRIPT %u\n", kGscriptVersion);
    std::fprintf(file, "NODES %zu\n", graph.graph.nodes.size());

    for (const GraphNode& node : graph.graph.nodes)
    {
        std::fprintf(file, "NODE %llu %llu %s %.3f %.3f %d\n",
                     static_cast<unsigned long long>(node.id.high),
                     static_cast<unsigned long long>(node.id.low),
                     node.type.c_str(),
                     node.position.x,
                     node.position.y,
                     node.deletable ? 1 : 0);
        std::fprintf(file, "NAME %s\n", node.name.c_str());

        std::fprintf(file, "INPUTS %zu\n", node.inputs.size());
        for (const GraphPin& pin : node.inputs)
        {
            std::fprintf(file, "PIN %llu %llu \"%s\" %s %s %.6f %d %.6f %.6f %.6f %.6f %.6f %.6f %.6f\n",
                         static_cast<unsigned long long>(pin.id.high),
                         static_cast<unsigned long long>(pin.id.low),
                         pin.name.c_str(),
                         PinTypeToString(pin.direction == GraphPinDirection::Input ? GraphPinType::Exec : pin.type), // Save direction implicitly by section
                         PinTypeToString(pin.type),
                         pin.pinFloat,
                         pin.pinBool ? 1 : 0,
                         pin.pinVec3.x,
                         pin.pinVec3.y,
                         pin.pinVec3.z,
                         pin.pinRotation.x,
                         pin.pinRotation.y,
                         pin.pinRotation.z,
                         pin.pinRotation.w);
        }

        std::fprintf(file, "OUTPUTS %zu\n", node.outputs.size());
        for (const GraphPin& pin : node.outputs)
        {
            std::fprintf(file, "PIN %llu %llu \"%s\" %s %s %.6f %d %.6f %.6f %.6f %.6f %.6f %.6f %.6f\n",
                         static_cast<unsigned long long>(pin.id.high),
                         static_cast<unsigned long long>(pin.id.low),
                         pin.name.c_str(),
                         PinTypeToString(pin.direction == GraphPinDirection::Input ? GraphPinType::Exec : pin.type),
                         PinTypeToString(pin.type),
                         pin.pinFloat,
                         pin.pinBool ? 1 : 0,
                         pin.pinVec3.x,
                         pin.pinVec3.y,
                         pin.pinVec3.z,
                         pin.pinRotation.x,
                         pin.pinRotation.y,
                         pin.pinRotation.z,
                         pin.pinRotation.w);
        }
    }

    std::fprintf(file, "LINKS %zu\n", graph.graph.links.size());
    for (const GraphLink& link : graph.graph.links)
    {
        std::fprintf(file, "LINK %llu %llu %llu %llu\n",
                     static_cast<unsigned long long>(link.outputPinId.high),
                     static_cast<unsigned long long>(link.outputPinId.low),
                     static_cast<unsigned long long>(link.inputPinId.high),
                     static_cast<unsigned long long>(link.inputPinId.low));
    }

    std::fprintf(file, "VARIABLES %zu\n", graph.variables.size());
    for (const FlowScriptVariable& variable : graph.variables)
    {
        std::fprintf(file, "VAR %s %s %.6f %d %d\n",
                     variable.name.c_str(),
                     PinTypeToString(variable.type),
                     variable.defaultFloat,
                     variable.defaultBool ? 1 : 0,
                     variable.defaultInt);
    }

    std::fclose(file);
    return true;
}

bool LoadFlowScriptGraph(FlowScriptGraph& outGraph, const char* filePath)
{
    if (filePath == nullptr || filePath[0] == '\0')
    {
        return false;
    }

    std::FILE* file = nullptr;
    fopen_s(&file, filePath, "r");
    if (file == nullptr)
    {
        return false;
    }

    outGraph.graph.nodes.clear();
    outGraph.graph.links.clear();
    outGraph.variables.clear();

    char line[1024] = {};
    if (std::fgets(line, sizeof(line), file) == nullptr)
    {
        std::fclose(file);
        return false;
    }

    char header[16] = {};
    u32 version = 0;
    if (std::sscanf(line, "%15s %u", header, &version) != 2
        || std::strcmp(header, "GSCRIPT") != 0)
    {
        std::fclose(file);
        return false;
    }

    (void)version;

    usize nodeCount = 0;
    if (std::fgets(line, sizeof(line), file) == nullptr
        || std::sscanf(line, "NODES %zu", &nodeCount) != 1)
    {
        std::fclose(file);
        return false;
    }

    for (usize nodeIndex = 0; nodeIndex < nodeCount; ++nodeIndex)
    {
        if (std::fgets(line, sizeof(line), file) == nullptr)
        {
            break;
        }

        GraphNode node{};
        char typeBuf[64] = {};
        f32 posX = 0.0f;
        f32 posY = 0.0f;
        int deletable = 1;

        if (std::sscanf(line, "NODE %llu %llu %63s %f %f %d",
                         &node.id.high,
                         &node.id.low,
                         typeBuf,
                         &posX,
                         &posY,
                         &deletable) != 6)
        {
            continue;
        }

        node.type = typeBuf;
        node.position = Vec2(posX, posY);
        node.deletable = (deletable != 0);

        // Read name on separate line to support spaces
        if (std::fgets(line, sizeof(line), file) != nullptr)
        {
            if (std::strncmp(line, "NAME ", 5) == 0)
            {
                const char* nameStart = line + 5;
                // Remove trailing newline
                const usize nameLen = std::strlen(nameStart);
                if (nameLen > 0 && nameStart[nameLen - 1] == '\n')
                {
                    char mutableName[128] = {};
                    std::memcpy(mutableName, nameStart, nameLen - 1);
                    node.name = mutableName;
                }
                else
                {
                    node.name = nameStart;
                }
            }
        }

        // Read inputs
        usize inputCount = 0;
        if (std::fgets(line, sizeof(line), file) != nullptr)
        {
            std::sscanf(line, "INPUTS %zu", &inputCount);
        }

        for (usize i = 0; i < inputCount; ++i)
        {
            if (std::fgets(line, sizeof(line), file) == nullptr)
            {
                break;
            }

            GraphPin pin{};
            if (!ParsePinLine(line, GraphPinDirection::Input, pin))
            {
                continue;
            }

            pin.nodeId = node.id;
            node.inputs.push_back(static_cast<GraphPin&&>(pin));
        }

        // Read outputs
        usize outputCount = 0;
        if (std::fgets(line, sizeof(line), file) != nullptr)
        {
            std::sscanf(line, "OUTPUTS %zu", &outputCount);
        }

        for (usize i = 0; i < outputCount; ++i)
        {
            if (std::fgets(line, sizeof(line), file) == nullptr)
            {
                break;
            }

            GraphPin pin{};
            if (!ParsePinLine(line, GraphPinDirection::Output, pin))
            {
                continue;
            }

            pin.nodeId = node.id;
            node.outputs.push_back(static_cast<GraphPin&&>(pin));
        }

        outGraph.graph.nodes.push_back(static_cast<GraphNode&&>(node));
    }

    usize linkCount = 0;
    if (std::fgets(line, sizeof(line), file) != nullptr)
    {
        std::sscanf(line, "LINKS %zu", &linkCount);
    }

    for (usize i = 0; i < linkCount; ++i)
    {
        if (std::fgets(line, sizeof(line), file) == nullptr)
        {
            break;
        }

        GraphLink link{};
        if (std::sscanf(line, "LINK %llu %llu %llu %llu",
                         &link.outputPinId.high,
                         &link.outputPinId.low,
                         &link.inputPinId.high,
                         &link.inputPinId.low) != 4)
        {
            continue;
        }

        link.id = GenerateGraphId();
        outGraph.graph.links.push_back(static_cast<GraphLink&&>(link));
    }

    usize variableCount = 0;
    if (std::fgets(line, sizeof(line), file) != nullptr)
    {
        std::sscanf(line, "VARIABLES %zu", &variableCount);
    }

    for (usize i = 0; i < variableCount; ++i)
    {
        if (std::fgets(line, sizeof(line), file) == nullptr)
        {
            break;
        }

        FlowScriptVariable variable{};
        char varName[64] = {};
        char varType[16] = {};
        int defaultBoolVal = 0;

        if (std::sscanf(line, "VAR %63s %15s %f %d %d",
                         varName,
                         varType,
                         &variable.defaultFloat,
                         &defaultBoolVal,
                         &variable.defaultInt) != 5)
        {
            continue;
        }

        variable.name = varName;
        variable.type = ParsePinType(varType);
        variable.defaultBool = (defaultBoolVal != 0);
        outGraph.variables.push_back(static_cast<FlowScriptVariable&&>(variable));
    }

    std::fclose(file);
    return true;
}

} // namespace Genesis::Scene
