#pragma once

/// @file GraphEditor.h
/// @brief Reusable Dear ImGui node graph editor canvas.

#include <Genesis/Editor/Graph/GraphEditorState.h>
#include <Genesis/Scene/NodeGraph.h>

#include <functional>
#include <string>
#include <vector>

namespace Genesis::Editor
{

enum class GraphCreateStateType : u8
{
    DirectClip = 0,
    Blend1D,
    Blend2D,
};

class GraphEditor
{
public:
    using NodeDoubleClickCallback = std::function<void(Asset::AssetID nodeId)>;
    using CreateStateCallback = std::function<void(GraphCreateStateType stateType, const Vec2& graphPosition)>;
    using CreateStateGraphCallback = std::function<void(const Vec2& graphPosition)>;
    using RenameNodeCallback = std::function<void(Asset::AssetID nodeId, const std::string& newName)>;
    using DeleteNodeCallback = std::function<void(Asset::AssetID nodeId)>;

    void SetNodeDoubleClickCallback(NodeDoubleClickCallback callback);
    void SetCreateStateCallback(CreateStateCallback callback);
    void SetCreateStateGraphCallback(CreateStateGraphCallback callback);
    void SetRenameNodeCallback(RenameNodeCallback callback);
    void SetDeleteNodeCallback(DeleteNodeCallback callback);

    void Draw(Scene::NodeGraph& graph, GraphEditorState& state);

private:
    struct PinVisual
    {
        Asset::AssetID id = Asset::AssetID::Invalid();
        Asset::AssetID nodeId = Asset::AssetID::Invalid();
        Scene::GraphPinDirection direction = Scene::GraphPinDirection::Input;
        Scene::GraphPinType type = Scene::GraphPinType::Pose;
        ImVec2 center = ImVec2(0.0f, 0.0f);
        const char* name = "";
    };

    struct NodeVisual
    {
        Asset::AssetID id = Asset::AssetID::Invalid();
        ImVec2 min = ImVec2(0.0f, 0.0f);
        ImVec2 max = ImVec2(0.0f, 0.0f);
    };

    [[nodiscard]] static ImVec2 GraphToScreen(const Vec2& graphPosition,
                                              const ImVec2& canvasOrigin,
                                              const ImVec2& panOffset,
                                              f32 zoom);

    [[nodiscard]] static Vec2 ScreenToGraph(const ImVec2& screenPosition,
                                            const ImVec2& canvasOrigin,
                                            const ImVec2& panOffset,
                                            f32 zoom);

    [[nodiscard]] static ImU32 ResolvePinColor(Scene::GraphPinType type);

    [[nodiscard]] const PinVisual* FindPinVisual(Asset::AssetID pinId) const;
    [[nodiscard]] const PinVisual* FindHoveredPin(const ImVec2& mousePosition) const;
    [[nodiscard]] Asset::AssetID FindHoveredNode(const ImVec2& mousePosition) const;

    void DrawBackgroundGrid(const ImVec2& canvasMin, const ImVec2& canvasMax, const GraphEditorState& state) const;
    void BuildVisuals(Scene::NodeGraph& graph, GraphEditorState& state, const ImVec2& canvasMin);
    void DrawLinks(Scene::NodeGraph& graph, const GraphEditorState& state) const;
    void DrawNodes(Scene::NodeGraph& graph, const GraphEditorState& state) const;
    void MoveDraggedNodes(Scene::NodeGraph& graph, GraphEditorState& state, const ImVec2& mouseDelta) const;

private:
    NodeDoubleClickCallback m_onNodeDoubleClick{};
    CreateStateCallback m_onCreateState{};
    CreateStateGraphCallback m_onCreateStateGraph{};
    RenameNodeCallback m_onRenameNode{};
    DeleteNodeCallback m_onDeleteNode{};

    Asset::AssetID m_contextNodeId = Asset::AssetID::Invalid();
    Asset::AssetID m_renameNodeId = Asset::AssetID::Invalid();
    char m_renameBuffer[128] = {};
    bool m_openRenamePopupNextFrame = false;

    std::vector<PinVisual> m_pinVisuals{};
    std::vector<NodeVisual> m_nodeVisuals{};
};

} // namespace Genesis::Editor
