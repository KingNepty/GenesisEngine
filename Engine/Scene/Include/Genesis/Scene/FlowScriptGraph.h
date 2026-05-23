#pragma once

/// @file FlowScriptGraph.h
/// @brief Flow Graph data model for visual scripting.
/// @details Defines node types, variable declarations, and graph validation
///          for the Flow Graph visual scripting system.

#include <Genesis/Scene/NodeGraph.h>

#include <string>
#include <vector>

namespace Genesis::Scene
{

enum class FlowScriptNodeCategory : u8
{
    Event = 0,
    Flow,
    Math,
    Entity,
    Variable,
    Literal,
};

enum class FlowScriptNodeType : u8
{
    EventStart = 0,
    EventUpdate,
    Sequence,
    If,
    Add,
    Subtract,
    Multiply,
    Divide,
    Compare,
    Lerp,
    GetPosition,
    SetPosition,
    GetEntityName,
    GetVariable,
    SetVariable,
    LiteralFloat,
    LiteralBool,
    LiteralString,
};

struct FlowScriptNodePinDef
{
    std::string name{};
    GraphPinType type = GraphPinType::Float;
};

struct FlowScriptNodeTypeInfo
{
    FlowScriptNodeType type = FlowScriptNodeType::EventStart;
    std::string typeId{};
    std::string displayName{};
    FlowScriptNodeCategory category = FlowScriptNodeCategory::Event;
    std::vector<FlowScriptNodePinDef> inputs{};
    std::vector<FlowScriptNodePinDef> outputs{};
};

struct FlowScriptVariable
{
    std::string name{};
    GraphPinType type = GraphPinType::Float;

    f32 defaultFloat = 0.0f;
    bool defaultBool = false;
    i32 defaultInt = 0;
    std::string defaultString{};
};

struct FlowScriptGraphValidationError
{
    Asset::AssetID nodeId = Asset::AssetID::Invalid();
    std::string message{};
    bool isWarning = false;
};

struct FlowScriptGraph
{
    NodeGraph graph{};
    std::vector<FlowScriptVariable> variables{};

    void ValidateGraph(std::vector<FlowScriptGraphValidationError>& outErrors) const;

    [[nodiscard]] bool IsEventNode(FlowScriptNodeType type) const;
    [[nodiscard]] bool HasExecInputs(FlowScriptNodeType type) const;
    [[nodiscard]] bool HasExecOutputs(FlowScriptNodeType type) const;

    [[nodiscard]] FlowScriptVariable* FindVariable(const std::string& name);
    [[nodiscard]] const FlowScriptVariable* FindVariable(const std::string& name) const;
};

[[nodiscard]] FlowScriptNodeTypeInfo GetFlowScriptNodeTypeInfo(FlowScriptNodeType type);
[[nodiscard]] FlowScriptNodeType ParseFlowScriptNodeType(const std::string& typeId);
[[nodiscard]] const char* FlowScriptNodeCategoryName(FlowScriptNodeCategory category);
[[nodiscard]] const char* PinTypeToString(GraphPinType type);

} // namespace Genesis::Scene
