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
    using GraphChangedCallback = std::function<void()>;
    using CanRenameNodeCallback = std::function<bool(const Scene::GraphNode& node)>;
    using PinDragCreateNodeCallback = std::function<void(const std::string& nodeTypeId, const Vec2& graphPosition, Asset::AssetID sourcePinId)>;
    using PinDragPaletteProvider = std::function<std::vector<NodePaletteEntry>(Asset::AssetID sourcePinId,
                                                                                Scene::GraphPinType sourceType,
                                                                                Scene::GraphPinDirection sourceDirection)>;
    using BreakPinCallback = std::function<void(Asset::AssetID pinId, const Vec2& graphPosition)>;
    using ReconstructPinCallback = std::function<void(Asset::AssetID pinId, u32 axisIndex, const Vec2& graphPosition)>;
    using BeforeGraphEditCallback = std::function<void()>;

    void SetCreateNodeCallback(CreateNodeCallback callback);
    void SetRenameNodeCallback(RenameNodeCallback callback);
    void SetDeleteNodeCallback(DeleteNodeCallback callback);
    void SetNodeDoubleClickCallback(NodeDoubleClickCallback callback);
    void SetGetNodeStyleCallback(GetNodeStyleCallback callback);
    void SetGraphChangedCallback(GraphChangedCallback callback);
    void SetCanRenameNodeCallback(CanRenameNodeCallback callback);
    void SetPinDragCreateNodeCallback(PinDragCreateNodeCallback callback);
    void SetPinDragPaletteProvider(PinDragPaletteProvider callback);
    void SetBreakPinCallback(BreakPinCallback callback);
    void SetReconstructPinCallback(ReconstructPinCallback callback);
    void SetBeforeGraphEditCallback(BeforeGraphEditCallback callback);

    void SetNodePalette(Span<const NodePaletteEntry> palette);
    void SetGridStep(f32 step);

    void Draw(Scene::NodeGraph& graph, UniversalGraphEditorState& state);
    void RequestFrameSelection(UniversalGraphEditorState& state) const;
    void RequestFrameAll(UniversalGraphEditorState& state) const;
    void SelectAll(Scene::NodeGraph& graph, UniversalGraphEditorState& state) const;
    void DeleteSelection(Scene::NodeGraph& graph, UniversalGraphEditorState& state);

private:
    struct PinVisual
    {
        Asset::AssetID id = Asset::AssetID::Invalid();
        Asset::AssetID nodeId = Asset::AssetID::Invalid();
        Scene::GraphPinDirection direction = Scene::GraphPinDirection::Input;
        Scene::GraphPinType type = Scene::GraphPinType::Pose;
        ImVec2 center = ImVec2(0.0f, 0.0f);
        f32 radius = 3.0f;
        const char* name = "";
    };

    struct NodeVisual
    {
        Asset::AssetID id = Asset::AssetID::Invalid();
        ImVec2 min = ImVec2(0.0f, 0.0f);
        ImVec2 max = ImVec2(0.0f, 0.0f);
        f32 scale = 1.0f;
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
    [[nodiscard]] bool DrawCanvasControls(const ImVec2& canvasMin, const ImVec2& canvasMax, Scene::NodeGraph& graph, UniversalGraphEditorState& state);
    void DrawMinimap(const ImVec2& canvasMin, const ImVec2& canvasMax, const Scene::NodeGraph& graph, const UniversalGraphEditorState& state) const;
    void DrawMarquee(const UniversalGraphEditorState& state) const;
    void BuildVisuals(Scene::NodeGraph& graph, UniversalGraphEditorState& state, const ImVec2& canvasMin);
    void DrawLinks(Scene::NodeGraph& graph, const UniversalGraphEditorState& state) const;
    void DrawNodes(Scene::NodeGraph& graph, const UniversalGraphEditorState& state) const;
    void MoveDraggedNodes(Scene::NodeGraph& graph, UniversalGraphEditorState& state, const ImVec2& mouseDelta);
    void ApplyMarqueeSelection(Scene::NodeGraph& graph, UniversalGraphEditorState& state);
    void FrameGraph(Scene::NodeGraph& graph,
                    UniversalGraphEditorState& state,
                    const ImVec2& canvasSize,
                    bool selectionOnly) const;
    void DuplicateSelection(Scene::NodeGraph& graph, UniversalGraphEditorState& state);
    void MarkGraphChanged() const;

    void DrawContextMenu(Scene::NodeGraph& graph, UniversalGraphEditorState& state);
    void DrawRenamePopup(Scene::NodeGraph& graph);
    void DrawPinDragCreatePopup(Scene::NodeGraph& graph, UniversalGraphEditorState& state);

private:
    CreateNodeCallback m_onCreateNode{};
    RenameNodeCallback m_onRenameNode{};
    DeleteNodeCallback m_onDeleteNode{};
    NodeDoubleClickCallback m_onNodeDoubleClick{};
    GetNodeStyleCallback m_getNodeStyle{};
    GraphChangedCallback m_onGraphChanged{};
    CanRenameNodeCallback m_canRenameNode{};
    PinDragCreateNodeCallback m_onPinDragCreateNode{};
    PinDragPaletteProvider m_getPinDragPalette{};
    BreakPinCallback m_onBreakPin{};
    ReconstructPinCallback m_onReconstructPin{};
    BeforeGraphEditCallback m_onBeforeGraphEdit{};

    std::vector<NodePaletteEntry> m_palette{};
    f32 m_gridStep = 24.0f;

    Asset::AssetID m_contextNodeId = Asset::AssetID::Invalid();
    Asset::AssetID m_contextPinId = Asset::AssetID::Invalid();
    i32 m_contextAxisIndex = -1;
    Asset::AssetID m_renameNodeId = Asset::AssetID::Invalid();
    char m_renameBuffer[128] = {};
    char m_contextSearch[64] = {};
    char m_pinDragSearch[64] = {};
    bool m_openRenamePopupNextFrame = false;

    std::vector<PinVisual> m_pinVisuals{};
    std::vector<NodeVisual> m_nodeVisuals{};
};

} // namespace Genesis::Editor
