/// @file NodeGraph.cpp
/// @brief Generic node graph primitive implementations.

#include <Genesis/Scene/NodeGraph.h>

#include <algorithm>

namespace Genesis::Scene
{

Asset::AssetID GenerateGraphId()
{
    return Asset::AssetID::Generate();
}

GraphNode* NodeGraph::FindNode(Asset::AssetID nodeId)
{
    for (GraphNode& node : nodes)
    {
        if (node.id == nodeId)
        {
            return &node;
        }
    }

    return nullptr;
}

const GraphNode* NodeGraph::FindNode(Asset::AssetID nodeId) const
{
    for (const GraphNode& node : nodes)
    {
        if (node.id == nodeId)
        {
            return &node;
        }
    }

    return nullptr;
}

GraphPin* NodeGraph::FindPin(Asset::AssetID pinId)
{
    for (GraphNode& node : nodes)
    {
        for (GraphPin& input : node.inputs)
        {
            if (input.id == pinId)
            {
                return &input;
            }
        }

        for (GraphPin& output : node.outputs)
        {
            if (output.id == pinId)
            {
                return &output;
            }
        }
    }

    return nullptr;
}

const GraphPin* NodeGraph::FindPin(Asset::AssetID pinId) const
{
    for (const GraphNode& node : nodes)
    {
        for (const GraphPin& input : node.inputs)
        {
            if (input.id == pinId)
            {
                return &input;
            }
        }

        for (const GraphPin& output : node.outputs)
        {
            if (output.id == pinId)
            {
                return &output;
            }
        }
    }

    return nullptr;
}

bool NodeGraph::CanCreateLink(Asset::AssetID outputPinId, Asset::AssetID inputPinId) const
{
    if (!outputPinId.IsValid() || !inputPinId.IsValid() || outputPinId == inputPinId)
    {
        return false;
    }

    const GraphPin* outputPin = FindPin(outputPinId);
    const GraphPin* inputPin = FindPin(inputPinId);
    if (outputPin == nullptr || inputPin == nullptr)
    {
        return false;
    }

    if (outputPin->direction != PinDirection::Output || inputPin->direction != PinDirection::Input)
    {
        return false;
    }

    if (outputPin->type != inputPin->type)
    {
        return false;
    }

    for (const GraphLink& link : links)
    {
        if (link.outputPinId == outputPinId && link.inputPinId == inputPinId)
        {
            return false;
        }
    }

    return true;
}

bool NodeGraph::AddLink(Asset::AssetID outputPinId, Asset::AssetID inputPinId)
{
    if (!CanCreateLink(outputPinId, inputPinId))
    {
        return false;
    }

    RemoveLinkByInputPin(inputPinId);

    GraphLink link{};
    link.id = GenerateGraphId();
    link.outputPinId = outputPinId;
    link.inputPinId = inputPinId;
    links.push_back(static_cast<GraphLink&&>(link));
    return true;
}

void NodeGraph::RemoveLinkByInputPin(Asset::AssetID inputPinId)
{
    links.erase(
        std::remove_if(
            links.begin(),
            links.end(),
            [inputPinId](const GraphLink& link)
            {
                return link.inputPinId == inputPinId;
            }),
        links.end());
}

bool NodeGraph::RemoveNode(Asset::AssetID nodeId)
{
    auto found = std::find_if(
        nodes.begin(),
        nodes.end(),
        [nodeId](const GraphNode& node)
        {
            return node.id == nodeId;
        });

    if (found == nodes.end())
    {
        return false;
    }

    if (!found->deletable)
    {
        return false;
    }

    std::vector<Asset::AssetID> removedPinIds{};
    removedPinIds.reserve(found->inputs.size() + found->outputs.size());
    for (const GraphPin& pin : found->inputs)
    {
        removedPinIds.push_back(pin.id);
    }
    for (const GraphPin& pin : found->outputs)
    {
        removedPinIds.push_back(pin.id);
    }

    links.erase(
        std::remove_if(
            links.begin(),
            links.end(),
            [&removedPinIds](const GraphLink& link)
            {
                return std::find(removedPinIds.begin(), removedPinIds.end(), link.inputPinId) != removedPinIds.end()
                    || std::find(removedPinIds.begin(), removedPinIds.end(), link.outputPinId) != removedPinIds.end();
            }),
        links.end());

    nodes.erase(found);
    return true;
}

NodeGraph* GraphAsset::FindGraph(Asset::AssetID graphId)
{
    for (NodeGraph& graph : graphs)
    {
        if (graph.id == graphId)
        {
            return &graph;
        }
    }

    return nullptr;
}

const NodeGraph* GraphAsset::FindGraph(Asset::AssetID graphId) const
{
    for (const NodeGraph& graph : graphs)
    {
        if (graph.id == graphId)
        {
            return &graph;
        }
    }

    return nullptr;
}

NodeGraph* GraphAsset::GetRootGraph()
{
    return FindGraph(rootGraphId);
}

const NodeGraph* GraphAsset::GetRootGraph() const
{
    return FindGraph(rootGraphId);
}

} // namespace Genesis::Scene
