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
    Animator,
    Input,
    Character,
    Time,
    Debug,
};

enum class FlowScriptNodeType : u8
{
    EventStart = 0,
    EventUpdate,
    EventFixedUpdate,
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
    GetAnimatorFloat,
    GetAnimatorInt,
    GetAnimatorBool,
    SetAnimatorFloat,
    SetAnimatorInt,
    SetAnimatorBool,
    SetAnimatorTrigger,
    AnimatorParameterName,

    GetInputActionValue,
    GetInputActionPressed,
    GetInputActionHeld,

    SetCharacterScriptDriven,
    SetCharacterMoveInput,
    CharacterJump,
    GetCharacterGrounded,
    SetCharacterMoveSpeed,
    SetCharacterJumpImpulse,

    ClampInputVector,

    GetRotation,
    SetRotation,
    GetScale,
    SetScale,
    Self,
    GetEntityByTag,
    BreakVector,
    MakeVector,
    BreakRotation,
    MakeRotation,
    RotateEntityAroundAxis,
    AddLocalRotation,
    AddWorldRotation,
    GetRotationQuaternion,
    SetRotationQuaternion,
    MakeQuaternionFromAxisAngle,
    MakeQuaternionFromEuler,
    QuaternionMultiply,
    NormalizeQuaternion,
    BreakRotationQuaternion,
    MakeRotationQuaternion,
    SlerpRotation,
    LookAtRotation,
    DeltaTime,
    FixedDeltaTime,
    ElapsedTime,
    FrameCount,
    FixedTickCount,
    Once,
    DoN,
    Gate,
    Delay,
    Timer,
    MoveTowards,
    RotateTowards,
    ForwardVector,
    RightVector,
    UpVector,
    GetLocalForward,
    GetLocalRight,
    GetLocalUp,
    GetWorldForward,
    GetWorldRight,
    GetWorldUp,
    PrintString,

    // Flow control
    FlipFlop,
    ForLoop,

    // Math float
    Abs,
    Min,
    Max,
    Clamp,
    Sin,
    Cos,
    Sqrt,
    Pow,
    Modulo,
    Round,
    Floor,
    Ceil,
    NegateFloat,

    // Math vector
    AddVector,
    SubtractVector,
    ScaleVector,
    NegateVector,
    LerpVector,
    Dot,
    Cross,
    VectorLength,
    Distance,
    NormalizeVector,

    // Math quaternion
    QuaternionInverse,

    // Literal / Conversion
    LiteralInt,
    FloatToInt,
    IntToFloat,
    BoolToFloat,
    AppendString,
    FloatToString,

    // Entity management
    SetEntityActive,
    GetEntityActive,
    GetEntityByName,
    GetParentEntity,

    // Physics body
    GetVelocity,
    SetVelocity,
    AddVelocity,

    // Gameplay
    GetHealth,
    SetHealth,
    ApplyDamage,

    // Particles
    SetParticleSystemPlaying,

    // Lighting
    SetLightIntensity,
    SetLightColor,

    Count,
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

/// @brief Seeds an empty Flow Graph with the standard blueprint-style entry events.
/// @return true when default nodes were added.
bool EnsureDefaultFlowScriptGraphNodes(FlowScriptGraph& graph);

} // namespace Genesis::Scene
