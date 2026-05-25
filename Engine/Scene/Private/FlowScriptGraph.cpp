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

void ApplyDefaultPinValue(FlowScriptNodeType type, GraphPin& pin)
{
    if (pin.type == GraphPinType::Rotation)
    {
        pin.pinRotation = Quat::Identity();
    }

    if (pin.name == "Axis" || pin.name == "Up")
    {
        pin.pinVec3 = Vec3::Up();
    }
    else if (pin.name == "Local")
    {
        pin.pinBool = true;
    }
    else if (type == FlowScriptNodeType::SlerpRotation && pin.name == "T")
    {
        pin.pinFloat = 0.5f;
    }
    else if (type == FlowScriptNodeType::MakeRotationQuaternion && pin.name == "W")
    {
        pin.pinFloat = 1.0f;
    }
    else if (pin.name == "N" || pin.name == "Duration" || pin.name == "Max Delta")
    {
        pin.pinFloat = 1.0f;
    }
    else if (pin.name == "Max Degrees Delta")
    {
        pin.pinFloat = 90.0f;
    }
}

GraphNode MakeNode(FlowScriptNodeType type, const Vec2& position)
{
    const FlowScriptNodeTypeInfo info = GetFlowScriptNodeTypeInfo(type);

    GraphNode node{};
    node.id = GenerateGraphId();
    node.type = info.typeId;
    node.name = info.displayName;
    node.position = position;
    node.deletable = true;

    for (const FlowScriptNodePinDef& pinDef : info.inputs)
    {
        GraphPin pin{};
        pin.id = GenerateGraphId();
        pin.name = pinDef.name;
        pin.direction = GraphPinDirection::Input;
        pin.type = pinDef.type;
        pin.nodeId = node.id;
        ApplyDefaultPinValue(type, pin);
        node.inputs.push_back(static_cast<GraphPin&&>(pin));
    }

    for (const FlowScriptNodePinDef& pinDef : info.outputs)
    {
        GraphPin pin{};
        pin.id = GenerateGraphId();
        pin.name = pinDef.name;
        pin.direction = GraphPinDirection::Output;
        pin.type = pinDef.type;
        pin.nodeId = node.id;
        node.outputs.push_back(static_cast<GraphPin&&>(pin));
    }

    return node;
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

        case FlowScriptNodeType::EventFixedUpdate:
            info.typeId = "EventFixedUpdate";
            info.displayName = "Event Fixed Update";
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

        case FlowScriptNodeType::Once:
            info.typeId = "Once";
            info.displayName = "Once";
            info.category = FlowScriptNodeCategory::Flow;
            info.inputs.push_back(MakePin("Enter", GraphPinType::Exec));
            info.inputs.push_back(MakePin("Reset", GraphPinType::Exec));
            info.outputs.push_back(MakePin("Then", GraphPinType::Exec));
            break;

        case FlowScriptNodeType::DoN:
            info.typeId = "DoN";
            info.displayName = "Do N";
            info.category = FlowScriptNodeCategory::Flow;
            info.inputs.push_back(MakePin("Enter", GraphPinType::Exec));
            info.inputs.push_back(MakePin("Reset", GraphPinType::Exec));
            info.inputs.push_back(MakePin("N", GraphPinType::Float));
            info.outputs.push_back(MakePin("Then", GraphPinType::Exec));
            info.outputs.push_back(MakePin("Completed", GraphPinType::Exec));
            break;

        case FlowScriptNodeType::Gate:
            info.typeId = "Gate";
            info.displayName = "Gate";
            info.category = FlowScriptNodeCategory::Flow;
            info.inputs.push_back(MakePin("Enter", GraphPinType::Exec));
            info.inputs.push_back(MakePin("Open", GraphPinType::Exec));
            info.inputs.push_back(MakePin("Close", GraphPinType::Exec));
            info.inputs.push_back(MakePin("Toggle", GraphPinType::Exec));
            info.inputs.push_back(MakePin("Start Closed", GraphPinType::Bool));
            info.outputs.push_back(MakePin("Exit", GraphPinType::Exec));
            break;

        case FlowScriptNodeType::Delay:
            info.typeId = "Delay";
            info.displayName = "Delay";
            info.category = FlowScriptNodeCategory::Flow;
            info.inputs.push_back(MakePin("Enter", GraphPinType::Exec));
            info.inputs.push_back(MakePin("Reset", GraphPinType::Exec));
            info.inputs.push_back(MakePin("Duration", GraphPinType::Float));
            info.outputs.push_back(MakePin("Then", GraphPinType::Exec));
            break;

        case FlowScriptNodeType::Timer:
            info.typeId = "Timer";
            info.displayName = "Timer";
            info.category = FlowScriptNodeCategory::Flow;
            info.inputs.push_back(MakePin("Start", GraphPinType::Exec));
            info.inputs.push_back(MakePin("Stop", GraphPinType::Exec));
            info.inputs.push_back(MakePin("Reset", GraphPinType::Exec));
            info.inputs.push_back(MakePin("Duration", GraphPinType::Float));
            info.inputs.push_back(MakePin("Loop", GraphPinType::Bool));
            info.outputs.push_back(MakePin("Tick", GraphPinType::Exec));
            info.outputs.push_back(MakePin("Finished", GraphPinType::Exec));
            info.outputs.push_back(MakePin("Elapsed", GraphPinType::Float));
            info.outputs.push_back(MakePin("Remaining", GraphPinType::Float));
            info.outputs.push_back(MakePin("Progress", GraphPinType::Float));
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

        case FlowScriptNodeType::MoveTowards:
            info.typeId = "MoveTowards";
            info.displayName = "Move Towards";
            info.category = FlowScriptNodeCategory::Math;
            info.inputs.push_back(MakePin("Current", GraphPinType::Vec3));
            info.inputs.push_back(MakePin("Target", GraphPinType::Vec3));
            info.inputs.push_back(MakePin("Max Delta", GraphPinType::Float));
            info.outputs.push_back(MakePin("Result", GraphPinType::Vec3));
            break;

        case FlowScriptNodeType::RotateTowards:
            info.typeId = "RotateTowards";
            info.displayName = "Rotate Towards";
            info.category = FlowScriptNodeCategory::Math;
            info.inputs.push_back(MakePin("Current", GraphPinType::Rotation));
            info.inputs.push_back(MakePin("Target", GraphPinType::Rotation));
            info.inputs.push_back(MakePin("Max Degrees Delta", GraphPinType::Float));
            info.outputs.push_back(MakePin("Result", GraphPinType::Rotation));
            break;

        case FlowScriptNodeType::ForwardVector:
            info.typeId = "ForwardVector";
            info.displayName = "Forward Vector";
            info.category = FlowScriptNodeCategory::Math;
            info.outputs.push_back(MakePin("Vector", GraphPinType::Vec3));
            break;

        case FlowScriptNodeType::RightVector:
            info.typeId = "RightVector";
            info.displayName = "Right Vector";
            info.category = FlowScriptNodeCategory::Math;
            info.outputs.push_back(MakePin("Vector", GraphPinType::Vec3));
            break;

        case FlowScriptNodeType::UpVector:
            info.typeId = "UpVector";
            info.displayName = "Up Vector";
            info.category = FlowScriptNodeCategory::Math;
            info.outputs.push_back(MakePin("Vector", GraphPinType::Vec3));
            break;

        case FlowScriptNodeType::GetPosition:
            info.typeId = "GetPosition";
            info.displayName = "Get Position";
            info.category = FlowScriptNodeCategory::Entity;
            info.inputs.push_back(MakePin("Entity", GraphPinType::Object));
            info.inputs.push_back(MakePin("Local", GraphPinType::Bool));
            info.outputs.push_back(MakePin("Position", GraphPinType::Vec3));
            break;

        case FlowScriptNodeType::SetPosition:
            info.typeId = "SetPosition";
            info.displayName = "Set Position";
            info.category = FlowScriptNodeCategory::Entity;
            info.inputs.push_back(MakePin("Exec", GraphPinType::Exec));
            info.inputs.push_back(MakePin("Entity", GraphPinType::Object));
            info.inputs.push_back(MakePin("Position", GraphPinType::Vec3));
            info.inputs.push_back(MakePin("Local", GraphPinType::Bool));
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

        case FlowScriptNodeType::GetAnimatorFloat:
            info.typeId = "GetAnimatorFloat";
            info.displayName = "Get Animator Float";
            info.category = FlowScriptNodeCategory::Animator;
            info.inputs.push_back(MakePin("Parameter Name", GraphPinType::String));
            info.outputs.push_back(MakePin("Value", GraphPinType::Float));
            break;

        case FlowScriptNodeType::GetAnimatorInt:
            info.typeId = "GetAnimatorInt";
            info.displayName = "Get Animator Int";
            info.category = FlowScriptNodeCategory::Animator;
            info.inputs.push_back(MakePin("Parameter Name", GraphPinType::String));
            info.outputs.push_back(MakePin("Value", GraphPinType::Float));
            break;

        case FlowScriptNodeType::GetAnimatorBool:
            info.typeId = "GetAnimatorBool";
            info.displayName = "Get Animator Bool";
            info.category = FlowScriptNodeCategory::Animator;
            info.inputs.push_back(MakePin("Parameter Name", GraphPinType::String));
            info.outputs.push_back(MakePin("Value", GraphPinType::Bool));
            break;

        case FlowScriptNodeType::SetAnimatorFloat:
            info.typeId = "SetAnimatorFloat";
            info.displayName = "Set Animator Float";
            info.category = FlowScriptNodeCategory::Animator;
            info.inputs.push_back(MakePin("Exec", GraphPinType::Exec));
            info.inputs.push_back(MakePin("Parameter Name", GraphPinType::String));
            info.inputs.push_back(MakePin("Value", GraphPinType::Float));
            info.outputs.push_back(MakePin("Exec", GraphPinType::Exec));
            break;

        case FlowScriptNodeType::SetAnimatorInt:
            info.typeId = "SetAnimatorInt";
            info.displayName = "Set Animator Int";
            info.category = FlowScriptNodeCategory::Animator;
            info.inputs.push_back(MakePin("Exec", GraphPinType::Exec));
            info.inputs.push_back(MakePin("Parameter Name", GraphPinType::String));
            info.inputs.push_back(MakePin("Value", GraphPinType::Float));
            info.outputs.push_back(MakePin("Exec", GraphPinType::Exec));
            break;

        case FlowScriptNodeType::SetAnimatorBool:
            info.typeId = "SetAnimatorBool";
            info.displayName = "Set Animator Bool";
            info.category = FlowScriptNodeCategory::Animator;
            info.inputs.push_back(MakePin("Exec", GraphPinType::Exec));
            info.inputs.push_back(MakePin("Parameter Name", GraphPinType::String));
            info.inputs.push_back(MakePin("Value", GraphPinType::Bool));
            info.outputs.push_back(MakePin("Exec", GraphPinType::Exec));
            break;

        case FlowScriptNodeType::SetAnimatorTrigger:
            info.typeId = "SetAnimatorTrigger";
            info.displayName = "Set Animator Trigger";
            info.category = FlowScriptNodeCategory::Animator;
            info.inputs.push_back(MakePin("Exec", GraphPinType::Exec));
            info.inputs.push_back(MakePin("Parameter Name", GraphPinType::String));
            info.outputs.push_back(MakePin("Exec", GraphPinType::Exec));
            break;

        case FlowScriptNodeType::AnimatorParameterName:
            info.typeId = "AnimatorParameterName";
            info.displayName = "Param Name";
            info.category = FlowScriptNodeCategory::Animator;
            info.outputs.push_back(MakePin("Name", GraphPinType::String));
            break;

        case FlowScriptNodeType::GetInputActionValue:
            info.typeId = "GetInputActionValue";
            info.displayName = "Get Input Action Value";
            info.category = FlowScriptNodeCategory::Input;
            info.inputs.push_back(MakePin("Action Name", GraphPinType::String));
            info.outputs.push_back(MakePin("Value", GraphPinType::Float));
            break;

        case FlowScriptNodeType::GetInputActionPressed:
            info.typeId = "GetInputActionPressed";
            info.displayName = "Get Input Action Pressed";
            info.category = FlowScriptNodeCategory::Input;
            info.inputs.push_back(MakePin("Action Name", GraphPinType::String));
            info.outputs.push_back(MakePin("Pressed", GraphPinType::Bool));
            break;

        case FlowScriptNodeType::GetInputActionHeld:
            info.typeId = "GetInputActionHeld";
            info.displayName = "Get Input Action Held";
            info.category = FlowScriptNodeCategory::Input;
            info.inputs.push_back(MakePin("Action Name", GraphPinType::String));
            info.outputs.push_back(MakePin("Held", GraphPinType::Bool));
            break;

        case FlowScriptNodeType::SetCharacterScriptDriven:
            info.typeId = "SetCharacterScriptDriven";
            info.displayName = "Set Script Driven";
            info.category = FlowScriptNodeCategory::Character;
            info.inputs.push_back(MakePin("Exec", GraphPinType::Exec));
            info.inputs.push_back(MakePin("Enabled", GraphPinType::Bool));
            info.outputs.push_back(MakePin("Exec", GraphPinType::Exec));
            break;

        case FlowScriptNodeType::SetCharacterMoveInput:
            info.typeId = "SetCharacterMoveInput";
            info.displayName = "Set Move Input";
            info.category = FlowScriptNodeCategory::Character;
            info.inputs.push_back(MakePin("Exec", GraphPinType::Exec));
            info.inputs.push_back(MakePin("Forward", GraphPinType::Float));
            info.inputs.push_back(MakePin("Right", GraphPinType::Float));
            info.outputs.push_back(MakePin("Exec", GraphPinType::Exec));
            break;

        case FlowScriptNodeType::CharacterJump:
            info.typeId = "CharacterJump";
            info.displayName = "Character Jump";
            info.category = FlowScriptNodeCategory::Character;
            info.inputs.push_back(MakePin("Exec", GraphPinType::Exec));
            info.outputs.push_back(MakePin("Exec", GraphPinType::Exec));
            break;

        case FlowScriptNodeType::GetCharacterGrounded:
            info.typeId = "GetCharacterGrounded";
            info.displayName = "Is Grounded";
            info.category = FlowScriptNodeCategory::Character;
            info.outputs.push_back(MakePin("Grounded", GraphPinType::Bool));
            break;

        case FlowScriptNodeType::SetCharacterMoveSpeed:
            info.typeId = "SetCharacterMoveSpeed";
            info.displayName = "Set Move Speed";
            info.category = FlowScriptNodeCategory::Character;
            info.inputs.push_back(MakePin("Exec", GraphPinType::Exec));
            info.inputs.push_back(MakePin("Speed", GraphPinType::Float));
            info.outputs.push_back(MakePin("Exec", GraphPinType::Exec));
            break;

        case FlowScriptNodeType::SetCharacterJumpImpulse:
            info.typeId = "SetCharacterJumpImpulse";
            info.displayName = "Set Jump Impulse";
            info.category = FlowScriptNodeCategory::Character;
            info.inputs.push_back(MakePin("Exec", GraphPinType::Exec));
            info.inputs.push_back(MakePin("Impulse", GraphPinType::Float));
            info.outputs.push_back(MakePin("Exec", GraphPinType::Exec));
            break;

        case FlowScriptNodeType::ClampInputVector:
            info.typeId = "ClampInputVector";
            info.displayName = "Clamp Input Vector";
            info.category = FlowScriptNodeCategory::Math;
            info.inputs.push_back(MakePin("Forward", GraphPinType::Float));
            info.inputs.push_back(MakePin("Right", GraphPinType::Float));
            info.inputs.push_back(MakePin("Max Length", GraphPinType::Float));
            info.outputs.push_back(MakePin("Forward", GraphPinType::Float));
            info.outputs.push_back(MakePin("Right", GraphPinType::Float));
            info.outputs.push_back(MakePin("Magnitude", GraphPinType::Float));
            break;

        case FlowScriptNodeType::BreakVector:
            info.typeId = "BreakVector";
            info.displayName = "Break Vector";
            info.category = FlowScriptNodeCategory::Math;
            info.inputs.push_back(MakePin("Vector", GraphPinType::Vec3));
            info.outputs.push_back(MakePin("X", GraphPinType::Float));
            info.outputs.push_back(MakePin("Y", GraphPinType::Float));
            info.outputs.push_back(MakePin("Z", GraphPinType::Float));
            break;

        case FlowScriptNodeType::MakeVector:
            info.typeId = "MakeVector";
            info.displayName = "Make Vector";
            info.category = FlowScriptNodeCategory::Math;
            info.inputs.push_back(MakePin("X", GraphPinType::Float));
            info.inputs.push_back(MakePin("Y", GraphPinType::Float));
            info.inputs.push_back(MakePin("Z", GraphPinType::Float));
            info.outputs.push_back(MakePin("Vector", GraphPinType::Vec3));
            break;

        case FlowScriptNodeType::BreakRotation:
            info.typeId = "BreakRotation";
            info.displayName = "Break Rotation";
            info.category = FlowScriptNodeCategory::Math;
            info.inputs.push_back(MakePin("Rotation", GraphPinType::Vec3));
            info.outputs.push_back(MakePin("X", GraphPinType::Float));
            info.outputs.push_back(MakePin("Y", GraphPinType::Float));
            info.outputs.push_back(MakePin("Z", GraphPinType::Float));
            break;

        case FlowScriptNodeType::MakeRotation:
            info.typeId = "MakeRotation";
            info.displayName = "Make Rotation";
            info.category = FlowScriptNodeCategory::Math;
            info.inputs.push_back(MakePin("X", GraphPinType::Float));
            info.inputs.push_back(MakePin("Y", GraphPinType::Float));
            info.inputs.push_back(MakePin("Z", GraphPinType::Float));
            info.outputs.push_back(MakePin("Rotation", GraphPinType::Vec3));
            break;

        case FlowScriptNodeType::RotateEntityAroundAxis:
            info.typeId = "RotateEntityAroundAxis";
            info.displayName = "Rotate Entity Around Axis";
            info.category = FlowScriptNodeCategory::Entity;
            info.inputs.push_back(MakePin("Exec", GraphPinType::Exec));
            info.inputs.push_back(MakePin("Entity", GraphPinType::Object));
            info.inputs.push_back(MakePin("Axis", GraphPinType::Vec3));
            info.inputs.push_back(MakePin("Angle Degrees", GraphPinType::Float));
            info.inputs.push_back(MakePin("Local", GraphPinType::Bool));
            info.outputs.push_back(MakePin("Exec", GraphPinType::Exec));
            break;

        case FlowScriptNodeType::AddLocalRotation:
            info.typeId = "AddLocalRotation";
            info.displayName = "Add Local Rotation";
            info.category = FlowScriptNodeCategory::Entity;
            info.inputs.push_back(MakePin("Exec", GraphPinType::Exec));
            info.inputs.push_back(MakePin("Entity", GraphPinType::Object));
            info.inputs.push_back(MakePin("Delta Rotation", GraphPinType::Rotation));
            info.outputs.push_back(MakePin("Exec", GraphPinType::Exec));
            break;

        case FlowScriptNodeType::AddWorldRotation:
            info.typeId = "AddWorldRotation";
            info.displayName = "Add World Rotation";
            info.category = FlowScriptNodeCategory::Entity;
            info.inputs.push_back(MakePin("Exec", GraphPinType::Exec));
            info.inputs.push_back(MakePin("Entity", GraphPinType::Object));
            info.inputs.push_back(MakePin("Delta Rotation", GraphPinType::Rotation));
            info.outputs.push_back(MakePin("Exec", GraphPinType::Exec));
            break;

        case FlowScriptNodeType::GetRotationQuaternion:
            info.typeId = "GetRotationQuaternion";
            info.displayName = "Get Rotation Quaternion";
            info.category = FlowScriptNodeCategory::Entity;
            info.inputs.push_back(MakePin("Entity", GraphPinType::Object));
            info.inputs.push_back(MakePin("Local", GraphPinType::Bool));
            info.outputs.push_back(MakePin("Rotation", GraphPinType::Rotation));
            break;

        case FlowScriptNodeType::SetRotationQuaternion:
            info.typeId = "SetRotationQuaternion";
            info.displayName = "Set Rotation Quaternion";
            info.category = FlowScriptNodeCategory::Entity;
            info.inputs.push_back(MakePin("Exec", GraphPinType::Exec));
            info.inputs.push_back(MakePin("Entity", GraphPinType::Object));
            info.inputs.push_back(MakePin("Rotation", GraphPinType::Rotation));
            info.inputs.push_back(MakePin("Local", GraphPinType::Bool));
            info.outputs.push_back(MakePin("Exec", GraphPinType::Exec));
            break;

        case FlowScriptNodeType::MakeQuaternionFromAxisAngle:
            info.typeId = "MakeQuaternionFromAxisAngle";
            info.displayName = "Make Quaternion From Axis Angle";
            info.category = FlowScriptNodeCategory::Math;
            info.inputs.push_back(MakePin("Axis", GraphPinType::Vec3));
            info.inputs.push_back(MakePin("Angle Degrees", GraphPinType::Float));
            info.outputs.push_back(MakePin("Rotation", GraphPinType::Rotation));
            break;

        case FlowScriptNodeType::MakeQuaternionFromEuler:
            info.typeId = "MakeQuaternionFromEuler";
            info.displayName = "Make Quaternion From Euler";
            info.category = FlowScriptNodeCategory::Math;
            info.inputs.push_back(MakePin("Euler Degrees", GraphPinType::Vec3));
            info.outputs.push_back(MakePin("Rotation", GraphPinType::Rotation));
            break;

        case FlowScriptNodeType::QuaternionMultiply:
            info.typeId = "QuaternionMultiply";
            info.displayName = "Quaternion Multiply";
            info.category = FlowScriptNodeCategory::Math;
            info.inputs.push_back(MakePin("A", GraphPinType::Rotation));
            info.inputs.push_back(MakePin("B", GraphPinType::Rotation));
            info.outputs.push_back(MakePin("Result", GraphPinType::Rotation));
            break;

        case FlowScriptNodeType::NormalizeQuaternion:
            info.typeId = "NormalizeQuaternion";
            info.displayName = "Normalize Quaternion";
            info.category = FlowScriptNodeCategory::Math;
            info.inputs.push_back(MakePin("Rotation", GraphPinType::Rotation));
            info.outputs.push_back(MakePin("Result", GraphPinType::Rotation));
            break;

        case FlowScriptNodeType::BreakRotationQuaternion:
            info.typeId = "BreakRotationQuaternion";
            info.displayName = "Break Rotation Quaternion";
            info.category = FlowScriptNodeCategory::Math;
            info.inputs.push_back(MakePin("Rotation", GraphPinType::Rotation));
            info.outputs.push_back(MakePin("X", GraphPinType::Float));
            info.outputs.push_back(MakePin("Y", GraphPinType::Float));
            info.outputs.push_back(MakePin("Z", GraphPinType::Float));
            info.outputs.push_back(MakePin("W", GraphPinType::Float));
            break;

        case FlowScriptNodeType::MakeRotationQuaternion:
            info.typeId = "MakeRotationQuaternion";
            info.displayName = "Make Rotation Quaternion";
            info.category = FlowScriptNodeCategory::Math;
            info.inputs.push_back(MakePin("X", GraphPinType::Float));
            info.inputs.push_back(MakePin("Y", GraphPinType::Float));
            info.inputs.push_back(MakePin("Z", GraphPinType::Float));
            info.inputs.push_back(MakePin("W", GraphPinType::Float));
            info.outputs.push_back(MakePin("Rotation", GraphPinType::Rotation));
            break;

        case FlowScriptNodeType::SlerpRotation:
            info.typeId = "SlerpRotation";
            info.displayName = "Slerp Rotation";
            info.category = FlowScriptNodeCategory::Math;
            info.inputs.push_back(MakePin("A", GraphPinType::Rotation));
            info.inputs.push_back(MakePin("B", GraphPinType::Rotation));
            info.inputs.push_back(MakePin("T", GraphPinType::Float));
            info.outputs.push_back(MakePin("Result", GraphPinType::Rotation));
            break;

        case FlowScriptNodeType::LookAtRotation:
            info.typeId = "LookAtRotation";
            info.displayName = "Look At Rotation";
            info.category = FlowScriptNodeCategory::Math;
            info.inputs.push_back(MakePin("From", GraphPinType::Vec3));
            info.inputs.push_back(MakePin("Target", GraphPinType::Vec3));
            info.inputs.push_back(MakePin("Up", GraphPinType::Vec3));
            info.outputs.push_back(MakePin("Rotation", GraphPinType::Rotation));
            break;

        case FlowScriptNodeType::GetRotation:
            info.typeId = "GetRotation";
            info.displayName = "Get Rotation Euler";
            info.category = FlowScriptNodeCategory::Entity;
            info.inputs.push_back(MakePin("Entity", GraphPinType::Object));
            info.inputs.push_back(MakePin("Local", GraphPinType::Bool));
            info.outputs.push_back(MakePin("Rotation", GraphPinType::Vec3));
            break;

        case FlowScriptNodeType::SetRotation:
            info.typeId = "SetRotation";
            info.displayName = "Set Rotation Euler";
            info.category = FlowScriptNodeCategory::Entity;
            info.inputs.push_back(MakePin("Exec", GraphPinType::Exec));
            info.inputs.push_back(MakePin("Entity", GraphPinType::Object));
            info.inputs.push_back(MakePin("Rotation", GraphPinType::Vec3));
            info.inputs.push_back(MakePin("Local", GraphPinType::Bool));
            info.outputs.push_back(MakePin("Exec", GraphPinType::Exec));
            break;

        case FlowScriptNodeType::GetScale:
            info.typeId = "GetScale";
            info.displayName = "Get Scale";
            info.category = FlowScriptNodeCategory::Entity;
            info.inputs.push_back(MakePin("Entity", GraphPinType::Object));
            info.inputs.push_back(MakePin("Local", GraphPinType::Bool));
            info.outputs.push_back(MakePin("Scale", GraphPinType::Vec3));
            break;

        case FlowScriptNodeType::SetScale:
            info.typeId = "SetScale";
            info.displayName = "Set Scale";
            info.category = FlowScriptNodeCategory::Entity;
            info.inputs.push_back(MakePin("Exec", GraphPinType::Exec));
            info.inputs.push_back(MakePin("Entity", GraphPinType::Object));
            info.inputs.push_back(MakePin("Scale", GraphPinType::Vec3));
            info.inputs.push_back(MakePin("Local", GraphPinType::Bool));
            info.outputs.push_back(MakePin("Exec", GraphPinType::Exec));
            break;

        case FlowScriptNodeType::Self:
            info.typeId = "Self";
            info.displayName = "Self";
            info.category = FlowScriptNodeCategory::Entity;
            info.outputs.push_back(MakePin("Entity", GraphPinType::Object));
            break;

        case FlowScriptNodeType::GetEntityByTag:
            info.typeId = "GetEntityByTag";
            info.displayName = "Get Entity By Tag";
            info.category = FlowScriptNodeCategory::Entity;
            info.inputs.push_back(MakePin("Tag Name", GraphPinType::String));
            info.outputs.push_back(MakePin("Entity", GraphPinType::Object));
            break;

        case FlowScriptNodeType::GetLocalForward:
            info.typeId = "GetLocalForward";
            info.displayName = "Get Local Forward";
            info.category = FlowScriptNodeCategory::Entity;
            info.inputs.push_back(MakePin("Entity", GraphPinType::Object));
            info.outputs.push_back(MakePin("Vector", GraphPinType::Vec3));
            break;

        case FlowScriptNodeType::GetLocalRight:
            info.typeId = "GetLocalRight";
            info.displayName = "Get Local Right";
            info.category = FlowScriptNodeCategory::Entity;
            info.inputs.push_back(MakePin("Entity", GraphPinType::Object));
            info.outputs.push_back(MakePin("Vector", GraphPinType::Vec3));
            break;

        case FlowScriptNodeType::GetLocalUp:
            info.typeId = "GetLocalUp";
            info.displayName = "Get Local Up";
            info.category = FlowScriptNodeCategory::Entity;
            info.inputs.push_back(MakePin("Entity", GraphPinType::Object));
            info.outputs.push_back(MakePin("Vector", GraphPinType::Vec3));
            break;

        case FlowScriptNodeType::GetWorldForward:
            info.typeId = "GetWorldForward";
            info.displayName = "Get World Forward";
            info.category = FlowScriptNodeCategory::Entity;
            info.inputs.push_back(MakePin("Entity", GraphPinType::Object));
            info.outputs.push_back(MakePin("Vector", GraphPinType::Vec3));
            break;

        case FlowScriptNodeType::GetWorldRight:
            info.typeId = "GetWorldRight";
            info.displayName = "Get World Right";
            info.category = FlowScriptNodeCategory::Entity;
            info.inputs.push_back(MakePin("Entity", GraphPinType::Object));
            info.outputs.push_back(MakePin("Vector", GraphPinType::Vec3));
            break;

        case FlowScriptNodeType::GetWorldUp:
            info.typeId = "GetWorldUp";
            info.displayName = "Get World Up";
            info.category = FlowScriptNodeCategory::Entity;
            info.inputs.push_back(MakePin("Entity", GraphPinType::Object));
            info.outputs.push_back(MakePin("Vector", GraphPinType::Vec3));
            break;

        case FlowScriptNodeType::DeltaTime:
            info.typeId = "DeltaTime";
            info.displayName = "Delta Time";
            info.category = FlowScriptNodeCategory::Time;
            info.outputs.push_back(MakePin("Seconds", GraphPinType::Float));
            break;

        case FlowScriptNodeType::FixedDeltaTime:
            info.typeId = "FixedDeltaTime";
            info.displayName = "Fixed Delta Time";
            info.category = FlowScriptNodeCategory::Time;
            info.outputs.push_back(MakePin("Seconds", GraphPinType::Float));
            break;

        case FlowScriptNodeType::ElapsedTime:
            info.typeId = "ElapsedTime";
            info.displayName = "Elapsed Time";
            info.category = FlowScriptNodeCategory::Time;
            info.outputs.push_back(MakePin("Seconds", GraphPinType::Float));
            break;

        case FlowScriptNodeType::FrameCount:
            info.typeId = "FrameCount";
            info.displayName = "Frame Count";
            info.category = FlowScriptNodeCategory::Time;
            info.outputs.push_back(MakePin("Count", GraphPinType::Float));
            break;

        case FlowScriptNodeType::FixedTickCount:
            info.typeId = "FixedTickCount";
            info.displayName = "Fixed Tick Count";
            info.category = FlowScriptNodeCategory::Time;
            info.outputs.push_back(MakePin("Count", GraphPinType::Float));
            break;

        case FlowScriptNodeType::PrintString:
            info.typeId = "PrintString";
            info.displayName = "Print String";
            info.category = FlowScriptNodeCategory::Debug;
            info.inputs.push_back(MakePin("Exec", GraphPinType::Exec));
            info.inputs.push_back(MakePin("String", GraphPinType::String));
            info.outputs.push_back(MakePin("Exec", GraphPinType::Exec));
            break;

        case FlowScriptNodeType::FlipFlop:
            info.typeId = "FlipFlop";
            info.displayName = "Flip Flop";
            info.category = FlowScriptNodeCategory::Flow;
            info.inputs.push_back(MakePin("Enter", GraphPinType::Exec));
            info.outputs.push_back(MakePin("A", GraphPinType::Exec));
            info.outputs.push_back(MakePin("B", GraphPinType::Exec));
            info.outputs.push_back(MakePin("Is A", GraphPinType::Bool));
            break;

        case FlowScriptNodeType::ForLoop:
            info.typeId = "ForLoop";
            info.displayName = "For Loop";
            info.category = FlowScriptNodeCategory::Flow;
            info.inputs.push_back(MakePin("Exec", GraphPinType::Exec));
            info.inputs.push_back(MakePin("Start", GraphPinType::Float));
            info.inputs.push_back(MakePin("End", GraphPinType::Float));
            info.outputs.push_back(MakePin("Loop Body", GraphPinType::Exec));
            info.outputs.push_back(MakePin("Index", GraphPinType::Float));
            info.outputs.push_back(MakePin("Completed", GraphPinType::Exec));
            break;

        case FlowScriptNodeType::Abs:
            info.typeId = "Abs";
            info.displayName = "Abs";
            info.category = FlowScriptNodeCategory::Math;
            info.inputs.push_back(MakePin("X", GraphPinType::Float));
            info.outputs.push_back(MakePin("Result", GraphPinType::Float));
            break;

        case FlowScriptNodeType::Min:
            info.typeId = "Min";
            info.displayName = "Min";
            info.category = FlowScriptNodeCategory::Math;
            info.inputs.push_back(MakePin("A", GraphPinType::Float));
            info.inputs.push_back(MakePin("B", GraphPinType::Float));
            info.outputs.push_back(MakePin("Result", GraphPinType::Float));
            break;

        case FlowScriptNodeType::Max:
            info.typeId = "Max";
            info.displayName = "Max";
            info.category = FlowScriptNodeCategory::Math;
            info.inputs.push_back(MakePin("A", GraphPinType::Float));
            info.inputs.push_back(MakePin("B", GraphPinType::Float));
            info.outputs.push_back(MakePin("Result", GraphPinType::Float));
            break;

        case FlowScriptNodeType::Clamp:
            info.typeId = "Clamp";
            info.displayName = "Clamp";
            info.category = FlowScriptNodeCategory::Math;
            info.inputs.push_back(MakePin("Value", GraphPinType::Float));
            info.inputs.push_back(MakePin("Min", GraphPinType::Float));
            info.inputs.push_back(MakePin("Max", GraphPinType::Float));
            info.outputs.push_back(MakePin("Result", GraphPinType::Float));
            break;

        case FlowScriptNodeType::Sin:
            info.typeId = "Sin";
            info.displayName = "Sin";
            info.category = FlowScriptNodeCategory::Math;
            info.inputs.push_back(MakePin("Degrees", GraphPinType::Float));
            info.outputs.push_back(MakePin("Result", GraphPinType::Float));
            break;

        case FlowScriptNodeType::Cos:
            info.typeId = "Cos";
            info.displayName = "Cos";
            info.category = FlowScriptNodeCategory::Math;
            info.inputs.push_back(MakePin("Degrees", GraphPinType::Float));
            info.outputs.push_back(MakePin("Result", GraphPinType::Float));
            break;

        case FlowScriptNodeType::Sqrt:
            info.typeId = "Sqrt";
            info.displayName = "Sqrt";
            info.category = FlowScriptNodeCategory::Math;
            info.inputs.push_back(MakePin("X", GraphPinType::Float));
            info.outputs.push_back(MakePin("Result", GraphPinType::Float));
            break;

        case FlowScriptNodeType::Pow:
            info.typeId = "Pow";
            info.displayName = "Pow";
            info.category = FlowScriptNodeCategory::Math;
            info.inputs.push_back(MakePin("Base", GraphPinType::Float));
            info.inputs.push_back(MakePin("Exp", GraphPinType::Float));
            info.outputs.push_back(MakePin("Result", GraphPinType::Float));
            break;

        case FlowScriptNodeType::Modulo:
            info.typeId = "Modulo";
            info.displayName = "Modulo";
            info.category = FlowScriptNodeCategory::Math;
            info.inputs.push_back(MakePin("A", GraphPinType::Float));
            info.inputs.push_back(MakePin("B", GraphPinType::Float));
            info.outputs.push_back(MakePin("Result", GraphPinType::Float));
            break;

        case FlowScriptNodeType::Round:
            info.typeId = "Round";
            info.displayName = "Round";
            info.category = FlowScriptNodeCategory::Math;
            info.inputs.push_back(MakePin("X", GraphPinType::Float));
            info.outputs.push_back(MakePin("Result", GraphPinType::Float));
            break;

        case FlowScriptNodeType::Floor:
            info.typeId = "Floor";
            info.displayName = "Floor";
            info.category = FlowScriptNodeCategory::Math;
            info.inputs.push_back(MakePin("X", GraphPinType::Float));
            info.outputs.push_back(MakePin("Result", GraphPinType::Float));
            break;

        case FlowScriptNodeType::Ceil:
            info.typeId = "Ceil";
            info.displayName = "Ceil";
            info.category = FlowScriptNodeCategory::Math;
            info.inputs.push_back(MakePin("X", GraphPinType::Float));
            info.outputs.push_back(MakePin("Result", GraphPinType::Float));
            break;

        case FlowScriptNodeType::NegateFloat:
            info.typeId = "NegateFloat";
            info.displayName = "Negate";
            info.category = FlowScriptNodeCategory::Math;
            info.inputs.push_back(MakePin("X", GraphPinType::Float));
            info.outputs.push_back(MakePin("Result", GraphPinType::Float));
            break;

        case FlowScriptNodeType::AddVector:
            info.typeId = "AddVector";
            info.displayName = "Add Vector";
            info.category = FlowScriptNodeCategory::Math;
            info.inputs.push_back(MakePin("A", GraphPinType::Vec3));
            info.inputs.push_back(MakePin("B", GraphPinType::Vec3));
            info.outputs.push_back(MakePin("Result", GraphPinType::Vec3));
            break;

        case FlowScriptNodeType::SubtractVector:
            info.typeId = "SubtractVector";
            info.displayName = "Subtract Vector";
            info.category = FlowScriptNodeCategory::Math;
            info.inputs.push_back(MakePin("A", GraphPinType::Vec3));
            info.inputs.push_back(MakePin("B", GraphPinType::Vec3));
            info.outputs.push_back(MakePin("Result", GraphPinType::Vec3));
            break;

        case FlowScriptNodeType::ScaleVector:
            info.typeId = "ScaleVector";
            info.displayName = "Scale Vector";
            info.category = FlowScriptNodeCategory::Math;
            info.inputs.push_back(MakePin("Vector", GraphPinType::Vec3));
            info.inputs.push_back(MakePin("Scale", GraphPinType::Float));
            info.outputs.push_back(MakePin("Result", GraphPinType::Vec3));
            break;

        case FlowScriptNodeType::NegateVector:
            info.typeId = "NegateVector";
            info.displayName = "Negate Vector";
            info.category = FlowScriptNodeCategory::Math;
            info.inputs.push_back(MakePin("Vector", GraphPinType::Vec3));
            info.outputs.push_back(MakePin("Result", GraphPinType::Vec3));
            break;

        case FlowScriptNodeType::LerpVector:
            info.typeId = "LerpVector";
            info.displayName = "Lerp Vector";
            info.category = FlowScriptNodeCategory::Math;
            info.inputs.push_back(MakePin("A", GraphPinType::Vec3));
            info.inputs.push_back(MakePin("B", GraphPinType::Vec3));
            info.inputs.push_back(MakePin("T", GraphPinType::Float));
            info.outputs.push_back(MakePin("Result", GraphPinType::Vec3));
            break;

        case FlowScriptNodeType::Dot:
            info.typeId = "Dot";
            info.displayName = "Dot Product";
            info.category = FlowScriptNodeCategory::Math;
            info.inputs.push_back(MakePin("A", GraphPinType::Vec3));
            info.inputs.push_back(MakePin("B", GraphPinType::Vec3));
            info.outputs.push_back(MakePin("Result", GraphPinType::Float));
            break;

        case FlowScriptNodeType::Cross:
            info.typeId = "Cross";
            info.displayName = "Cross Product";
            info.category = FlowScriptNodeCategory::Math;
            info.inputs.push_back(MakePin("A", GraphPinType::Vec3));
            info.inputs.push_back(MakePin("B", GraphPinType::Vec3));
            info.outputs.push_back(MakePin("Result", GraphPinType::Vec3));
            break;

        case FlowScriptNodeType::VectorLength:
            info.typeId = "VectorLength";
            info.displayName = "Vector Length";
            info.category = FlowScriptNodeCategory::Math;
            info.inputs.push_back(MakePin("Vector", GraphPinType::Vec3));
            info.outputs.push_back(MakePin("Length", GraphPinType::Float));
            break;

        case FlowScriptNodeType::Distance:
            info.typeId = "Distance";
            info.displayName = "Distance";
            info.category = FlowScriptNodeCategory::Math;
            info.inputs.push_back(MakePin("A", GraphPinType::Vec3));
            info.inputs.push_back(MakePin("B", GraphPinType::Vec3));
            info.outputs.push_back(MakePin("Distance", GraphPinType::Float));
            break;

        case FlowScriptNodeType::NormalizeVector:
            info.typeId = "NormalizeVector";
            info.displayName = "Normalize Vector";
            info.category = FlowScriptNodeCategory::Math;
            info.inputs.push_back(MakePin("Vector", GraphPinType::Vec3));
            info.outputs.push_back(MakePin("Result", GraphPinType::Vec3));
            break;

        case FlowScriptNodeType::QuaternionInverse:
            info.typeId = "QuaternionInverse";
            info.displayName = "Quaternion Inverse";
            info.category = FlowScriptNodeCategory::Math;
            info.inputs.push_back(MakePin("Rotation", GraphPinType::Rotation));
            info.outputs.push_back(MakePin("Result", GraphPinType::Rotation));
            break;

        case FlowScriptNodeType::LiteralInt:
            info.typeId = "LiteralInt";
            info.displayName = "Int";
            info.category = FlowScriptNodeCategory::Literal;
            info.outputs.push_back(MakePin("Value", GraphPinType::Float));
            break;

        case FlowScriptNodeType::FloatToInt:
            info.typeId = "FloatToInt";
            info.displayName = "Float To Int";
            info.category = FlowScriptNodeCategory::Math;
            info.inputs.push_back(MakePin("Value", GraphPinType::Float));
            info.outputs.push_back(MakePin("Result", GraphPinType::Float));
            break;

        case FlowScriptNodeType::IntToFloat:
            info.typeId = "IntToFloat";
            info.displayName = "Int To Float";
            info.category = FlowScriptNodeCategory::Math;
            info.inputs.push_back(MakePin("Value", GraphPinType::Float));
            info.outputs.push_back(MakePin("Result", GraphPinType::Float));
            break;

        case FlowScriptNodeType::BoolToFloat:
            info.typeId = "BoolToFloat";
            info.displayName = "Bool To Float";
            info.category = FlowScriptNodeCategory::Math;
            info.inputs.push_back(MakePin("Value", GraphPinType::Bool));
            info.outputs.push_back(MakePin("Result", GraphPinType::Float));
            break;

        case FlowScriptNodeType::AppendString:
            info.typeId = "AppendString";
            info.displayName = "Append String";
            info.category = FlowScriptNodeCategory::Debug;
            info.inputs.push_back(MakePin("A", GraphPinType::String));
            info.inputs.push_back(MakePin("B", GraphPinType::String));
            info.outputs.push_back(MakePin("Result", GraphPinType::String));
            break;

        case FlowScriptNodeType::FloatToString:
            info.typeId = "FloatToString";
            info.displayName = "Float To String";
            info.category = FlowScriptNodeCategory::Debug;
            info.inputs.push_back(MakePin("Value", GraphPinType::Float));
            info.outputs.push_back(MakePin("Result", GraphPinType::String));
            break;

        case FlowScriptNodeType::SetEntityActive:
            info.typeId = "SetEntityActive";
            info.displayName = "Set Entity Active";
            info.category = FlowScriptNodeCategory::Entity;
            info.inputs.push_back(MakePin("Exec", GraphPinType::Exec));
            info.inputs.push_back(MakePin("Entity", GraphPinType::Object));
            info.inputs.push_back(MakePin("Active", GraphPinType::Bool));
            info.outputs.push_back(MakePin("Exec", GraphPinType::Exec));
            break;

        case FlowScriptNodeType::GetEntityActive:
            info.typeId = "GetEntityActive";
            info.displayName = "Get Entity Active";
            info.category = FlowScriptNodeCategory::Entity;
            info.inputs.push_back(MakePin("Entity", GraphPinType::Object));
            info.outputs.push_back(MakePin("Active", GraphPinType::Bool));
            break;

        case FlowScriptNodeType::GetEntityByName:
            info.typeId = "GetEntityByName";
            info.displayName = "Get Entity By Name";
            info.category = FlowScriptNodeCategory::Entity;
            info.inputs.push_back(MakePin("Name", GraphPinType::String));
            info.outputs.push_back(MakePin("Entity", GraphPinType::Object));
            break;

        case FlowScriptNodeType::GetParentEntity:
            info.typeId = "GetParentEntity";
            info.displayName = "Get Parent Entity";
            info.category = FlowScriptNodeCategory::Entity;
            info.inputs.push_back(MakePin("Entity", GraphPinType::Object));
            info.outputs.push_back(MakePin("Parent", GraphPinType::Object));
            break;

        case FlowScriptNodeType::GetVelocity:
            info.typeId = "GetVelocity";
            info.displayName = "Get Velocity";
            info.category = FlowScriptNodeCategory::Entity;
            info.inputs.push_back(MakePin("Entity", GraphPinType::Object));
            info.outputs.push_back(MakePin("Velocity", GraphPinType::Vec3));
            break;

        case FlowScriptNodeType::SetVelocity:
            info.typeId = "SetVelocity";
            info.displayName = "Set Velocity";
            info.category = FlowScriptNodeCategory::Entity;
            info.inputs.push_back(MakePin("Exec", GraphPinType::Exec));
            info.inputs.push_back(MakePin("Entity", GraphPinType::Object));
            info.inputs.push_back(MakePin("Velocity", GraphPinType::Vec3));
            info.outputs.push_back(MakePin("Exec", GraphPinType::Exec));
            break;

        case FlowScriptNodeType::AddVelocity:
            info.typeId = "AddVelocity";
            info.displayName = "Add Velocity";
            info.category = FlowScriptNodeCategory::Entity;
            info.inputs.push_back(MakePin("Exec", GraphPinType::Exec));
            info.inputs.push_back(MakePin("Entity", GraphPinType::Object));
            info.inputs.push_back(MakePin("Delta", GraphPinType::Vec3));
            info.outputs.push_back(MakePin("Exec", GraphPinType::Exec));
            break;

        case FlowScriptNodeType::GetHealth:
            info.typeId = "GetHealth";
            info.displayName = "Get Health";
            info.category = FlowScriptNodeCategory::Entity;
            info.inputs.push_back(MakePin("Entity", GraphPinType::Object));
            info.outputs.push_back(MakePin("Current", GraphPinType::Float));
            info.outputs.push_back(MakePin("Max", GraphPinType::Float));
            break;

        case FlowScriptNodeType::SetHealth:
            info.typeId = "SetHealth";
            info.displayName = "Set Health";
            info.category = FlowScriptNodeCategory::Entity;
            info.inputs.push_back(MakePin("Exec", GraphPinType::Exec));
            info.inputs.push_back(MakePin("Entity", GraphPinType::Object));
            info.inputs.push_back(MakePin("Value", GraphPinType::Float));
            info.outputs.push_back(MakePin("Exec", GraphPinType::Exec));
            break;

        case FlowScriptNodeType::ApplyDamage:
            info.typeId = "ApplyDamage";
            info.displayName = "Apply Damage";
            info.category = FlowScriptNodeCategory::Entity;
            info.inputs.push_back(MakePin("Exec", GraphPinType::Exec));
            info.inputs.push_back(MakePin("Entity", GraphPinType::Object));
            info.inputs.push_back(MakePin("Damage", GraphPinType::Float));
            info.outputs.push_back(MakePin("Exec", GraphPinType::Exec));
            info.outputs.push_back(MakePin("On Death", GraphPinType::Exec));
            break;

        case FlowScriptNodeType::SetParticleSystemPlaying:
            info.typeId = "SetParticleSystemPlaying";
            info.displayName = "Set Particle Playing";
            info.category = FlowScriptNodeCategory::Entity;
            info.inputs.push_back(MakePin("Exec", GraphPinType::Exec));
            info.inputs.push_back(MakePin("Entity", GraphPinType::Object));
            info.inputs.push_back(MakePin("Playing", GraphPinType::Bool));
            info.outputs.push_back(MakePin("Exec", GraphPinType::Exec));
            break;

        case FlowScriptNodeType::SetLightIntensity:
            info.typeId = "SetLightIntensity";
            info.displayName = "Set Light Intensity";
            info.category = FlowScriptNodeCategory::Entity;
            info.inputs.push_back(MakePin("Exec", GraphPinType::Exec));
            info.inputs.push_back(MakePin("Entity", GraphPinType::Object));
            info.inputs.push_back(MakePin("Intensity", GraphPinType::Float));
            info.outputs.push_back(MakePin("Exec", GraphPinType::Exec));
            break;

        case FlowScriptNodeType::SetLightColor:
            info.typeId = "SetLightColor";
            info.displayName = "Set Light Color";
            info.category = FlowScriptNodeCategory::Entity;
            info.inputs.push_back(MakePin("Exec", GraphPinType::Exec));
            info.inputs.push_back(MakePin("Entity", GraphPinType::Object));
            info.inputs.push_back(MakePin("Color", GraphPinType::Vec3));
            info.outputs.push_back(MakePin("Exec", GraphPinType::Exec));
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
    struct NodeTypeEntry
    {
        const char* typeId;
        FlowScriptNodeType type;
    };

    static constexpr NodeTypeEntry kNodeTypes[] = {
        {"EventStart", FlowScriptNodeType::EventStart},
        {"EventUpdate", FlowScriptNodeType::EventUpdate},
        {"EventFixedUpdate", FlowScriptNodeType::EventFixedUpdate},
        {"Sequence", FlowScriptNodeType::Sequence},
        {"If", FlowScriptNodeType::If},
        {"Add", FlowScriptNodeType::Add},
        {"Subtract", FlowScriptNodeType::Subtract},
        {"Multiply", FlowScriptNodeType::Multiply},
        {"Divide", FlowScriptNodeType::Divide},
        {"Compare", FlowScriptNodeType::Compare},
        {"Lerp", FlowScriptNodeType::Lerp},
        {"GetPosition", FlowScriptNodeType::GetPosition},
        {"SetPosition", FlowScriptNodeType::SetPosition},
        {"GetEntityName", FlowScriptNodeType::GetEntityName},
        {"GetVariable", FlowScriptNodeType::GetVariable},
        {"SetVariable", FlowScriptNodeType::SetVariable},
        {"LiteralFloat", FlowScriptNodeType::LiteralFloat},
        {"LiteralBool", FlowScriptNodeType::LiteralBool},
        {"LiteralString", FlowScriptNodeType::LiteralString},
        {"GetAnimatorFloat", FlowScriptNodeType::GetAnimatorFloat},
        {"GetAnimatorInt", FlowScriptNodeType::GetAnimatorInt},
        {"GetAnimatorBool", FlowScriptNodeType::GetAnimatorBool},
        {"SetAnimatorFloat", FlowScriptNodeType::SetAnimatorFloat},
        {"SetAnimatorInt", FlowScriptNodeType::SetAnimatorInt},
        {"SetAnimatorBool", FlowScriptNodeType::SetAnimatorBool},
        {"SetAnimatorTrigger", FlowScriptNodeType::SetAnimatorTrigger},
        {"AnimatorParameterName", FlowScriptNodeType::AnimatorParameterName},
        {"GetInputActionValue", FlowScriptNodeType::GetInputActionValue},
        {"GetInputActionPressed", FlowScriptNodeType::GetInputActionPressed},
        {"GetInputActionHeld", FlowScriptNodeType::GetInputActionHeld},
        {"SetCharacterScriptDriven", FlowScriptNodeType::SetCharacterScriptDriven},
        {"SetCharacterMoveInput", FlowScriptNodeType::SetCharacterMoveInput},
        {"CharacterJump", FlowScriptNodeType::CharacterJump},
        {"GetCharacterGrounded", FlowScriptNodeType::GetCharacterGrounded},
        {"SetCharacterMoveSpeed", FlowScriptNodeType::SetCharacterMoveSpeed},
        {"SetCharacterJumpImpulse", FlowScriptNodeType::SetCharacterJumpImpulse},
        {"ClampInputVector", FlowScriptNodeType::ClampInputVector},
        {"GetRotation", FlowScriptNodeType::GetRotation},
        {"SetRotation", FlowScriptNodeType::SetRotation},
        {"GetScale", FlowScriptNodeType::GetScale},
        {"SetScale", FlowScriptNodeType::SetScale},
        {"Self", FlowScriptNodeType::Self},
        {"GetEntityByTag", FlowScriptNodeType::GetEntityByTag},
        {"BreakVector", FlowScriptNodeType::BreakVector},
        {"MakeVector", FlowScriptNodeType::MakeVector},
        {"BreakRotation", FlowScriptNodeType::BreakRotation},
        {"MakeRotation", FlowScriptNodeType::MakeRotation},
        {"RotateEntityAroundAxis", FlowScriptNodeType::RotateEntityAroundAxis},
        {"AddLocalRotation", FlowScriptNodeType::AddLocalRotation},
        {"AddWorldRotation", FlowScriptNodeType::AddWorldRotation},
        {"GetRotationQuaternion", FlowScriptNodeType::GetRotationQuaternion},
        {"SetRotationQuaternion", FlowScriptNodeType::SetRotationQuaternion},
        {"MakeQuaternionFromAxisAngle", FlowScriptNodeType::MakeQuaternionFromAxisAngle},
        {"MakeQuaternionFromEuler", FlowScriptNodeType::MakeQuaternionFromEuler},
        {"QuaternionMultiply", FlowScriptNodeType::QuaternionMultiply},
        {"NormalizeQuaternion", FlowScriptNodeType::NormalizeQuaternion},
        {"BreakRotationQuaternion", FlowScriptNodeType::BreakRotationQuaternion},
        {"MakeRotationQuaternion", FlowScriptNodeType::MakeRotationQuaternion},
        {"SlerpRotation", FlowScriptNodeType::SlerpRotation},
        {"LookAtRotation", FlowScriptNodeType::LookAtRotation},
        {"DeltaTime", FlowScriptNodeType::DeltaTime},
        {"FixedDeltaTime", FlowScriptNodeType::FixedDeltaTime},
        {"ElapsedTime", FlowScriptNodeType::ElapsedTime},
        {"FrameCount", FlowScriptNodeType::FrameCount},
        {"FixedTickCount", FlowScriptNodeType::FixedTickCount},
        {"Once", FlowScriptNodeType::Once},
        {"DoN", FlowScriptNodeType::DoN},
        {"Gate", FlowScriptNodeType::Gate},
        {"Delay", FlowScriptNodeType::Delay},
        {"Timer", FlowScriptNodeType::Timer},
        {"MoveTowards", FlowScriptNodeType::MoveTowards},
        {"RotateTowards", FlowScriptNodeType::RotateTowards},
        {"ForwardVector", FlowScriptNodeType::ForwardVector},
        {"RightVector", FlowScriptNodeType::RightVector},
        {"UpVector", FlowScriptNodeType::UpVector},
        {"GetLocalForward", FlowScriptNodeType::GetLocalForward},
        {"GetLocalRight", FlowScriptNodeType::GetLocalRight},
        {"GetLocalUp", FlowScriptNodeType::GetLocalUp},
        {"GetWorldForward", FlowScriptNodeType::GetWorldForward},
        {"GetWorldRight", FlowScriptNodeType::GetWorldRight},
        {"GetWorldUp", FlowScriptNodeType::GetWorldUp},
        {"PrintString", FlowScriptNodeType::PrintString},
        {"FlipFlop", FlowScriptNodeType::FlipFlop},
        {"ForLoop", FlowScriptNodeType::ForLoop},
        {"Abs", FlowScriptNodeType::Abs},
        {"Min", FlowScriptNodeType::Min},
        {"Max", FlowScriptNodeType::Max},
        {"Clamp", FlowScriptNodeType::Clamp},
        {"Sin", FlowScriptNodeType::Sin},
        {"Cos", FlowScriptNodeType::Cos},
        {"Sqrt", FlowScriptNodeType::Sqrt},
        {"Pow", FlowScriptNodeType::Pow},
        {"Modulo", FlowScriptNodeType::Modulo},
        {"Round", FlowScriptNodeType::Round},
        {"Floor", FlowScriptNodeType::Floor},
        {"Ceil", FlowScriptNodeType::Ceil},
        {"NegateFloat", FlowScriptNodeType::NegateFloat},
        {"AddVector", FlowScriptNodeType::AddVector},
        {"SubtractVector", FlowScriptNodeType::SubtractVector},
        {"ScaleVector", FlowScriptNodeType::ScaleVector},
        {"NegateVector", FlowScriptNodeType::NegateVector},
        {"LerpVector", FlowScriptNodeType::LerpVector},
        {"Dot", FlowScriptNodeType::Dot},
        {"Cross", FlowScriptNodeType::Cross},
        {"VectorLength", FlowScriptNodeType::VectorLength},
        {"Distance", FlowScriptNodeType::Distance},
        {"NormalizeVector", FlowScriptNodeType::NormalizeVector},
        {"QuaternionInverse", FlowScriptNodeType::QuaternionInverse},
        {"LiteralInt", FlowScriptNodeType::LiteralInt},
        {"FloatToInt", FlowScriptNodeType::FloatToInt},
        {"IntToFloat", FlowScriptNodeType::IntToFloat},
        {"BoolToFloat", FlowScriptNodeType::BoolToFloat},
        {"AppendString", FlowScriptNodeType::AppendString},
        {"FloatToString", FlowScriptNodeType::FloatToString},
        {"SetEntityActive", FlowScriptNodeType::SetEntityActive},
        {"GetEntityActive", FlowScriptNodeType::GetEntityActive},
        {"GetEntityByName", FlowScriptNodeType::GetEntityByName},
        {"GetParentEntity", FlowScriptNodeType::GetParentEntity},
        {"GetVelocity", FlowScriptNodeType::GetVelocity},
        {"SetVelocity", FlowScriptNodeType::SetVelocity},
        {"AddVelocity", FlowScriptNodeType::AddVelocity},
        {"GetHealth", FlowScriptNodeType::GetHealth},
        {"SetHealth", FlowScriptNodeType::SetHealth},
        {"ApplyDamage", FlowScriptNodeType::ApplyDamage},
        {"SetParticleSystemPlaying", FlowScriptNodeType::SetParticleSystemPlaying},
        {"SetLightIntensity", FlowScriptNodeType::SetLightIntensity},
        {"SetLightColor", FlowScriptNodeType::SetLightColor},
    };
    static_assert((sizeof(kNodeTypes) / sizeof(kNodeTypes[0])) == static_cast<usize>(FlowScriptNodeType::Count));

    for (const NodeTypeEntry& entry : kNodeTypes)
    {
        if (typeId == entry.typeId)
        {
            return entry.type;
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
        case FlowScriptNodeCategory::Animator: return "Animator";
        case FlowScriptNodeCategory::Input: return "Input";
        case FlowScriptNodeCategory::Character: return "Character";
        case FlowScriptNodeCategory::Time: return "Time";
        case FlowScriptNodeCategory::Debug: return "Debug";
        default: return "Unknown";
    }
}

bool FlowScriptGraph::IsEventNode(FlowScriptNodeType type) const
{
    (void)this;
    return type == FlowScriptNodeType::EventStart
        || type == FlowScriptNodeType::EventUpdate
        || type == FlowScriptNodeType::EventFixedUpdate;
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

    auto findInputPin = [](const GraphNode& node, const char* name) -> const GraphPin*
    {
        for (const GraphPin& pin : node.inputs)
        {
            if (pin.name == name)
            {
                return &pin;
            }
        }
        return nullptr;
    };

    auto hasInputDependencyOnType =
        [this](const GraphPin& inputPin, FlowScriptNodeType targetType, auto&& self, std::vector<Asset::AssetID>& visited)
        -> bool
    {
        if (std::find(visited.begin(), visited.end(), inputPin.id) != visited.end())
        {
            return false;
        }
        visited.push_back(inputPin.id);

        const GraphLink* incomingLink = nullptr;
        for (const GraphLink& link : graph.links)
        {
            if (link.inputPinId == inputPin.id)
            {
                incomingLink = &link;
                break;
            }
        }

        if (incomingLink == nullptr)
        {
            return false;
        }

        const GraphPin* outputPin = graph.FindPin(incomingLink->outputPinId);
        if (outputPin == nullptr)
        {
            return false;
        }

        const GraphNode* outputNode = graph.FindNode(outputPin->nodeId);
        if (outputNode == nullptr)
        {
            return false;
        }

        if (ParseFlowScriptNodeType(outputNode->type) == targetType)
        {
            return true;
        }

        for (const GraphPin& nodeInput : outputNode->inputs)
        {
            if (nodeInput.type != GraphPinType::Exec && self(nodeInput, targetType, self, visited))
            {
                return true;
            }
        }

        return false;
    };

    auto isExecReachableFromTickEvent =
        [this](Asset::AssetID nodeId, auto&& self, std::vector<Asset::AssetID>& visited) -> bool
    {
        if (std::find(visited.begin(), visited.end(), nodeId) != visited.end())
        {
            return false;
        }
        visited.push_back(nodeId);

        const GraphNode* node = graph.FindNode(nodeId);
        if (node == nullptr)
        {
            return false;
        }

        const FlowScriptNodeType type = ParseFlowScriptNodeType(node->type);
        if (type == FlowScriptNodeType::EventUpdate || type == FlowScriptNodeType::EventFixedUpdate)
        {
            return true;
        }

        for (const GraphPin& inputPin : node->inputs)
        {
            if (inputPin.type != GraphPinType::Exec)
            {
                continue;
            }

            for (const GraphLink& link : graph.links)
            {
                if (link.inputPinId != inputPin.id)
                {
                    continue;
                }

                const GraphPin* upstreamOutput = graph.FindPin(link.outputPinId);
                if (upstreamOutput != nullptr && self(upstreamOutput->nodeId, self, visited))
                {
                    return true;
                }
            }
        }

        return false;
    };

    for (const GraphNode& node : graph.nodes)
    {
        if (ParseFlowScriptNodeType(node.type) != FlowScriptNodeType::SetRotation)
        {
            continue;
        }

        std::vector<Asset::AssetID> execVisited{};
        if (!isExecReachableFromTickEvent(node.id, isExecReachableFromTickEvent, execVisited))
        {
            continue;
        }

        const GraphPin* rotationPin = findInputPin(node, "Rotation");
        if (rotationPin == nullptr)
        {
            continue;
        }

        std::vector<Asset::AssetID> valueVisited{};
        if (hasInputDependencyOnType(*rotationPin, FlowScriptNodeType::GetRotation, hasInputDependencyOnType, valueVisited))
        {
            FlowScriptGraphValidationError error{};
            error.nodeId = node.id;
            error.message = "Euler rotation is being modified every frame. Use quaternion rotation nodes instead.";
            error.isWarning = true;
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
        case GraphPinType::Rotation: return "Rotation";
        case GraphPinType::Vec4: return "Vec4";
        case GraphPinType::String: return "String";
        case GraphPinType::Object: return "Object";
        case GraphPinType::AssetID: return "AssetID";
        case GraphPinType::Color: return "Color";
        default: return "Float";
    }
}

bool EnsureDefaultFlowScriptGraphNodes(FlowScriptGraph& graph)
{
    if (!graph.graph.nodes.empty())
    {
        return false;
    }

    graph.graph.nodes.push_back(MakeNode(FlowScriptNodeType::EventStart, Vec2(-360.0f, -80.0f)));
    graph.graph.nodes.push_back(MakeNode(FlowScriptNodeType::EventUpdate, Vec2(-360.0f, 90.0f)));
    return true;
}

} // namespace Genesis::Scene
