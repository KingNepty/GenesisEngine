/// @file VisualScriptSystem.cpp
/// @brief Runtime execution engine for Flow Graph visual scripts.

#include <Genesis/Runtime/VisualScriptSystem.h>

#include <Genesis/Core/Log/Log.h>
#include <Genesis/Core/String/StringView.h>
#include <Genesis/ECS/Registry.h>
#include <Genesis/Gameplay/GameplayWorld.h>
#include <Genesis/Scene/TransformSystem.h>
#include <Genesis/Scene/NameComponent.h>

#include <cstdlib>
#include <cstring>

namespace Genesis::Runtime
{

namespace
{

static constexpr auto kLogCategory = Core::Log::Category::Scene;

[[nodiscard]] bool StringEqualsIgnoreCase(const char* a, const char* b)
{
    if (a == nullptr || b == nullptr)
    {
        return a == b;
    }

    while (*a != '\0' && *b != '\0')
    {
        char ca = *a;
        char cb = *b;
        if (ca >= 'A' && ca <= 'Z') { ca = static_cast<char>(ca + 32); }
        if (cb >= 'A' && cb <= 'Z') { cb = static_cast<char>(cb + 32); }
        if (ca != cb)
        {
            return false;
        }
        ++a;
        ++b;
    }

    return *a == *b;
}

[[nodiscard]] f32 ParseFloat(const char* text, f32 fallback)
{
    if (text == nullptr || text[0] == '\0')
    {
        return fallback;
    }

    char* endPtr = nullptr;
    const f32 value = std::strtof(text, &endPtr);
    if (endPtr == text)
    {
        return fallback;
    }

    return value;
}

[[nodiscard]] bool ParseBool(const char* text, bool fallback)
{
    if (text == nullptr || text[0] == '\0')
    {
        return fallback;
    }

    return StringEqualsIgnoreCase(text, "true");
}

} // namespace

u64 VisualScriptSystem::PackEntity(ECS::Entity entity)
{
    return (static_cast<u64>(entity.index) << 32u) | static_cast<u64>(entity.generation);
}

void VisualScriptSystem::RegisterGraph(ECS::Entity entity, Scene::FlowScriptGraph* graph)
{
    if (!entity.IsValid() || graph == nullptr)
    {
        return;
    }

    const u64 key = PackEntity(entity);
    EntityRuntimeContext ctx{};
    ctx.graph = graph;
    ctx.hasFiredStart = false;

    // Initialize variable defaults from graph declarations
    for (const Scene::FlowScriptVariable& variable : graph->variables)
    {
        switch (variable.type)
        {
            case Scene::GraphPinType::Float:
                ctx.floatVariables[variable.name] = variable.defaultFloat;
                break;
            case Scene::GraphPinType::Bool:
                ctx.boolVariables[variable.name] = variable.defaultBool;
                break;
            default:
                break;
        }
    }

    m_contexts[key] = static_cast<EntityRuntimeContext&&>(ctx);
}

void VisualScriptSystem::UnregisterGraph(ECS::Entity entity)
{
    if (!entity.IsValid())
    {
        return;
    }

    m_contexts.erase(PackEntity(entity));
}

void VisualScriptSystem::OnBeginPlay(Gameplay::GameplayWorld& world)
{
    (void)world;

    for (auto& pair : m_contexts)
    {
        pair.second.hasFiredStart = false;
    }
}

void VisualScriptSystem::OnEndPlay(Gameplay::GameplayWorld& world)
{
    (void)world;
    m_contexts.clear();
}

void VisualScriptSystem::OnUpdate(Gameplay::GameplayWorld& world, f32 dt)
{
    ECS::Registry* registry = world.GetRegistry();
    if (registry == nullptr)
    {
        return;
    }

    for (auto& pair : m_contexts)
    {
        EntityRuntimeContext& ctx = pair.second;
        if (ctx.graph == nullptr)
        {
            continue;
        }

        ECS::Entity entity;
        entity.index = static_cast<u32>(pair.first >> 32u);
        entity.generation = static_cast<u32>(pair.first & 0xFFFFFFFFu);

        if (!registry->IsAlive(entity))
        {
            continue;
        }

        ExecuteGraph(ctx, entity, *registry, dt);
    }
}

void VisualScriptSystem::ExecuteGraph(EntityRuntimeContext& ctx,
                                       ECS::Entity entity,
                                       ECS::Registry& registry,
                                       f32 dt)
{
    Scene::FlowScriptGraph& graph = *ctx.graph;

    for (Scene::GraphNode& node : graph.graph.nodes)
    {
        const Scene::FlowScriptNodeType type = Scene::ParseFlowScriptNodeType(node.type);

        if (type == Scene::FlowScriptNodeType::EventStart)
        {
            if (!ctx.hasFiredStart)
            {
                ctx.hasFiredStart = true;
                ExecuteEventNode(ctx, graph, node, entity, registry, dt);
            }
        }
        else if (type == Scene::FlowScriptNodeType::EventUpdate)
        {
            ExecuteEventNode(ctx, graph, node, entity, registry, dt);
        }
    }
}

void VisualScriptSystem::ExecuteEventNode(EntityRuntimeContext& ctx,
                                            Scene::FlowScriptGraph& graph,
                                            Scene::GraphNode& eventNode,
                                            ECS::Entity entity,
                                            ECS::Registry& registry,
                                            f32 dt)
{
    (void)dt;

    // Find the exec output pin and follow it
    for (Scene::GraphPin& outputPin : eventNode.outputs)
    {
        if (outputPin.type == Scene::GraphPinType::Exec)
        {
            Scene::GraphNode* nextNode = GetNextExecNode(graph, &eventNode);
            if (nextNode != nullptr)
            {
                ExecuteExecChain(ctx, graph, nextNode, entity, registry, dt);
            }
            break;
        }
    }
}

void VisualScriptSystem::ExecuteExecChain(EntityRuntimeContext& ctx,
                                            Scene::FlowScriptGraph& graph,
                                            Scene::GraphNode* startNode,
                                            ECS::Entity entity,
                                            ECS::Registry& registry,
                                            f32 dt)
{
    (void)dt;
    Scene::GraphNode* currentNode = startNode;

    while (currentNode != nullptr)
    {
        const Scene::FlowScriptNodeType type = Scene::ParseFlowScriptNodeType(currentNode->type);

        switch (type)
        {
            case Scene::FlowScriptNodeType::Sequence:
            {
                // Execute each Then branch in order
                for (Scene::GraphPin& outputPin : currentNode->outputs)
                {
                    if (outputPin.type != Scene::GraphPinType::Exec)
                    {
                        continue;
                    }

                    Scene::GraphLink* link = nullptr;
                    for (Scene::GraphLink& candidate : graph.graph.links)
                    {
                        if (candidate.outputPinId == outputPin.id)
                        {
                            link = &candidate;
                            break;
                        }
                    }

                    if (link == nullptr)
                    {
                        continue;
                    }

                    Scene::GraphPin* inputPin = graph.graph.FindPin(link->inputPinId);
                    if (inputPin == nullptr)
                    {
                        continue;
                    }

                    Scene::GraphNode* branchNode = graph.graph.FindNode(inputPin->nodeId);
                    if (branchNode != nullptr)
                    {
                        ExecuteExecChain(ctx, graph, branchNode, entity, registry, dt);
                    }
                }
                return;
            }

            case Scene::FlowScriptNodeType::If:
            {
                Scene::GraphPin* conditionPin = FindInputPin(*currentNode, "Condition");
                const bool condition = (conditionPin != nullptr)
                    ? EvaluateBoolInput(ctx, graph, conditionPin->id, entity, registry)
                    : false;

                const char* targetName = condition ? "True" : "False";
                Scene::GraphPin* targetOutput = FindOutputPin(*currentNode, targetName);
                if (targetOutput == nullptr)
                {
                    currentNode = nullptr;
                    break;
                }

                Scene::GraphLink* link = nullptr;
                for (Scene::GraphLink& candidate : graph.graph.links)
                {
                    if (candidate.outputPinId == targetOutput->id)
                    {
                        link = &candidate;
                        break;
                    }
                }

                if (link == nullptr)
                {
                    currentNode = nullptr;
                    break;
                }

                Scene::GraphPin* inputPin = graph.graph.FindPin(link->inputPinId);
                if (inputPin == nullptr)
                {
                    currentNode = nullptr;
                    break;
                }

                currentNode = graph.graph.FindNode(inputPin->nodeId);
                break;
            }

            case Scene::FlowScriptNodeType::SetPosition:
            {
                // MVP: always affects self entity
                Scene::GraphPin* positionPin = FindInputPin(*currentNode, "Position");
                if (positionPin != nullptr)
                {
                    const Vec3 position = EvaluateVec3Input(ctx, graph, positionPin->id, entity, registry);
                    if (Scene::TransformComponent* transform = registry.TryGetComponent<Scene::TransformComponent>(entity))
                    {
                        transform->localPosition = position;
                    }
                }
                currentNode = GetNextExecNode(graph, currentNode);
                break;
            }

            case Scene::FlowScriptNodeType::SetVariable:
            {
                Scene::GraphPin* valuePin = FindInputPin(*currentNode, "Value");
                if (valuePin != nullptr)
                {
                    const f32 value = EvaluateFloatInput(ctx, graph, valuePin->id, entity, registry);
                    ctx.floatVariables[currentNode->name] = value;
                }
                currentNode = GetNextExecNode(graph, currentNode);
                break;
            }

            default:
            {
                // Data-only nodes should not appear in exec chains
                currentNode = GetNextExecNode(graph, currentNode);
                break;
            }
        }
    }
}

f32 VisualScriptSystem::EvaluateFloatInput(EntityRuntimeContext& ctx,
                                            Scene::FlowScriptGraph& graph,
                                            Asset::AssetID inputPinId,
                                            ECS::Entity entity,
                                            ECS::Registry& registry)
{
    Scene::GraphLink* link = nullptr;
    for (Scene::GraphLink& candidate : graph.graph.links)
    {
        if (candidate.inputPinId == inputPinId)
        {
            link = &candidate;
            break;
        }
    }

    if (link == nullptr)
    {
        return 0.0f;
    }

    Scene::GraphPin* outputPin = graph.graph.FindPin(link->outputPinId);
    if (outputPin == nullptr)
    {
        return 0.0f;
    }

    Scene::GraphNode* outputNode = graph.graph.FindNode(outputPin->nodeId);
    if (outputNode == nullptr)
    {
        return 0.0f;
    }

    return EvaluateFloatNode(ctx, graph, *outputNode, entity, registry);
}

bool VisualScriptSystem::EvaluateBoolInput(EntityRuntimeContext& ctx,
                                            Scene::FlowScriptGraph& graph,
                                            Asset::AssetID inputPinId,
                                            ECS::Entity entity,
                                            ECS::Registry& registry)
{
    Scene::GraphLink* link = nullptr;
    for (Scene::GraphLink& candidate : graph.graph.links)
    {
        if (candidate.inputPinId == inputPinId)
        {
            link = &candidate;
            break;
        }
    }

    if (link == nullptr)
    {
        return false;
    }

    Scene::GraphPin* outputPin = graph.graph.FindPin(link->outputPinId);
    if (outputPin == nullptr)
    {
        return false;
    }

    Scene::GraphNode* outputNode = graph.graph.FindNode(outputPin->nodeId);
    if (outputNode == nullptr)
    {
        return false;
    }

    return EvaluateBoolNode(ctx, graph, *outputNode, entity, registry);
}

Vec3 VisualScriptSystem::EvaluateVec3Input(EntityRuntimeContext& ctx,
                                            Scene::FlowScriptGraph& graph,
                                            Asset::AssetID inputPinId,
                                            ECS::Entity entity,
                                            ECS::Registry& registry)
{
    Scene::GraphLink* link = nullptr;
    for (Scene::GraphLink& candidate : graph.graph.links)
    {
        if (candidate.inputPinId == inputPinId)
        {
            link = &candidate;
            break;
        }
    }

    if (link == nullptr)
    {
        return Vec3::Zero();
    }

    Scene::GraphPin* outputPin = graph.graph.FindPin(link->outputPinId);
    if (outputPin == nullptr)
    {
        return Vec3::Zero();
    }

    Scene::GraphNode* outputNode = graph.graph.FindNode(outputPin->nodeId);
    if (outputNode == nullptr)
    {
        return Vec3::Zero();
    }

    return EvaluateVec3Node(ctx, graph, *outputNode, entity, registry);
}

f32 VisualScriptSystem::EvaluateFloatNode(EntityRuntimeContext& ctx,
                                           Scene::FlowScriptGraph& graph,
                                           Scene::GraphNode& node,
                                           ECS::Entity entity,
                                           ECS::Registry& registry)
{
    (void)registry;
    const Scene::FlowScriptNodeType type = Scene::ParseFlowScriptNodeType(node.type);

    switch (type)
    {
        case Scene::FlowScriptNodeType::LiteralFloat:
            return ParseFloat(node.name.c_str(), 0.0f);

        case Scene::FlowScriptNodeType::GetVariable:
        {
            auto it = ctx.floatVariables.find(node.name);
            if (it != ctx.floatVariables.end())
            {
                return it->second;
            }

            const Scene::FlowScriptVariable* variable = graph.FindVariable(node.name);
            if (variable != nullptr)
            {
                return variable->defaultFloat;
            }

            return 0.0f;
        }

        case Scene::FlowScriptNodeType::Add:
        {
            const f32 a = EvaluateFloatInput(ctx, graph, FindInputPin(node, "A")->id, entity, registry);
            const f32 b = EvaluateFloatInput(ctx, graph, FindInputPin(node, "B")->id, entity, registry);
            return a + b;
        }

        case Scene::FlowScriptNodeType::Subtract:
        {
            const f32 a = EvaluateFloatInput(ctx, graph, FindInputPin(node, "A")->id, entity, registry);
            const f32 b = EvaluateFloatInput(ctx, graph, FindInputPin(node, "B")->id, entity, registry);
            return a - b;
        }

        case Scene::FlowScriptNodeType::Multiply:
        {
            const f32 a = EvaluateFloatInput(ctx, graph, FindInputPin(node, "A")->id, entity, registry);
            const f32 b = EvaluateFloatInput(ctx, graph, FindInputPin(node, "B")->id, entity, registry);
            return a * b;
        }

        case Scene::FlowScriptNodeType::Divide:
        {
            const f32 a = EvaluateFloatInput(ctx, graph, FindInputPin(node, "A")->id, entity, registry);
            const f32 b = EvaluateFloatInput(ctx, graph, FindInputPin(node, "B")->id, entity, registry);
            if (std::abs(b) < 1e-6f)
            {
                return 0.0f;
            }
            return a / b;
        }

        case Scene::FlowScriptNodeType::Lerp:
        {
            const f32 a = EvaluateFloatInput(ctx, graph, FindInputPin(node, "A")->id, entity, registry);
            const f32 b = EvaluateFloatInput(ctx, graph, FindInputPin(node, "B")->id, entity, registry);
            const f32 t = EvaluateFloatInput(ctx, graph, FindInputPin(node, "T")->id, entity, registry);
            return a + (b - a) * t;
        }

        default:
            return 0.0f;
    }
}

bool VisualScriptSystem::EvaluateBoolNode(EntityRuntimeContext& ctx,
                                           Scene::FlowScriptGraph& graph,
                                           Scene::GraphNode& node,
                                           ECS::Entity entity,
                                           ECS::Registry& registry)
{
    (void)registry;
    const Scene::FlowScriptNodeType type = Scene::ParseFlowScriptNodeType(node.type);

    switch (type)
    {
        case Scene::FlowScriptNodeType::LiteralBool:
            return ParseBool(node.name.c_str(), false);

        case Scene::FlowScriptNodeType::Compare:
        {
            const f32 a = EvaluateFloatInput(ctx, graph, FindInputPin(node, "A")->id, entity, registry);
            const f32 b = EvaluateFloatInput(ctx, graph, FindInputPin(node, "B")->id, entity, registry);
            return a > b;
        }

        default:
            return false;
    }
}

Vec3 VisualScriptSystem::EvaluateVec3Node(EntityRuntimeContext& ctx,
                                           Scene::FlowScriptGraph& graph,
                                           Scene::GraphNode& node,
                                           ECS::Entity entity,
                                           ECS::Registry& registry)
{
    (void)ctx;
    (void)graph;
    const Scene::FlowScriptNodeType type = Scene::ParseFlowScriptNodeType(node.type);

    switch (type)
    {
        case Scene::FlowScriptNodeType::GetPosition:
        {
            // MVP: always read self entity
            if (Scene::TransformComponent* transform = registry.TryGetComponent<Scene::TransformComponent>(entity))
            {
                return transform->localPosition;
            }
            return Vec3::Zero();
        }

        default:
            return Vec3::Zero();
    }
}

Scene::GraphNode* VisualScriptSystem::GetNextExecNode(Scene::FlowScriptGraph& graph, Scene::GraphNode* node)
{
    if (node == nullptr)
    {
        return nullptr;
    }

    // Find the first exec output pin
    Scene::GraphPin* execOutput = nullptr;
    for (Scene::GraphPin& pin : node->outputs)
    {
        if (pin.type == Scene::GraphPinType::Exec)
        {
            execOutput = &pin;
            break;
        }
    }

    if (execOutput == nullptr)
    {
        return nullptr;
    }

    // Find the link connected to this output
    Scene::GraphLink* link = nullptr;
    for (Scene::GraphLink& candidate : graph.graph.links)
    {
        if (candidate.outputPinId == execOutput->id)
        {
            link = &candidate;
            break;
        }
    }

    if (link == nullptr)
    {
        return nullptr;
    }

    // Find the input pin at the other end
    Scene::GraphPin* inputPin = graph.graph.FindPin(link->inputPinId);
    if (inputPin == nullptr)
    {
        return nullptr;
    }

    // Return the node owning that input pin
    return graph.graph.FindNode(inputPin->nodeId);
}

Scene::GraphPin* VisualScriptSystem::FindInputPin(Scene::GraphNode& node, const char* name)
{
    for (Scene::GraphPin& pin : node.inputs)
    {
        if (pin.name == name)
        {
            return &pin;
        }
    }

    return nullptr;
}

Scene::GraphPin* VisualScriptSystem::FindOutputPin(Scene::GraphNode& node, const char* name)
{
    for (Scene::GraphPin& pin : node.outputs)
    {
        if (pin.name == name)
        {
            return &pin;
        }
    }

    return nullptr;
}

} // namespace Genesis::Runtime
