/// @file GraphEditor.cpp
/// @brief Reusable Dear ImGui node graph editor canvas implementation.

#include <Genesis/Editor/Graph/GraphEditor.h>

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace Genesis::Editor
{

namespace
{

static constexpr f32 kMinZoom = 0.35f;
static constexpr f32 kMaxZoom = 1.80f;
static constexpr f32 kGridStep = 48.0f;
static constexpr f32 kNodeMinWidth = 220.0f;
static constexpr f32 kNodeMinHeight = 94.0f;
static constexpr f32 kNodeTitleHeight = 30.0f;
static constexpr f32 kNodePinRowStart = 50.0f;
static constexpr f32 kNodePinRowStep = 24.0f;
static constexpr f32 kNodePinRadius = 6.0f;

[[nodiscard]] f32 ClampZoom(f32 zoom)
{
    return std::clamp(zoom, kMinZoom, kMaxZoom);
}

[[nodiscard]] bool IsPointInsideRect(const ImVec2& p, const ImVec2& min, const ImVec2& max)
{
    return (p.x >= min.x && p.y >= min.y && p.x <= max.x && p.y <= max.y);
}

} // namespace

void GraphEditor::SetNodeDoubleClickCallback(NodeDoubleClickCallback callback)
{
    m_onNodeDoubleClick = static_cast<NodeDoubleClickCallback&&>(callback);
}

void GraphEditor::SetCreateStateCallback(CreateStateCallback callback)
{
    m_onCreateState = static_cast<CreateStateCallback&&>(callback);
}

void GraphEditor::SetCreateStateGraphCallback(CreateStateGraphCallback callback)
{
    m_onCreateStateGraph = static_cast<CreateStateGraphCallback&&>(callback);
}

void GraphEditor::SetRenameNodeCallback(RenameNodeCallback callback)
{
    m_onRenameNode = static_cast<RenameNodeCallback&&>(callback);
}

void GraphEditor::SetDeleteNodeCallback(DeleteNodeCallback callback)
{
    m_onDeleteNode = static_cast<DeleteNodeCallback&&>(callback);
}

void GraphEditor::Draw(Scene::NodeGraph& graph, GraphEditorState& state)
{
    ImGuiIO& io = ImGui::GetIO();

    const ImVec2 canvasMin = ImGui::GetCursorScreenPos();
    ImVec2 canvasSize = ImGui::GetContentRegionAvail();
    canvasSize.x = std::max(canvasSize.x, 64.0f);
    canvasSize.y = std::max(canvasSize.y, 64.0f);
    const ImVec2 canvasMax = ImVec2(canvasMin.x + canvasSize.x, canvasMin.y + canvasSize.y);

    ImGui::PushID("GraphEditorCanvas");
    ImGui::InvisibleButton("input", canvasSize,
                           ImGuiButtonFlags_MouseButtonLeft
                           | ImGuiButtonFlags_MouseButtonMiddle
                           | ImGuiButtonFlags_MouseButtonRight);
    ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
    ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelX);
    const bool canvasHovered = ImGui::IsItemHovered();

    ImDrawList* drawList = ImGui::GetWindowDrawList();
    drawList->AddRectFilled(canvasMin, canvasMax, IM_COL32(18, 23, 28, 255), 8.0f);
    drawList->AddRect(canvasMin, canvasMax, IM_COL32(70, 82, 92, 255), 8.0f, 0, 1.0f);

    if (canvasHovered && (io.MouseWheel != 0.0f || io.MouseWheelH != 0.0f))
    {
        const f32 oldZoom = state.zoom;
        const Vec2 graphUnderCursor = ScreenToGraph(io.MousePos, canvasMin, state.panOffset, oldZoom);

        if (io.MouseWheel != 0.0f)
        {
            state.zoom = ClampZoom(state.zoom + io.MouseWheel * state.zoom * 0.12f);
        }

        const f32 newPanX = io.MousePos.x - canvasMin.x - (graphUnderCursor.x * state.zoom);
        const f32 newPanY = io.MousePos.y - canvasMin.y - (graphUnderCursor.y * state.zoom);
        state.panOffset = ImVec2(newPanX, newPanY);

        // Keep local zoom logic in sync even after the canvas claims wheel ownership.
        io.MouseWheel = 0.0f;
        io.MouseWheelH = 0.0f;
    }

    if (canvasHovered && ImGui::IsMouseDragging(ImGuiMouseButton_Middle, 0.0f))
    {
        state.panOffset.x += io.MouseDelta.x;
        state.panOffset.y += io.MouseDelta.y;
    }

    BuildVisuals(graph, state, canvasMin);

    drawList->PushClipRect(canvasMin, canvasMax, true);
    DrawBackgroundGrid(canvasMin, canvasMax, state);
    DrawLinks(graph, state);
    DrawNodes(graph, state);

    state.hoveredPinId = Asset::AssetID::Invalid();
    state.hoveredNodeId = Asset::AssetID::Invalid();

    const PinVisual* hoveredPin = FindHoveredPin(io.MousePos);
    if (hoveredPin != nullptr)
    {
        state.hoveredPinId = hoveredPin->id;
        state.hoveredNodeId = hoveredPin->nodeId;
    }

    if (!state.hoveredNodeId.IsValid())
    {
        state.hoveredNodeId = FindHoveredNode(io.MousePos);
    }

    const bool leftClicked = canvasHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
    if (leftClicked)
    {
        if (hoveredPin != nullptr)
        {
            if (hoveredPin->direction == Scene::GraphPinDirection::Output)
            {
                state.dragStartPinId = hoveredPin->id;
                state.draggedNodeId = Asset::AssetID::Invalid();
            }
        }
        else if (state.hoveredNodeId.IsValid())
        {
            if (!io.KeyCtrl)
            {
                state.selectedNodes.clear();
                state.selectedNodes.insert(state.hoveredNodeId);
            }
            else
            {
                if (state.selectedNodes.find(state.hoveredNodeId) != state.selectedNodes.end())
                {
                    state.selectedNodes.erase(state.hoveredNodeId);
                }
                else
                {
                    state.selectedNodes.insert(state.hoveredNodeId);
                }
            }

            state.draggedNodeId = state.hoveredNodeId;

            if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && m_onNodeDoubleClick)
            {
                m_onNodeDoubleClick(state.hoveredNodeId);
            }
        }
        else
        {
            state.selectedNodes.clear();
            state.draggedNodeId = Asset::AssetID::Invalid();
        }
    }

    if (state.draggedNodeId.IsValid())
    {
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left) && !state.dragStartPinId.IsValid())
        {
            MoveDraggedNodes(graph, state, io.MouseDelta);
        }
        else if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
        {
            state.draggedNodeId = Asset::AssetID::Invalid();
        }
    }

    if (state.dragStartPinId.IsValid())
    {
        const PinVisual* dragStartPin = FindPinVisual(state.dragStartPinId);
        if (dragStartPin == nullptr)
        {
            state.dragStartPinId = Asset::AssetID::Invalid();
        }
        else
        {
            const ImVec2 a = dragStartPin->center;
            const ImVec2 b = io.MousePos;
            const f32 tangent = std::clamp(120.0f * state.zoom, 60.0f, 220.0f);
            drawList->AddBezierCubic(
                a,
                ImVec2(a.x + tangent, a.y),
                ImVec2(b.x - tangent, b.y),
                b,
                IM_COL32(132, 188, 255, 220),
                2.0f);

            if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
            {
                if (hoveredPin != nullptr
                    && hoveredPin->id != dragStartPin->id
                    && dragStartPin->direction == Scene::GraphPinDirection::Output
                    && hoveredPin->direction == Scene::GraphPinDirection::Input
                    && graph.CanCreateLink(dragStartPin->id, hoveredPin->id))
                {
                    const bool created = graph.AddLink(dragStartPin->id, hoveredPin->id);
                    (void)created;
                }

                state.dragStartPinId = Asset::AssetID::Invalid();
            }
        }
    }

    if (canvasHovered
        && ImGui::IsMouseClicked(ImGuiMouseButton_Right)
        && state.hoveredNodeId.IsValid()
        && !state.hoveredPinId.IsValid())
    {
        m_contextNodeId = state.hoveredNodeId;
        ImGui::OpenPopup("node_context");
    }

    if (canvasHovered
        && ImGui::IsMouseClicked(ImGuiMouseButton_Right)
        && !state.hoveredNodeId.IsValid()
        && !state.hoveredPinId.IsValid())
    {
        state.contextMenuGraphPosition = ScreenToGraph(io.MousePos, canvasMin, state.panOffset, state.zoom);
        ImGui::OpenPopup("canvas_context");
    }

    if (canvasHovered && ImGui::IsKeyPressed(ImGuiKey_Delete, false) && !state.selectedNodes.empty())
    {
        std::vector<Asset::AssetID> toDelete{};
        toDelete.reserve(state.selectedNodes.size());
        for (const Asset::AssetID nodeId : state.selectedNodes)
        {
            toDelete.push_back(nodeId);
        }

        for (const Asset::AssetID nodeId : toDelete)
        {
            if (m_onDeleteNode)
            {
                m_onDeleteNode(nodeId);
            }
            else
            {
                static_cast<void>(graph.RemoveNode(nodeId));
            }
        }

        state.selectedNodes.clear();
        state.draggedNodeId = Asset::AssetID::Invalid();
        if (m_contextNodeId.IsValid())
        {
            m_contextNodeId = Asset::AssetID::Invalid();
        }
    }

    if (ImGui::BeginPopup("node_context"))
    {
        Scene::GraphNode* contextNode = graph.FindNode(m_contextNodeId);
        const bool canEditNode = (contextNode != nullptr && contextNode->deletable);

        if (ImGui::MenuItem("Rename", nullptr, false, canEditNode))
        {
            m_renameNodeId = m_contextNodeId;
            const char* currentName = (contextNode != nullptr && !contextNode->name.empty())
                ? contextNode->name.c_str()
                : "Node";
            std::snprintf(m_renameBuffer, sizeof(m_renameBuffer), "%s", currentName);
            m_openRenamePopupNextFrame = true;
            ImGui::CloseCurrentPopup();
        }

        if (ImGui::MenuItem("Delete", "Del", false, canEditNode))
        {
            if (m_onDeleteNode)
            {
                m_onDeleteNode(m_contextNodeId);
            }
            else
            {
                static_cast<void>(graph.RemoveNode(m_contextNodeId));
            }

            state.selectedNodes.erase(m_contextNodeId);
            if (state.draggedNodeId == m_contextNodeId)
            {
                state.draggedNodeId = Asset::AssetID::Invalid();
            }
            m_contextNodeId = Asset::AssetID::Invalid();
            ImGui::CloseCurrentPopup();
        }

        ImGui::EndPopup();
    }

    if (m_openRenamePopupNextFrame)
    {
        ImGui::OpenPopup("rename_node");
        m_openRenamePopupNextFrame = false;
    }

    if (ImGui::BeginPopup("rename_node"))
    {
        ImGui::SetNextItemWidth(220.0f);
        const bool submitted = ImGui::InputText(
            "##RenameNodeText",
            m_renameBuffer,
            sizeof(m_renameBuffer),
            ImGuiInputTextFlags_AutoSelectAll | ImGuiInputTextFlags_EnterReturnsTrue);
        if (ImGui::IsWindowAppearing())
        {
            ImGui::SetKeyboardFocusHere(-1);
        }

        if (submitted)
        {
            if (Scene::GraphNode* node = graph.FindNode(m_renameNodeId))
            {
                node->name = m_renameBuffer;
            }

            if (m_onRenameNode)
            {
                m_onRenameNode(m_renameNodeId, std::string(m_renameBuffer));
            }
            ImGui::CloseCurrentPopup();
        }

        ImGui::SameLine();
        if (ImGui::Button("Apply"))
        {
            if (Scene::GraphNode* node = graph.FindNode(m_renameNodeId))
            {
                node->name = m_renameBuffer;
            }

            if (m_onRenameNode)
            {
                m_onRenameNode(m_renameNodeId, std::string(m_renameBuffer));
            }
            ImGui::CloseCurrentPopup();
        }

        ImGui::EndPopup();
    }

    if (ImGui::BeginPopup("canvas_context"))
    {
        if (ImGui::BeginMenu("Create State"))
        {
            const bool canCreateState = static_cast<bool>(m_onCreateState);
            if (ImGui::MenuItem("Direct Clip", nullptr, false, canCreateState) && m_onCreateState)
            {
                m_onCreateState(GraphCreateStateType::DirectClip, state.contextMenuGraphPosition);
            }
            if (ImGui::MenuItem("Blend 1D", nullptr, false, canCreateState) && m_onCreateState)
            {
                m_onCreateState(GraphCreateStateType::Blend1D, state.contextMenuGraphPosition);
            }
            if (ImGui::MenuItem("Blend 2D", nullptr, false, canCreateState) && m_onCreateState)
            {
                m_onCreateState(GraphCreateStateType::Blend2D, state.contextMenuGraphPosition);
            }

            ImGui::EndMenu();
        }

        ImGui::Separator();
        if (ImGui::MenuItem("Reset Graph View"))
        {
            state.panOffset = ImVec2(0.0f, 0.0f);
            state.zoom = 1.0f;
        }

        const bool canCreateStateGraph = static_cast<bool>(m_onCreateStateGraph);
        if (ImGui::MenuItem("Create State Graph", nullptr, false, canCreateStateGraph) && m_onCreateStateGraph)
        {
            m_onCreateStateGraph(state.contextMenuGraphPosition);
        }

        ImGui::EndPopup();
    }

    drawList->PopClipRect();
    ImGui::PopID();
}

ImVec2 GraphEditor::GraphToScreen(const Vec2& graphPosition,
                                  const ImVec2& canvasOrigin,
                                  const ImVec2& panOffset,
                                  f32 zoom)
{
    return ImVec2(
        canvasOrigin.x + panOffset.x + (graphPosition.x * zoom),
        canvasOrigin.y + panOffset.y + (graphPosition.y * zoom));
}

Vec2 GraphEditor::ScreenToGraph(const ImVec2& screenPosition,
                                const ImVec2& canvasOrigin,
                                const ImVec2& panOffset,
                                f32 zoom)
{
    const f32 safeZoom = std::max(zoom, 0.001f);
    return Vec2(
        (screenPosition.x - canvasOrigin.x - panOffset.x) / safeZoom,
        (screenPosition.y - canvasOrigin.y - panOffset.y) / safeZoom);
}

ImU32 GraphEditor::ResolvePinColor(Scene::GraphPinType type)
{
    switch (type)
    {
        case Scene::GraphPinType::Pose: return IM_COL32(110, 197, 255, 255);
        case Scene::GraphPinType::Float: return IM_COL32(132, 214, 151, 255);
        case Scene::GraphPinType::Bool: return IM_COL32(252, 210, 109, 255);
        case Scene::GraphPinType::Int: return IM_COL32(255, 172, 104, 255);
        case Scene::GraphPinType::Trigger: return IM_COL32(255, 120, 120, 255);
        default: return IM_COL32(194, 194, 194, 255);
    }
}

const GraphEditor::PinVisual* GraphEditor::FindPinVisual(Asset::AssetID pinId) const
{
    for (const PinVisual& pin : m_pinVisuals)
    {
        if (pin.id == pinId)
        {
            return &pin;
        }
    }

    return nullptr;
}

const GraphEditor::PinVisual* GraphEditor::FindHoveredPin(const ImVec2& mousePosition) const
{
    const f32 radiusSq = (kNodePinRadius + 4.0f) * (kNodePinRadius + 4.0f);
    for (auto it = m_pinVisuals.rbegin(); it != m_pinVisuals.rend(); ++it)
    {
        const f32 dx = mousePosition.x - it->center.x;
        const f32 dy = mousePosition.y - it->center.y;
        if ((dx * dx + dy * dy) <= radiusSq)
        {
            return &(*it);
        }
    }

    return nullptr;
}

Asset::AssetID GraphEditor::FindHoveredNode(const ImVec2& mousePosition) const
{
    for (auto it = m_nodeVisuals.rbegin(); it != m_nodeVisuals.rend(); ++it)
    {
        if (IsPointInsideRect(mousePosition, it->min, it->max))
        {
            return it->id;
        }
    }

    return Asset::AssetID::Invalid();
}

void GraphEditor::DrawBackgroundGrid(const ImVec2& canvasMin, const ImVec2& canvasMax, const GraphEditorState& state) const
{
    ImDrawList* drawList = ImGui::GetWindowDrawList();

    const f32 scaled = std::max(kGridStep * state.zoom, 12.0f);
    const f32 offsetX = std::fmod(state.panOffset.x, scaled);
    const f32 offsetY = std::fmod(state.panOffset.y, scaled);

    for (f32 x = canvasMin.x + offsetX; x < canvasMax.x; x += scaled)
    {
        drawList->AddLine(ImVec2(x, canvasMin.y), ImVec2(x, canvasMax.y), IM_COL32(58, 65, 72, 85), 1.0f);
    }

    for (f32 y = canvasMin.y + offsetY; y < canvasMax.y; y += scaled)
    {
        drawList->AddLine(ImVec2(canvasMin.x, y), ImVec2(canvasMax.x, y), IM_COL32(58, 65, 72, 85), 1.0f);
    }
}

void GraphEditor::BuildVisuals(Scene::NodeGraph& graph, GraphEditorState& state, const ImVec2& canvasMin)
{
    m_pinVisuals.clear();
    m_nodeVisuals.clear();

    for (Scene::GraphNode& node : graph.nodes)
    {
        const usize maxPinRows = std::max(node.inputs.size(), node.outputs.size());
        const f32 requiredHeight = std::max(kNodeMinHeight, kNodePinRowStart + (static_cast<f32>(maxPinRows) * kNodePinRowStep));
        node.size.x = std::max(node.size.x, kNodeMinWidth);
        node.size.y = std::max(node.size.y, requiredHeight);

        const ImVec2 nodeMin = GraphToScreen(node.position, canvasMin, state.panOffset, state.zoom);
        const ImVec2 nodeSize = ImVec2(node.size.x * state.zoom, node.size.y * state.zoom);
        const ImVec2 nodeMax = ImVec2(nodeMin.x + nodeSize.x, nodeMin.y + nodeSize.y);

        m_nodeVisuals.push_back(NodeVisual{node.id, nodeMin, nodeMax});

        for (usize pinIndex = 0u; pinIndex < node.inputs.size(); ++pinIndex)
        {
            Scene::GraphPin& pin = node.inputs[pinIndex];
            pin.nodeId = node.id;

            const Vec2 graphPinPosition(
                node.position.x + 12.0f,
                node.position.y + kNodePinRowStart + (static_cast<f32>(pinIndex) * kNodePinRowStep));

            m_pinVisuals.push_back(PinVisual{
                pin.id,
                node.id,
                pin.direction,
                pin.type,
                GraphToScreen(graphPinPosition, canvasMin, state.panOffset, state.zoom),
                pin.name.c_str()});
        }

        for (usize pinIndex = 0u; pinIndex < node.outputs.size(); ++pinIndex)
        {
            Scene::GraphPin& pin = node.outputs[pinIndex];
            pin.nodeId = node.id;

            const Vec2 graphPinPosition(
                node.position.x + node.size.x - 12.0f,
                node.position.y + kNodePinRowStart + (static_cast<f32>(pinIndex) * kNodePinRowStep));

            m_pinVisuals.push_back(PinVisual{
                pin.id,
                node.id,
                pin.direction,
                pin.type,
                GraphToScreen(graphPinPosition, canvasMin, state.panOffset, state.zoom),
                pin.name.c_str()});
        }
    }
}

void GraphEditor::DrawLinks(Scene::NodeGraph& graph, const GraphEditorState& state) const
{
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    const f32 tangent = std::clamp(140.0f * state.zoom, 70.0f, 260.0f);

    for (const Scene::GraphLink& link : graph.links)
    {
        const PinVisual* outputPin = FindPinVisual(link.outputPinId);
        const PinVisual* inputPin = FindPinVisual(link.inputPinId);
        if (outputPin == nullptr || inputPin == nullptr)
        {
            continue;
        }

        const ImU32 color = IM_COL32(126, 178, 242, 225);
        const f32 thickness = std::max(1.5f, 2.2f * state.zoom);
        drawList->AddBezierCubic(
            outputPin->center,
            ImVec2(outputPin->center.x + tangent, outputPin->center.y),
            ImVec2(inputPin->center.x - tangent, inputPin->center.y),
            inputPin->center,
            color,
            thickness);
    }
}

void GraphEditor::DrawNodes(Scene::NodeGraph& graph, const GraphEditorState& state) const
{
    ImDrawList* drawList = ImGui::GetWindowDrawList();

    for (usize nodeIndex = 0u; nodeIndex < graph.nodes.size() && nodeIndex < m_nodeVisuals.size(); ++nodeIndex)
    {
        const Scene::GraphNode& node = graph.nodes[nodeIndex];
        const NodeVisual& visual = m_nodeVisuals[nodeIndex];
        const bool selected = (state.selectedNodes.find(node.id) != state.selectedNodes.end());

        const ImU32 nodeShadow = IM_COL32(0, 0, 0, 80);
        const ImU32 nodeBody = selected ? IM_COL32(46, 58, 70, 245) : IM_COL32(36, 45, 54, 235);
        const ImU32 nodeTitle = selected ? IM_COL32(58, 116, 170, 255) : IM_COL32(48, 88, 122, 255);
        const ImU32 nodeBorder = selected ? IM_COL32(147, 210, 255, 255) : IM_COL32(84, 100, 114, 255);

        drawList->AddRectFilled(
            ImVec2(visual.min.x + 4.0f, visual.min.y + 4.0f),
            ImVec2(visual.max.x + 4.0f, visual.max.y + 4.0f),
            nodeShadow,
            8.0f);

        drawList->AddRectFilled(visual.min, visual.max, nodeBody, 8.0f);

        const f32 titleHeight = std::max(18.0f, kNodeTitleHeight * state.zoom);
        drawList->AddRectFilled(
            visual.min,
            ImVec2(visual.max.x, visual.min.y + titleHeight),
            nodeTitle,
            8.0f,
            ImDrawFlags_RoundCornersTop);

        drawList->AddRect(visual.min, visual.max, nodeBorder, 8.0f, 0, selected ? 2.0f : 1.0f);

        const char* title = node.name.empty() ? node.type.c_str() : node.name.c_str();
        const f32 titleFontSize = std::clamp(14.0f * state.zoom, 10.0f, 20.0f);
        drawList->AddText(nullptr,
                          titleFontSize,
                          ImVec2(visual.min.x + 14.0f * state.zoom, visual.min.y + 7.0f * state.zoom),
                          IM_COL32(235, 242, 255, 255),
                          title);

        for (const PinVisual& pin : m_pinVisuals)
        {
            if (pin.nodeId != node.id)
            {
                continue;
            }

            const ImU32 pinColor = ResolvePinColor(pin.type);
            const f32 radius = std::max(3.5f, kNodePinRadius * state.zoom);
            drawList->AddCircleFilled(pin.center, radius, pinColor, 18);
            drawList->AddCircle(pin.center, radius + 1.0f, IM_COL32(14, 18, 24, 235), 18, 1.0f);

            const f32 pinFontSize = std::clamp(12.0f * state.zoom, 9.0f, 16.0f);
            if (pin.direction == Scene::GraphPinDirection::Input)
            {
                drawList->AddText(
                    nullptr,
                    pinFontSize,
                    ImVec2(pin.center.x + (10.0f * state.zoom), pin.center.y - (pinFontSize * 0.45f)),
                    IM_COL32(216, 224, 233, 255),
                    pin.name);
            }
            else
            {
                const ImVec2 textSize = ImGui::CalcTextSize(pin.name);
                drawList->AddText(
                    nullptr,
                    pinFontSize,
                    ImVec2(pin.center.x - (textSize.x + 10.0f * state.zoom), pin.center.y - (pinFontSize * 0.45f)),
                    IM_COL32(216, 224, 233, 255),
                    pin.name);
            }
        }
    }
}

void GraphEditor::MoveDraggedNodes(Scene::NodeGraph& graph, GraphEditorState& state, const ImVec2& mouseDelta) const
{
    if (std::abs(mouseDelta.x) <= 0.0001f && std::abs(mouseDelta.y) <= 0.0001f)
    {
        return;
    }

    const f32 invZoom = 1.0f / std::max(state.zoom, 0.001f);
    const Vec2 graphDelta(mouseDelta.x * invZoom, mouseDelta.y * invZoom);

    const bool dragSelection = (state.selectedNodes.find(state.draggedNodeId) != state.selectedNodes.end())
        && !state.selectedNodes.empty();
    for (Scene::GraphNode& node : graph.nodes)
    {
        const bool shouldMove = dragSelection
            ? (state.selectedNodes.find(node.id) != state.selectedNodes.end())
            : (node.id == state.draggedNodeId);

        if (shouldMove)
        {
            node.position.x += graphDelta.x;
            node.position.y += graphDelta.y;
        }
    }
}

} // namespace Genesis::Editor
