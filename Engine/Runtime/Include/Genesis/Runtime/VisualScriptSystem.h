#pragma once

/// @file VisualScriptSystem.h
/// @brief Runtime execution engine for Flow Graph visual scripts.
/// @details Interprets FlowScriptGraph data and executes it per-entity
///          during gameplay. Event-driven: EventStart fires once, EventUpdate
///          fires every frame.

#include <Genesis/Gameplay/GameplaySystem.h>
#include <Genesis/Scene/FlowScriptGraph.h>
#include <Genesis/ECS/Entity.h>
#include <Genesis/Core/Math/Vec3.h>

#include <unordered_map>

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
    void OnUpdate(Gameplay::GameplayWorld& world, f32 dt) override;

    /// @brief Registers a Flow Graph for execution on a specific entity.
    /// @note Temporary API until VisualScriptComponent is introduced in Phase 6.
    void RegisterGraph(ECS::Entity entity, Scene::FlowScriptGraph* graph);
    void UnregisterGraph(ECS::Entity entity);

private:
    struct EntityRuntimeContext
    {
        Scene::FlowScriptGraph* graph = nullptr;
        bool hasFiredStart = false;

        // Per-entity variable overrides
        std::unordered_map<std::string, f32> floatVariables;
        std::unordered_map<std::string, bool> boolVariables;
    };

    [[nodiscard]] static u64 PackEntity(ECS::Entity entity);

    void ExecuteGraph(EntityRuntimeContext& ctx, ECS::Entity entity, ECS::Registry& registry, f32 dt);
    void ExecuteEventNode(EntityRuntimeContext& ctx,
                          Scene::FlowScriptGraph& graph,
                          Scene::GraphNode& eventNode,
                          ECS::Entity entity,
                          ECS::Registry& registry,
                          f32 dt);
    void ExecuteExecChain(EntityRuntimeContext& ctx,
                          Scene::FlowScriptGraph& graph,
                          Scene::GraphNode* startNode,
                          ECS::Entity entity,
                          ECS::Registry& registry,
                          f32 dt);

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

    [[nodiscard]] f32 EvaluateFloatNode(EntityRuntimeContext& ctx,
                                         Scene::FlowScriptGraph& graph,
                                         Scene::GraphNode& node,
                                         ECS::Entity entity,
                                         ECS::Registry& registry);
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

    [[nodiscard]] Scene::GraphNode* GetNextExecNode(Scene::FlowScriptGraph& graph, Scene::GraphNode* node);
    [[nodiscard]] Scene::GraphPin* FindInputPin(Scene::GraphNode& node, const char* name);
    [[nodiscard]] Scene::GraphPin* FindOutputPin(Scene::GraphNode& node, const char* name);

private:
    std::unordered_map<u64, EntityRuntimeContext> m_contexts;
};

} // namespace Genesis::Runtime
