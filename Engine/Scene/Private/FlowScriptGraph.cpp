/// @file FlowScriptGraph.cpp
/// @brief Flow Graph data model implementation.

#include <Genesis/Scene/FlowScriptGraph.h>

#include <algorithm>

namespace Genesis::Scene
{

namespace
{

FlowScriptNodePinDef MakePin(const std::string& name, GraphPinType type)
{
    FlowScriptNodePinDef pin{};
    pin.name = name;
    pin.type = type;
    return pin;
}

} // namespace

FlowScriptNodeTypeInfo GetFlowScriptNodeTypeInfo(FlowScriptNodeType type)
{
    FlowScriptNodeTypeInfo info{};
    info.type = type;

    switch (type)
    {
        case FlowScriptNodeType::EventStart:
            info.typeId = "EventStart";
            info.displayName = "Event Start";
            info.category = FlowScriptNodeCategory::Event;
            info.outputs.push_back(MakePin("Exec", GraphPinType::Exec));
            break;

        case FlowScriptNodeType::EventUpdate:
            info.typeId = "EventUpdate";
            info.displayName = "Event Update";
            info.category = FlowScriptNodeCategory::Event;
            info.outputs.push_back(MakePin("Exec", GraphPinType::Exec));
            break;

        case FlowScriptNodeType::Sequence:
            info.typeId = "Sequence";
            info.displayName = "Sequence";
            info.category = FlowScriptNodeCategory::Flow;
            info.inputs.push_back(MakePin("Exec", GraphPinType::Exec));
            info.outputs.push_back(MakePin("Then 0", GraphPinType::Exec));
            info.outputs.push_back(MakePin("Then 1", GraphPinType::Exec));
            info.outputs.push_back(MakePin("Then 2", GraphPinType::Exec));
            break;

        case FlowScriptNodeType::If:
            info.typeId = "If";
            info.displayName = "If";
            info.category = FlowScriptNodeCategory::Flow;
            info.inputs.push_back(MakePin("Exec", GraphPinType::Exec));
            info.inputs.push_back(MakePin("Condition", GraphPinType::Bool));
            info.outputs.push_back(MakePin("True", GraphPinType::Exec));
            info.outputs.push_back(MakePin("False", GraphPinType::Exec));
            break;

        case FlowScriptNodeType::Add:
            info.typeId = "Add";
            info.displayName = "Add";
            info.category = FlowScriptNodeCategory::Math;
            info.inputs.push_back(MakePin("A", GraphPinType::Float));
            info.inputs.push_back(MakePin("B", GraphPinType::Float));
            info.outputs.push_back(MakePin("Result", GraphPinType::Float));
            break;

        case FlowScriptNodeType::Subtract:
            info.typeId = "Subtract";
            info.displayName = "Subtract";
            info.category = FlowScriptNodeCategory::Math;
            info.inputs.push_back(MakePin("A", GraphPinType::Float));
            info.inputs.push_back(MakePin("B", GraphPinType::Float));
            info.outputs.push_back(MakePin("Result", GraphPinType::Float));
            break;

        case FlowScriptNodeType::Multiply:
            info.typeId = "Multiply";
            info.displayName = "Multiply";
            info.category = FlowScriptNodeCategory::Math;
            info.inputs.push_back(MakePin("A", GraphPinType::Float));
            info.inputs.push_back(MakePin("B", GraphPinType::Float));
            info.outputs.push_back(MakePin("Result", GraphPinType::Float));
            break;

        case FlowScriptNodeType::Divide:
            info.typeId = "Divide";
            info.displayName = "Divide";
            info.category = FlowScriptNodeCategory::Math;
            info.inputs.push_back(MakePin("A", GraphPinType::Float));
            info.inputs.push_back(MakePin("B", GraphPinType::Float));
            info.outputs.push_back(MakePin("Result", GraphPinType::Float));
            break;

        case FlowScriptNodeType::Compare:
            info.typeId = "Compare";
            info.displayName = "Compare";
            info.category = FlowScriptNodeCategory::Math;
            info.inputs.push_back(MakePin("A", GraphPinType::Float));
            info.inputs.push_back(MakePin("B", GraphPinType::Float));
            info.outputs.push_back(MakePin("Result", GraphPinType::Bool));
            break;

        case FlowScriptNodeType::Lerp:
            info.typeId = "Lerp";
            info.displayName = "Lerp";
            info.category = FlowScriptNodeCategory::Math;
            info.inputs.push_back(MakePin("A", GraphPinType::Float));
            info.inputs.push_back(MakePin("B", GraphPinType::Float));
            info.inputs.push_back(MakePin("T", GraphPinType::Float));
            info.outputs.push_back(MakePin("Result", GraphPinType::Float));
            break;

        case FlowScriptNodeType::GetPosition:
            info.typeId = "GetPosition";
            info.displayName = "Get Position";
            info.category = FlowScriptNodeCategory::Entity;
            info.inputs.push_back(MakePin("Entity", GraphPinType::Object));
            info.outputs.push_back(MakePin("Position", GraphPinType::Vec3));
            break;

        case FlowScriptNodeType::SetPosition:
            info.typeId = "SetPosition";
            info.displayName = "Set Position";
            info.category = FlowScriptNodeCategory::Entity;
            info.inputs.push_back(MakePin("Exec", GraphPinType::Exec));
            info.inputs.push_back(MakePin("Entity", GraphPinType::Object));
            info.inputs.push_back(MakePin("Position", GraphPinType::Vec3));
            info.outputs.push_back(MakePin("Exec", GraphPinType::Exec));
            break;

        case FlowScriptNodeType::GetEntityName:
            info.typeId = "GetEntityName";
            info.displayName = "Get Entity Name";
            info.category = FlowScriptNodeCategory::Entity;
            info.inputs.push_back(MakePin("Entity", GraphPinType::Object));
            info.outputs.push_back(MakePin("Name", GraphPinType::String));
            break;

        case FlowScriptNodeType::GetVariable:
            info.typeId = "GetVariable";
            info.displayName = "Get Variable";
            info.category = FlowScriptNodeCategory::Variable;
            info.outputs.push_back(MakePin("Value", GraphPinType::Float));
            break;

        case FlowScriptNodeType::SetVariable:
            info.typeId = "SetVariable";
            info.displayName = "Set Variable";
            info.category = FlowScriptNodeCategory::Variable;
            info.inputs.push_back(MakePin("Exec", GraphPinType::Exec));
            info.inputs.push_back(MakePin("Value", GraphPinType::Float));
            info.outputs.push_back(MakePin("Exec", GraphPinType::Exec));
            break;

        case FlowScriptNodeType::LiteralFloat:
            info.typeId = "LiteralFloat";
            info.displayName = "Float";
            info.category = FlowScriptNodeCategory::Literal;
            info.outputs.push_back(MakePin("Value", GraphPinType::Float));
            break;

        case FlowScriptNodeType::LiteralBool:
            info.typeId = "LiteralBool";
            info.displayName = "Bool";
            info.category = FlowScriptNodeCategory::Literal;
            info.outputs.push_back(MakePin("Value", GraphPinType::Bool));
            break;

        case FlowScriptNodeType::LiteralString:
            info.typeId = "LiteralString";
            info.displayName = "String";
            info.category = FlowScriptNodeCategory::Literal;
            info.outputs.push_back(MakePin("Value", GraphPinType::String));
            break;

        default:
            info.typeId = "Unknown";
            info.displayName = "Unknown";
            info.category = FlowScriptNodeCategory::Flow;
            break;
    }

    return info;
}

FlowScriptNodeType ParseFlowScriptNodeType(const std::string& typeId)
{
    for (u32 i = 0; i <= static_cast<u32>(FlowScriptNodeType::LiteralString); ++i)
    {
        const FlowScriptNodeTypeInfo info = GetFlowScriptNodeTypeInfo(static_cast<FlowScriptNodeType>(i));
        if (info.typeId == typeId)
        {
            return info.type;
        }
    }

    return FlowScriptNodeType::EventStart;
}

const char* FlowScriptNodeCategoryName(FlowScriptNodeCategory category)
{
    switch (category)
    {
        case FlowScriptNodeCategory::Event: return "Event";
        case FlowScriptNodeCategory::Flow: return "Flow";
        case FlowScriptNodeCategory::Math: return "Math";
        case FlowScriptNodeCategory::Entity: return "Entity";
        case FlowScriptNodeCategory::Variable: return "Variable";
        case FlowScriptNodeCategory::Literal: return "Literal";
        default: return "Unknown";
    }
}

bool FlowScriptGraph::IsEventNode(FlowScriptNodeType type) const
{
    (void)this;
    return type == FlowScriptNodeType::EventStart || type == FlowScriptNodeType::EventUpdate;
}

bool FlowScriptGraph::HasExecInputs(FlowScriptNodeType type) const
{
    (void)this;
    const FlowScriptNodeTypeInfo info = GetFlowScriptNodeTypeInfo(type);
    for (const FlowScriptNodePinDef& pin : info.inputs)
    {
        if (pin.type == GraphPinType::Exec)
        {
            return true;
        }
    }
    return false;
}

bool FlowScriptGraph::HasExecOutputs(FlowScriptNodeType type) const
{
    (void)this;
    const FlowScriptNodeTypeInfo info = GetFlowScriptNodeTypeInfo(type);
    for (const FlowScriptNodePinDef& pin : info.outputs)
    {
        if (pin.type == GraphPinType::Exec)
        {
            return true;
        }
    }
    return false;
}

void FlowScriptGraph::ValidateGraph(std::vector<FlowScriptGraphValidationError>& outErrors) const
{
    outErrors.clear();

    // Check for orphaned event nodes (event nodes with no outgoing exec links)
    for (const GraphNode& node : graph.nodes)
    {
        const FlowScriptNodeType type = ParseFlowScriptNodeType(node.type);
        if (IsEventNode(type))
        {
            bool hasOutgoingExec = false;
            for (const GraphPin& outputPin : node.outputs)
            {
                if (outputPin.type != GraphPinType::Exec)
                {
                    continue;
                }

                for (const GraphLink& link : graph.links)
                {
                    if (link.outputPinId == outputPin.id)
                    {
                        hasOutgoingExec = true;
                        break;
                    }
                }

                if (hasOutgoingExec)
                {
                    break;
                }
            }

            if (!hasOutgoingExec)
            {
                FlowScriptGraphValidationError error{};
                error.nodeId = node.id;
                error.message = "Event node has no outgoing execution connection";
                outErrors.push_back(static_cast<FlowScriptGraphValidationError&&>(error));
            }
        }
    }

    // Check for nodes with missing required exec inputs
    for (const GraphNode& node : graph.nodes)
    {
        const FlowScriptNodeType type = ParseFlowScriptNodeType(node.type);
        if (IsEventNode(type))
        {
            continue;
        }

        const FlowScriptNodeTypeInfo info = GetFlowScriptNodeTypeInfo(type);
        for (const GraphPin& inputPin : node.inputs)
        {
            if (inputPin.type != GraphPinType::Exec)
            {
                continue;
            }

            bool hasIncomingLink = false;
            for (const GraphLink& link : graph.links)
            {
                if (link.inputPinId == inputPin.id)
                {
                    hasIncomingLink = true;
                    break;
                }
            }

            if (!hasIncomingLink)
            {
                FlowScriptGraphValidationError error{};
                error.nodeId = node.id;
                error.message = "Missing required execution input";
                outErrors.push_back(static_cast<FlowScriptGraphValidationError&&>(error));
            }
        }
    }

    // Check for type mismatches on existing links
    for (const GraphLink& link : graph.links)
    {
        const GraphPin* outputPin = graph.FindPin(link.outputPinId);
        const GraphPin* inputPin = graph.FindPin(link.inputPinId);
        if (outputPin == nullptr || inputPin == nullptr)
        {
            continue;
        }

        if (outputPin->type != inputPin->type)
        {
            FlowScriptGraphValidationError error{};
            error.nodeId = inputPin->nodeId;
            error.message = "Type mismatch on linked pins";
            outErrors.push_back(static_cast<FlowScriptGraphValidationError&&>(error));
        }
    }
}

FlowScriptVariable* FlowScriptGraph::FindVariable(const std::string& name)
{
    for (FlowScriptVariable& variable : variables)
    {
        if (variable.name == name)
        {
            return &variable;
        }
    }

    return nullptr;
}

const FlowScriptVariable* FlowScriptGraph::FindVariable(const std::string& name) const
{
    for (const FlowScriptVariable& variable : variables)
    {
        if (variable.name == name)
        {
            return &variable;
        }
    }

    return nullptr;
}

const char* PinTypeToString(GraphPinType type)
{
    switch (type)
    {
        case GraphPinType::Pose: return "Pose";
        case GraphPinType::Float: return "Float";
        case GraphPinType::Bool: return "Bool";
        case GraphPinType::Int: return "Int";
        case GraphPinType::Trigger: return "Trigger";
        case GraphPinType::Exec: return "Exec";
        case GraphPinType::Vec2: return "Vec2";
        case GraphPinType::Vec3: return "Vec3";
        case GraphPinType::Vec4: return "Vec4";
        case GraphPinType::String: return "String";
        case GraphPinType::Object: return "Object";
        case GraphPinType::AssetID: return "AssetID";
        case GraphPinType::Color: return "Color";
        default: return "Float";
    }
}

} // namespace Genesis::Scene
