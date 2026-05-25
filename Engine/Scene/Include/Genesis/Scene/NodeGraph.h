#pragma once

/// @file NodeGraph.h
/// @brief Generic node graph primitives used by authoring/runtime graph systems.

#include <Genesis/Core/Types.h>
#include <Genesis/Asset/AssetID.h>
#include <Genesis/Core/Math/Quat.h>
#include <Genesis/Core/Math/Vec2.h>
#include <Genesis/Core/Math/Vec3.h>

#include <string>
#include <vector>

namespace Genesis::Scene
{

enum class GraphPinDirection : u8
{
    Input = 0,
    Output,
};

enum class GraphPinType : u8
{
    Pose = 0,
    Float,
    Bool,
    Int,
    Trigger,
    Exec,
    Vec2,
    Vec3,
    Rotation,
    Vec4,
    String,
    Object,
    AssetID,
    Color,
};

using PinDirection = GraphPinDirection;
using PinType = GraphPinType;

struct GraphPin
{
    Asset::AssetID id = Asset::AssetID::Invalid();
    std::string    name{};
    GraphPinDirection direction = GraphPinDirection::Input;
    GraphPinType      type = GraphPinType::Pose;
    Asset::AssetID    nodeId = Asset::AssetID::Invalid();

    f32  pinFloat = 0.0f;
    bool pinBool  = false;
    Vec3 pinVec3  = Vec3::Zero();
    Quat pinRotation = Quat::Identity();
};

struct GraphNode
{
    Asset::AssetID        id = Asset::AssetID::Invalid();
    std::string           type{};
    std::string           name{};
    Vec2                  position = Vec2::Zero();
    Vec2                  size = Vec2::Zero();
    bool                  deletable = true;
    Asset::AssetID        subGraphId = Asset::AssetID::Invalid();
    std::vector<GraphPin> inputs{};
    std::vector<GraphPin> outputs{};
};

struct GraphLink
{
    Asset::AssetID id = Asset::AssetID::Invalid();
    Asset::AssetID outputPinId = Asset::AssetID::Invalid();
    Asset::AssetID inputPinId = Asset::AssetID::Invalid();
};

struct NodeGraph
{
    Asset::AssetID          id = Asset::AssetID::Invalid();
    std::string             name{};
    std::vector<GraphNode>  nodes{};
    std::vector<GraphLink>  links{};

    [[nodiscard]] GraphNode* FindNode(Asset::AssetID nodeId);
    [[nodiscard]] const GraphNode* FindNode(Asset::AssetID nodeId) const;

    [[nodiscard]] GraphPin* FindPin(Asset::AssetID pinId);
    [[nodiscard]] const GraphPin* FindPin(Asset::AssetID pinId) const;

    [[nodiscard]] bool CanCreateLink(Asset::AssetID outputPinId, Asset::AssetID inputPinId) const;
    [[nodiscard]] bool AddLink(Asset::AssetID outputPinId, Asset::AssetID inputPinId);

    void RemoveLinkByInputPin(Asset::AssetID inputPinId);
    bool RemoveNode(Asset::AssetID nodeId);
};

struct GraphAsset
{
    std::vector<NodeGraph> graphs{};
    Asset::AssetID         rootGraphId = Asset::AssetID::Invalid();

    [[nodiscard]] NodeGraph* FindGraph(Asset::AssetID graphId);
    [[nodiscard]] const NodeGraph* FindGraph(Asset::AssetID graphId) const;

    [[nodiscard]] NodeGraph* GetRootGraph();
    [[nodiscard]] const NodeGraph* GetRootGraph() const;
};

struct GraphInstance
{
    Asset::AssetID rootGraphId = Asset::AssetID::Invalid();
};

[[nodiscard]] Asset::AssetID GenerateGraphId();

} // namespace Genesis::Scene
