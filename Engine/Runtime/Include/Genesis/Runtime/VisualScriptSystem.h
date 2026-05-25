#pragma once

/// @file VisualScriptSystem.h
/// @brief Runtime execution engine for Flow Graph visual scripts.
/// @details Interprets FlowScriptGraph data and executes it per-entity
///          during gameplay. Event-driven: EventStart fires once, EventUpdate
///          fires every frame, and EventFixedUpdate fires during fixed ticks.

#include <Genesis/Gameplay/GameplaySystem.h>
#include <Genesis/Scene/FlowScriptGraph.h>
#include <Genesis/ECS/Entity.h>
#include <Genesis/Core/Math/Quat.h>
#include <Genesis/Core/Math/Vec3.h>

#include <string>
#include <unordered_map>
#include <vector>

namespace Genesis::ECS
{
class Registry;
}

namespace Genesis::Runtime
{

class VisualScriptSystem final : public Gameplay::GameplaySystem
{
public:
    VisualScriptSystem() = default;
    ~VisualScriptSystem() override = default;

    VisualScriptSystem(const VisualScriptSystem&) = delete;
    VisualScriptSystem& operator=(const VisualScriptSystem&) = delete;

    void OnBeginPlay(Gameplay::GameplayWorld& world) override;
    void OnEndPlay(Gameplay::GameplayWorld& world) override;
    void OnFixedUpdate(Gameplay::GameplayWorld& world, f32 fixedDt) override;
    void OnUpdate(Gameplay::GameplayWorld& world, f32 dt) override;

    /// @brief Sets the project root directory for resolving relative .gscript paths.
    void SetProjectRoot(const char* root);

    /// @brief Registers a Flow Graph for execution on a specific entity.
    void RegisterGraph(ECS::Entity entity, Scene::FlowScriptGraph* graph);
    void UnregisterGraph(ECS::Entity entity);

private:
    struct EntityRuntimeContext
    {
        Scene::FlowScriptGraph* graph = nullptr;
        bool hasFiredStart = false;

        struct NodeRuntimeState
        {
            bool onceFired = false;
            u32 doCount = 0;

            bool gateInitialized = false;
            bool gateOpen = true;

            bool delayPending = false;
            bool delayFixedUpdate = false;
            f32 delayRemaining = 0.0f;

            bool timerActive = false;
            bool timerFixedUpdate = false;
            f32 timerElapsed = 0.0f;

            bool flipFlopIsA = true;        ///< FlipFlop: alternates each call (true = will fire A next)
            f32 forLoopCurrentIndex = 0.0f; ///< ForLoop: current iteration index for value pin reads
        };

        // Per-entity variable overrides
        std::unordered_map<std::string, f32> floatVariables;
        std::unordered_map<std::string, bool> boolVariables;
        std::unordered_map<u64, NodeRuntimeState> nodeStates;

        std::unordered_map<u64, Scene::GraphNode*> nodesById;
        std::unordered_map<u64, Scene::FlowScriptNodeType> nodeTypesById;
        std::unordered_map<u64, Scene::GraphPin*> pinsById;
        std::unordered_map<u64, Asset::AssetID> outputPinByInputPin;
        std::unordered_map<u64, Asset::AssetID> inputPinByOutputPin;
        std::vector<Scene::GraphNode*> startEventNodes;
        std::vector<Scene::GraphNode*> updateEventNodes;
        std::vector<Scene::GraphNode*> fixedUpdateEventNodes;
        std::vector<Scene::GraphNode*> latentNodes;
        u32 maxExecStepsPerDispatch = 64;
        u32 remainingExecSteps = 0;
        bool execBudgetWarningLogged = false;
    };

    [[nodiscard]] static u64 PackEntity(ECS::Entity entity);

    void BuildRuntimeCache(EntityRuntimeContext& ctx);
    void BeginExecDispatch(EntityRuntimeContext& ctx);
    [[nodiscard]] bool ConsumeExecStep(EntityRuntimeContext& ctx, const Scene::GraphNode& node);
    [[nodiscard]] Scene::GraphNode* FindCachedNode(EntityRuntimeContext& ctx, Asset::AssetID nodeId);
    [[nodiscard]] Scene::FlowScriptNodeType FindCachedNodeType(EntityRuntimeContext& ctx, const Scene::GraphNode& node);
    [[nodiscard]] Scene::GraphPin* FindCachedPin(EntityRuntimeContext& ctx, Asset::AssetID pinId);
    [[nodiscard]] const Asset::AssetID* FindLinkedOutputPin(EntityRuntimeContext& ctx, Asset::AssetID inputPinId);
    [[nodiscard]] const Asset::AssetID* FindLinkedInputPin(EntityRuntimeContext& ctx, Asset::AssetID outputPinId);
    [[nodiscard]] bool HasIncomingLink(EntityRuntimeContext& ctx, Asset::AssetID inputPinId);
    [[nodiscard]] bool InputPinNameEquals(EntityRuntimeContext& ctx, Asset::AssetID pinId, const char* name);

    void ExecuteGraph(EntityRuntimeContext& ctx,
                      ECS::Entity entity,
                      ECS::Registry& registry,
                      f32 dt,
                      bool fixedUpdate);
    void ExecuteEventNode(EntityRuntimeContext& ctx,
                          Scene::FlowScriptGraph& graph,
                          Scene::GraphNode& eventNode,
                          ECS::Entity entity,
                          ECS::Registry& registry,
                          f32 dt);
    void ExecuteExecChain(EntityRuntimeContext& ctx,
                          Scene::FlowScriptGraph& graph,
                          Scene::GraphNode* startNode,
                          Asset::AssetID enteredInputPinId,
                          ECS::Entity entity,
                          ECS::Registry& registry,
                          f32 dt);
    void ProcessLatentNodes(EntityRuntimeContext& ctx,
                            Scene::FlowScriptGraph& graph,
                            ECS::Entity entity,
                            ECS::Registry& registry,
                            f32 dt,
                            bool fixedUpdate);

    [[nodiscard]] f32 EvaluateFloatInput(EntityRuntimeContext& ctx,
                                         Scene::FlowScriptGraph& graph,
                                         Asset::AssetID inputPinId,
                                         ECS::Entity entity,
                                         ECS::Registry& registry);
    [[nodiscard]] bool EvaluateBoolInput(EntityRuntimeContext& ctx,
                                          Scene::FlowScriptGraph& graph,
                                          Asset::AssetID inputPinId,
                                          ECS::Entity entity,
                                          ECS::Registry& registry);
    [[nodiscard]] Vec3 EvaluateVec3Input(EntityRuntimeContext& ctx,
                                            Scene::FlowScriptGraph& graph,
                                            Asset::AssetID inputPinId,
                                            ECS::Entity entity,
                                            ECS::Registry& registry);
    [[nodiscard]] Quat EvaluateRotationInput(EntityRuntimeContext& ctx,
                                             Scene::FlowScriptGraph& graph,
                                             Asset::AssetID inputPinId,
                                             ECS::Entity entity,
                                             ECS::Registry& registry);

    [[nodiscard]] f32 EvaluateFloatNode(EntityRuntimeContext& ctx,
                                         Scene::FlowScriptGraph& graph,
                                         Scene::GraphNode& node,
                                         ECS::Entity entity,
                                         ECS::Registry& registry,
                                         const char* outputPinName = nullptr);
    [[nodiscard]] bool EvaluateBoolNode(EntityRuntimeContext& ctx,
                                          Scene::FlowScriptGraph& graph,
                                          Scene::GraphNode& node,
                                          ECS::Entity entity,
                                          ECS::Registry& registry);
    [[nodiscard]] Vec3 EvaluateVec3Node(EntityRuntimeContext& ctx,
                                          Scene::FlowScriptGraph& graph,
                                          Scene::GraphNode& node,
                                          ECS::Entity entity,
                                          ECS::Registry& registry);
    [[nodiscard]] Quat EvaluateRotationNode(EntityRuntimeContext& ctx,
                                            Scene::FlowScriptGraph& graph,
                                            Scene::GraphNode& node,
                                            ECS::Entity entity,
                                            ECS::Registry& registry);

    [[nodiscard]] ECS::Entity EvaluateObjectInput(EntityRuntimeContext& ctx,
                                                   Scene::FlowScriptGraph& graph,
                                                   Asset::AssetID inputPinId,
                                                   ECS::Entity selfEntity,
                                                   ECS::Registry& registry);
    [[nodiscard]] ECS::Entity EvaluateObjectNode(EntityRuntimeContext& ctx,
                                                  Scene::FlowScriptGraph& graph,
                                                  Scene::GraphNode& node,
                                                  ECS::Entity selfEntity,
                                                  ECS::Registry& registry);

    [[nodiscard]] std::string EvaluateStringInput(EntityRuntimeContext& ctx,
                                                  Scene::FlowScriptGraph& graph,
                                                  Asset::AssetID inputPinId,
                                                  ECS::Entity entity,
                                                  ECS::Registry& registry);
    [[nodiscard]] std::string EvaluateStringNode(EntityRuntimeContext& ctx,
                                                 Scene::FlowScriptGraph& graph,
                                                 Scene::GraphNode& node,
                                                 ECS::Entity entity,
                                                 ECS::Registry& registry);

    [[nodiscard]] EntityRuntimeContext::NodeRuntimeState& GetNodeState(EntityRuntimeContext& ctx,
                                                                        Asset::AssetID nodeId);
    [[nodiscard]] Scene::GraphNode* GetExecTargetFromOutput(EntityRuntimeContext& ctx,
                                                            Scene::FlowScriptGraph& graph,
                                                            Asset::AssetID outputPinId,
                                                            Asset::AssetID* outInputPinId = nullptr);
    [[nodiscard]] Scene::GraphNode* GetExecTargetFromOutputName(EntityRuntimeContext& ctx,
                                                                Scene::FlowScriptGraph& graph,
                                                                Scene::GraphNode& node,
                                                                const char* outputName,
                                                                Asset::AssetID* outInputPinId = nullptr);
    [[nodiscard]] Scene::GraphNode* GetNextExecNode(EntityRuntimeContext& ctx,
                                                    Scene::FlowScriptGraph& graph,
                                                    Scene::GraphNode* node,
                                                    Asset::AssetID* outInputPinId = nullptr);
    [[nodiscard]] Scene::GraphPin* FindInputPin(Scene::GraphNode& node, const char* name);
    [[nodiscard]] Scene::GraphPin* FindOutputPin(Scene::GraphNode& node, const char* name);

private:
    std::unordered_map<u64, EntityRuntimeContext> m_contexts;
    Gameplay::GameplayWorld* m_world = nullptr;
    char m_projectRoot[512] = {};
    f32 m_currentEvalDeltaTime = 0.0f;
    f32 m_lastFixedDeltaTime = 1.0f / 60.0f;
    f32 m_elapsedTime = 0.0f;
    u64 m_frameCount = 0;
    u64 m_fixedTickCount = 0;
    bool m_currentEvalIsFixed = false;
};

} // namespace Genesis::Runtime
