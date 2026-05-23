#pragma once

/// @file UniversalGraphEditor.h
/// @brief Domain-agnostic Dear ImGui node graph editor canvas.
/// @details Reusable for any graph system (Flow Graph, Animation, Material Editor).
///          Supports configurable grid, node category colors, expanded pin types,
///          exec arrowheads, and external node palette population.

#include <Genesis/Editor/Graph/UniversalGraphEditorState.h>
#include <Genesis/Scene/NodeGraph.h>

#include <Genesis/Core/Containers/Span.h>

#include <functional>
#include <string>
#include <vector>

namespace Genesis::Editor
{

struct NodePaletteEntry
{
    std::string typeId{};
    std::string displayName{};
    std::string category{};
    ImU32 categoryColor = IM_COL32(48, 88, 122, 255);
};

struct NodeStyle
{
    ImU32 titleColor = IM_COL32(48, 88, 122, 255);
    ImU32 bodyColor = IM_COL32(36, 45, 54, 235);
};

class UniversalGraphEditor
{
public:
    using CreateNodeCallback = std::function<void(const std::string& nodeTypeId, const Vec2& graphPosition)>;
    using RenameNodeCallback = std::function<void(Asset::AssetID nodeId, const std::string& newName)>;
    using DeleteNodeCallback = std::function<void(Asset::AssetID nodeId)>;
    using NodeDoubleClickCallback = std::function<void(Asset::AssetID nodeId)>;
    using GetNodeStyleCallback = std::function<NodeStyle(const std::string& nodeType)>;

    void SetCreateNodeCallback(CreateNodeCallback callback);
    void SetRenameNodeCallback(RenameNodeCallback callback);
    void SetDeleteNodeCallback(DeleteNodeCallback callback);
    void SetNodeDoubleClickCallback(NodeDoubleClickCallback callback);
    void SetGetNodeStyleCallback(GetNodeStyleCallback callback);

    void SetNodePalette(Span<const NodePaletteEntry> palette);
    void SetGridStep(f32 step);

    void Draw(Scene::NodeGraph& graph, UniversalGraphEditorState& state);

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
    [[nodiscard]] NodeStyle ResolveNodeStyle(const std::string& nodeType) const;

    [[nodiscard]] const PinVisual* FindPinVisual(Asset::AssetID pinId) const;
    [[nodiscard]] const PinVisual* FindHoveredPin(const ImVec2& mousePosition) const;
    [[nodiscard]] Asset::AssetID FindHoveredNode(const ImVec2& mousePosition) const;

    void DrawBackgroundGrid(const ImVec2& canvasMin, const ImVec2& canvasMax, const UniversalGraphEditorState& state) const;
    void BuildVisuals(Scene::NodeGraph& graph, UniversalGraphEditorState& state, const ImVec2& canvasMin);
    void DrawLinks(Scene::NodeGraph& graph, const UniversalGraphEditorState& state) const;
    void DrawNodes(Scene::NodeGraph& graph, const UniversalGraphEditorState& state) const;
    void MoveDraggedNodes(Scene::NodeGraph& graph, UniversalGraphEditorState& state, const ImVec2& mouseDelta) const;

    void DrawContextMenu(Scene::NodeGraph& graph, UniversalGraphEditorState& state);
    void DrawRenamePopup(Scene::NodeGraph& graph);

private:
    CreateNodeCallback m_onCreateNode{};
    RenameNodeCallback m_onRenameNode{};
    DeleteNodeCallback m_onDeleteNode{};
    NodeDoubleClickCallback m_onNodeDoubleClick{};
    GetNodeStyleCallback m_getNodeStyle{};

    std::vector<NodePaletteEntry> m_palette{};
    f32 m_gridStep = 24.0f;

    Asset::AssetID m_contextNodeId = Asset::AssetID::Invalid();
    Asset::AssetID m_renameNodeId = Asset::AssetID::Invalid();
    char m_renameBuffer[128] = {};
    bool m_openRenamePopupNextFrame = false;

    std::vector<PinVisual> m_pinVisuals{};
    std::vector<NodeVisual> m_nodeVisuals{};
};

} // namespace Genesis::Editor
