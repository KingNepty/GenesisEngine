/// @file UniversalGraphEditor.cpp
/// @brief Domain-agnostic Dear ImGui node graph editor canvas implementation.

#include <Genesis/Editor/Graph/UniversalGraphEditor.h>

#include <imgui.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <unordered_map>

namespace Genesis::Editor
{

namespace
{

static constexpr f32 kMinZoom = 0.35f;
static constexpr f32 kMaxZoom = 2.25f;
static constexpr f32 kInlineEditMinZoom = 0.82f;
static constexpr f32 kInlineOverviewMinZoom = 0.62f;
static constexpr f32 kMarqueeThreshold = 4.0f;
static constexpr const char* kNodePaletteDragDropPayload = "GENESIS_FLOW_NODE_TYPE";

struct RotationPinEditState
{
    Quat cachedRotation = Quat::Identity();
    Vec3 cachedEulerDegrees = Vec3::Zero();
    bool hasCachedValue = false;
};

static std::unordered_map<u64, RotationPinEditState> s_rotationPinEditStates{};

[[nodiscard]] u64 PackGraphId(Asset::AssetID id)
{
    return (static_cast<u64>(id.high) << 32u) ^ static_cast<u64>(id.low);
}

[[nodiscard]] Quat NormalizeRotationForUi(Quat rotation)
{
    if (rotation.LengthSquared() < kSmallEpsilon)
    {
        return Quat::Identity();
    }

    return rotation.Normalized();
}

[[nodiscard]] f32 NormalizeDegreesForDisplay(f32 degrees)
{
    f32 normalized = std::fmod(degrees + 180.0f, 360.0f);
    if (normalized < 0.0f)
    {
        normalized += 360.0f;
    }

    return normalized - 180.0f;
}

[[nodiscard]] f32 WrappedDeltaDegreesForDisplay(f32 from, f32 to)
{
    return NormalizeDegreesForDisplay(to - from);
}

[[nodiscard]] f32 EulerDistanceForDisplay(Vec3 a, Vec3 b)
{
    const f32 dx = WrappedDeltaDegreesForDisplay(a.x, b.x);
    const f32 dy = WrappedDeltaDegreesForDisplay(a.y, b.y);
    const f32 dz = WrappedDeltaDegreesForDisplay(a.z, b.z);
    return std::fabs(dx) + std::fabs(dy) + std::fabs(dz);
}

[[nodiscard]] Vec3 ChooseDisplayEulerDegrees(Quat rotation, const Vec3* continuityHint)
{
    f32 pitch = 0.0f;
    f32 yaw = 0.0f;
    f32 roll = 0.0f;
    NormalizeRotationForUi(rotation).ToEuler(pitch, yaw, roll);

    const Vec3 primaryEulerDegrees(RadToDeg(pitch), RadToDeg(yaw), RadToDeg(roll));
    const Vec3 alternateEulerDegrees(
        NormalizeDegreesForDisplay(primaryEulerDegrees.x + 180.0f),
        NormalizeDegreesForDisplay(180.0f - primaryEulerDegrees.y),
        NormalizeDegreesForDisplay(primaryEulerDegrees.z + 180.0f));

    if (continuityHint != nullptr)
    {
        const f32 primaryDistance = EulerDistanceForDisplay(*continuityHint, primaryEulerDegrees);
        const f32 alternateDistance = EulerDistanceForDisplay(*continuityHint, alternateEulerDegrees);
        return (alternateDistance < primaryDistance) ? alternateEulerDegrees : primaryEulerDegrees;
    }

    const f32 primarySpill = std::fabs(primaryEulerDegrees.x) + std::fabs(primaryEulerDegrees.z);
    const f32 alternateSpill = std::fabs(alternateEulerDegrees.x) + std::fabs(alternateEulerDegrees.z);
    return (alternateSpill < primarySpill) ? alternateEulerDegrees : primaryEulerDegrees;
}

[[nodiscard]] Vec3 RotationToEulerDegrees(Quat rotation)
{
    return ChooseDisplayEulerDegrees(rotation, nullptr);
}

[[nodiscard]] Quat EulerDegreesToRotation(Vec3 eulerDegrees)
{
    return NormalizeRotationForUi(
        Quat::FromEuler(
            DegToRad(eulerDegrees.x),
            DegToRad(eulerDegrees.y),
            DegToRad(eulerDegrees.z)));
}

[[nodiscard]] Quat ApplyEulerDeltaToRotation(Quat currentRotation, Vec3 fromEulerDegrees, Vec3 toEulerDegrees)
{
    const f32 deltaPitchDegrees = WrappedDeltaDegreesForDisplay(fromEulerDegrees.x, toEulerDegrees.x);
    const f32 deltaYawDegrees = WrappedDeltaDegreesForDisplay(fromEulerDegrees.y, toEulerDegrees.y);
    const f32 deltaRollDegrees = WrappedDeltaDegreesForDisplay(fromEulerDegrees.z, toEulerDegrees.z);

    Quat newRotation = NormalizeRotationForUi(currentRotation);

    if (std::fabs(deltaYawDegrees) > kSmallEpsilon)
    {
        const Quat deltaYaw = Quat::FromAxisAngle(Vec3::Up(), DegToRad(deltaYawDegrees));
        newRotation = Quat(deltaYaw * newRotation);
    }

    if (std::fabs(deltaPitchDegrees) > kSmallEpsilon)
    {
        const Quat deltaPitch = Quat::FromAxisAngle(Vec3::Right(), DegToRad(deltaPitchDegrees));
        newRotation = Quat(newRotation * deltaPitch);
    }

    if (std::fabs(deltaRollDegrees) > kSmallEpsilon)
    {
        const Quat deltaRoll = Quat::FromAxisAngle(Vec3::Forward(), DegToRad(deltaRollDegrees));
        newRotation = Quat(newRotation * deltaRoll);
    }

    return NormalizeRotationForUi(newRotation);
}

void SyncRotationPinEditState(RotationPinEditState& state, Asset::AssetID pinId, Quat rotation)
{
    const Quat normalizedRotation = NormalizeRotationForUi(rotation);
    const Vec3* continuityHint = state.hasCachedValue ? &state.cachedEulerDegrees : nullptr;
    state.cachedRotation = normalizedRotation;
    state.cachedEulerDegrees = ChooseDisplayEulerDegrees(normalizedRotation, continuityHint);
    state.hasCachedValue = true;
    s_rotationPinEditStates[PackGraphId(pinId)] = state;
}

struct FlowNodeStyle
{
    f32 rounding = 3.0f;
    f32 headerHeight = 22.0f;
    f32 paddingX = 7.0f;
    f32 paddingY = 5.0f;
    f32 pinRadius = 3.0f;
    f32 pinRowHeight = 19.0f;
    f32 minWidth = 96.0f;
    f32 minHeight = 40.0f;
    f32 shadowOffset = 2.0f;
    f32 borderThickness = 1.0f;
    f32 selectedBorderThickness = 2.0f;
    f32 titleTextSize = 13.5f;
    f32 pinTextSize = 12.0f;
};

static constexpr FlowNodeStyle kFlowNodeStyle{};

[[nodiscard]] f32 ClampZoom(f32 zoom)
{
    return std::clamp(zoom, kMinZoom, kMaxZoom);
}

[[nodiscard]] bool IsPointInsideRect(const ImVec2& p, const ImVec2& min, const ImVec2& max)
{
    return (p.x >= min.x && p.y >= min.y && p.x <= max.x && p.y <= max.y);
}

[[nodiscard]] bool RectsIntersect(const ImVec2& aMin, const ImVec2& aMax, const ImVec2& bMin, const ImVec2& bMax)
{
    return aMin.x <= bMax.x && aMax.x >= bMin.x && aMin.y <= bMax.y && aMax.y >= bMin.y;
}

[[nodiscard]] ImVec2 MinVec(const ImVec2& a, const ImVec2& b)
{
    return ImVec2(std::min(a.x, b.x), std::min(a.y, b.y));
}

[[nodiscard]] ImVec2 MaxVec(const ImVec2& a, const ImVec2& b)
{
    return ImVec2(std::max(a.x, b.x), std::max(a.y, b.y));
}

[[nodiscard]] ImVec2 PixelSnap(const ImVec2& p)
{
    return ImVec2(std::round(p.x), std::round(p.y));
}

[[nodiscard]] ImU32 WithAlpha(ImU32 color, u32 alpha)
{
    return (color & 0x00ffffffu) | ((alpha & 0xffu) << 24u);
}

[[nodiscard]] ImVec2 CalcTextSizeForStyle(const char* text, f32 fontSize)
{
    ImFont* font = ImGui::GetFont();
    if (font == nullptr)
    {
        return ImGui::CalcTextSize(text);
    }

    return font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, text);
}

[[nodiscard]] bool HasIncomingLink(const Scene::NodeGraph& graph, Asset::AssetID pinId)
{
    for (const Scene::GraphLink& link : graph.links)
    {
        if (link.inputPinId == pinId)
        {
            return true;
        }
    }

    return false;
}

[[nodiscard]] bool HasOutgoingLink(const Scene::NodeGraph& graph, Asset::AssetID pinId)
{
    for (const Scene::GraphLink& link : graph.links)
    {
        if (link.outputPinId == pinId)
        {
            return true;
        }
    }

    return false;
}

[[nodiscard]] bool IsPinLinked(const Scene::NodeGraph& graph, const Scene::GraphPin& pin)
{
    return pin.direction == Scene::GraphPinDirection::Input
        ? HasIncomingLink(graph, pin.id)
        : HasOutgoingLink(graph, pin.id);
}

[[nodiscard]] bool ContainsIgnoreCase(const char* text, const char* search)
{
    if (text == nullptr || search == nullptr || search[0] == '\0')
    {
        return true;
    }

    const usize textLen = std::strlen(text);
    const usize searchLen = std::strlen(search);
    if (searchLen > textLen)
    {
        return false;
    }

    for (usize i = 0; i <= textLen - searchLen; ++i)
    {
        bool match = true;
        for (usize j = 0; j < searchLen; ++j)
        {
            char a = text[i + j];
            char b = search[j];
            if (a >= 'A' && a <= 'Z') { a = static_cast<char>(a + 32); }
            if (b >= 'A' && b <= 'Z') { b = static_cast<char>(b + 32); }
            if (a != b)
            {
                match = false;
                break;
            }
        }

        if (match)
        {
            return true;
        }
    }

    return false;
}

[[nodiscard]] f32 DefaultInputWidgetWidth(Scene::GraphPinType type, f32 visualScale = 1.0f)
{
    switch (type)
    {
        case Scene::GraphPinType::Bool: return std::max(18.0f, 22.0f * visualScale);
        case Scene::GraphPinType::Float: return std::max(54.0f, 68.0f * visualScale);
        case Scene::GraphPinType::Vec3: return std::max(136.0f, 170.0f * visualScale);
        case Scene::GraphPinType::Rotation: return std::max(164.0f, 204.0f * visualScale);
        default: return 0.0f;
    }
}

[[nodiscard]] ImVec2 ComputeNodeSize(const Scene::GraphNode& node, const Scene::NodeGraph* graph, f32 visualScale = 1.0f)
{
    const FlowNodeStyle& style = kFlowNodeStyle;
    const char* title = node.name.empty() ? node.type.c_str() : node.name.c_str();
    const f32 paddingX = style.paddingX * visualScale;
    const f32 paddingY = style.paddingY * visualScale;
    const f32 pinRadius = style.pinRadius * visualScale;
    const f32 headerHeight = style.headerHeight * visualScale;
    const f32 pinRowHeight = style.pinRowHeight * visualScale;

    f32 inputRowWidth = 0.0f;
    for (const Scene::GraphPin& pin : node.inputs)
    {
        const f32 labelWidth = CalcTextSizeForStyle(pin.name.c_str(), style.pinTextSize).x;
        f32 widgetWidth = 0.0f;
        if (graph != nullptr && pin.type != Scene::GraphPinType::Exec && !HasIncomingLink(*graph, pin.id))
        {
            widgetWidth = DefaultInputWidgetWidth(pin.type, visualScale);
        }

        const f32 rowWidth = labelWidth + (widgetWidth > 0.0f ? widgetWidth + (8.0f * visualScale) : 0.0f);
        inputRowWidth = std::max(inputRowWidth, rowWidth);
    }

    f32 outputLabelWidth = 0.0f;
    for (const Scene::GraphPin& pin : node.outputs)
    {
        outputLabelWidth = std::max(outputLabelWidth, CalcTextSizeForStyle(pin.name.c_str(), style.pinTextSize).x);
    }

    const f32 titleWidth = CalcTextSizeForStyle(title, style.titleTextSize).x + (paddingX * 2.0f);
    const f32 pinWidth = inputRowWidth
        + outputLabelWidth
        + (paddingX * 2.0f)
        + (pinRadius * 2.0f)
        + (21.0f * visualScale);
    const f32 width = std::max(style.minWidth * visualScale, std::max(titleWidth, pinWidth));

    const usize rowCount = std::max(node.inputs.size(), node.outputs.size());
    const f32 contentHeight = headerHeight
        + (paddingY * 2.0f)
        + (static_cast<f32>(rowCount) * pinRowHeight);
    const f32 height = std::max(style.minHeight * visualScale, contentHeight);

    return ImVec2(width, height);
}

void DrawArrowHead(ImDrawList* drawList,
                   const ImVec2& tip,
                   const ImVec2& direction,
                   ImU32 color,
                   f32 scale)
{
    const f32 tangentLength = std::sqrt((direction.x * direction.x) + (direction.y * direction.y));
    if (tangentLength <= 1e-6f)
    {
        return;
    }

    const ImVec2 dir = ImVec2(direction.x / tangentLength, direction.y / tangentLength);
    const ImVec2 normal = ImVec2(-dir.y, dir.x);

    const ImVec2 back = ImVec2(tip.x - dir.x * (8.0f * scale), tip.y - dir.y * (8.0f * scale));
    const ImVec2 left = ImVec2(back.x + normal.x * (4.5f * scale), back.y + normal.y * (4.5f * scale));
    const ImVec2 right = ImVec2(back.x - normal.x * (4.5f * scale), back.y - normal.y * (4.5f * scale));
    drawList->AddTriangleFilled(tip, left, right, color);
}

} // namespace

void UniversalGraphEditor::SetCreateNodeCallback(CreateNodeCallback callback)
{
    m_onCreateNode = static_cast<CreateNodeCallback&&>(callback);
}

void UniversalGraphEditor::SetRenameNodeCallback(RenameNodeCallback callback)
{
    m_onRenameNode = static_cast<RenameNodeCallback&&>(callback);
}

void UniversalGraphEditor::SetDeleteNodeCallback(DeleteNodeCallback callback)
{
    m_onDeleteNode = static_cast<DeleteNodeCallback&&>(callback);
}

void UniversalGraphEditor::SetNodeDoubleClickCallback(NodeDoubleClickCallback callback)
{
    m_onNodeDoubleClick = static_cast<NodeDoubleClickCallback&&>(callback);
}

void UniversalGraphEditor::SetGetNodeStyleCallback(GetNodeStyleCallback callback)
{
    m_getNodeStyle = static_cast<GetNodeStyleCallback&&>(callback);
}

void UniversalGraphEditor::SetGraphChangedCallback(GraphChangedCallback callback)
{
    m_onGraphChanged = static_cast<GraphChangedCallback&&>(callback);
}

void UniversalGraphEditor::SetCanRenameNodeCallback(CanRenameNodeCallback callback)
{
    m_canRenameNode = static_cast<CanRenameNodeCallback&&>(callback);
}

void UniversalGraphEditor::SetPinDragCreateNodeCallback(PinDragCreateNodeCallback callback)
{
    m_onPinDragCreateNode = static_cast<PinDragCreateNodeCallback&&>(callback);
}

void UniversalGraphEditor::SetPinDragPaletteProvider(PinDragPaletteProvider callback)
{
    m_getPinDragPalette = static_cast<PinDragPaletteProvider&&>(callback);
}

void UniversalGraphEditor::SetBreakPinCallback(BreakPinCallback callback)
{
    m_onBreakPin = static_cast<BreakPinCallback&&>(callback);
}

void UniversalGraphEditor::SetReconstructPinCallback(ReconstructPinCallback callback)
{
    m_onReconstructPin = static_cast<ReconstructPinCallback&&>(callback);
}

void UniversalGraphEditor::SetBeforeGraphEditCallback(BeforeGraphEditCallback callback)
{
    m_onBeforeGraphEdit = static_cast<BeforeGraphEditCallback&&>(callback);
}

void UniversalGraphEditor::SetNodePalette(Span<const NodePaletteEntry> palette)
{
    m_palette.clear();
    m_palette.reserve(palette.Size());
    for (const NodePaletteEntry& entry : palette)
    {
        m_palette.push_back(entry);
    }
}

void UniversalGraphEditor::SetGridStep(f32 step)
{
    m_gridStep = std::max(step, 4.0f);
}

void UniversalGraphEditor::RequestFrameSelection(UniversalGraphEditorState& state) const
{
    state.pendingFrameSelection = true;
}

void UniversalGraphEditor::RequestFrameAll(UniversalGraphEditorState& state) const
{
    state.pendingFrameAll = true;
}

void UniversalGraphEditor::SelectAll(Scene::NodeGraph& graph, UniversalGraphEditorState& state) const
{
    state.selectedNodes.clear();
    for (const Scene::GraphNode& node : graph.nodes)
    {
        state.selectedNodes.insert(node.id);
    }
}

void UniversalGraphEditor::DeleteSelection(Scene::NodeGraph& graph, UniversalGraphEditorState& state)
{
    if (state.selectedNodes.empty())
    {
        return;
    }

    if (m_onBeforeGraphEdit)
    {
        m_onBeforeGraphEdit();
    }

    std::vector<Asset::AssetID> toDelete{};
    toDelete.reserve(state.selectedNodes.size());
    for (const Asset::AssetID nodeId : state.selectedNodes)
    {
        toDelete.push_back(nodeId);
    }

    bool deletedAny = false;
    bool usedCallback = false;
    for (const Asset::AssetID nodeId : toDelete)
    {
        if (m_onDeleteNode)
        {
            m_onDeleteNode(nodeId);
            usedCallback = true;
        }
        else if (graph.RemoveNode(nodeId))
        {
            deletedAny = true;
        }
    }

    state.selectedNodes.clear();
    state.draggedNodeId = Asset::AssetID::Invalid();
    state.dragStartPinId = Asset::AssetID::Invalid();
    if (deletedAny || usedCallback)
    {
        MarkGraphChanged();
    }
}

void UniversalGraphEditor::Draw(Scene::NodeGraph& graph, UniversalGraphEditorState& state)
{
    ImGuiIO& io = ImGui::GetIO();

    const ImVec2 canvasMin = ImGui::GetCursorScreenPos();
    ImVec2 canvasSize = ImGui::GetContentRegionAvail();
    canvasSize.x = std::max(canvasSize.x, 64.0f);
    canvasSize.y = std::max(canvasSize.y, 64.0f);
    const ImVec2 canvasMax = ImVec2(canvasMin.x + canvasSize.x, canvasMin.y + canvasSize.y);

    ImGui::PushID("UniversalGraphEditorCanvas");
    ImGui::SetNextItemAllowOverlap();
    ImGui::InvisibleButton("input", canvasSize,
                           ImGuiButtonFlags_MouseButtonMiddle
                           | ImGuiButtonFlags_MouseButtonRight);
    ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
    ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelX);
    const bool canvasHovered = ImGui::IsItemHovered(
        ImGuiHoveredFlags_AllowWhenBlockedByActiveItem | ImGuiHoveredFlags_AllowWhenOverlappedByItem);
    const bool canvasFocused = ImGui::IsItemFocused();
    const bool canvasRightClicked = ImGui::IsItemClicked(ImGuiMouseButton_Right);

    if (ImGui::BeginDragDropTarget())
    {
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(kNodePaletteDragDropPayload))
        {
            if (payload->Data != nullptr && payload->DataSize > 0 && m_onCreateNode)
            {
                const char* nodeTypeId = static_cast<const char*>(payload->Data);
                const Vec2 graphPosition = ScreenToGraph(io.MousePos, canvasMin, state.panOffset, state.zoom);
                if (m_onBeforeGraphEdit) { m_onBeforeGraphEdit(); }
                m_onCreateNode(std::string(nodeTypeId), graphPosition);
                MarkGraphChanged();
            }
        }
        ImGui::EndDragDropTarget();
    }

    ImDrawList* drawList = ImGui::GetWindowDrawList();
    drawList->AddRectFilled(canvasMin, canvasMax, IM_COL32(15, 20, 25, 255), 6.0f);
    drawList->AddRect(canvasMin, canvasMax, IM_COL32(43, 53, 63, 255), 6.0f, 0, 1.0f);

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

        io.MouseWheel = 0.0f;
        io.MouseWheelH = 0.0f;
    }

    if (canvasHovered && !state.draggedNodeId.IsValid() && !state.dragStartPinId.IsValid()
        && !state.isMarqueeSelecting && ImGui::IsMouseDragging(ImGuiMouseButton_Middle, 0.0f))
    {
        state.panOffset.x += io.MouseDelta.x;
        state.panOffset.y += io.MouseDelta.y;
    }

    if (state.pendingFrameAll || state.pendingFrameSelection)
    {
        const bool selectionOnly = state.pendingFrameSelection && !state.pendingFrameAll;
        FrameGraph(graph, state, canvasSize, selectionOnly);
        state.pendingFrameAll = false;
        state.pendingFrameSelection = false;
    }

    BuildVisuals(graph, state, canvasMin);

    drawList->PushClipRect(canvasMin, canvasMax, true);
    DrawBackgroundGrid(canvasMin, canvasMax, state);
    DrawLinks(graph, state);
    DrawNodes(graph, state);

    bool defaultWidgetsOwnMouse = false;
    for (const PinVisual& pv : m_pinVisuals)
    {
        if (pv.direction != Scene::GraphPinDirection::Input) { continue; }

        const Scene::GraphPin* pin = graph.FindPin(pv.id);
        if (pin == nullptr) { continue; }

        if (HasIncomingLink(graph, pin->id)) { continue; }

        const float baseX = pv.center.x + 4.0f + 8.0f;

        const NodeVisual* nv = nullptr;
        for (const NodeVisual& n : m_nodeVisuals)
        {
            if (n.id == pv.nodeId) { nv = &n; break; }
        }
        if (nv == nullptr) { continue; }

        const float labelWidth = CalcTextSizeForStyle(pv.name, kFlowNodeStyle.pinTextSize * nv->scale).x;
        const float widgetX = baseX + labelWidth + (6.0f * nv->scale);

        char widgetId[64];
        std::snprintf(widgetId, sizeof(widgetId), "##ipw_%llu_%llu", pv.id.low, pv.id.high);

        ImVec2 cursorOrig = ImGui::GetCursorScreenPos();
        ImGui::SetCursorScreenPos(ImVec2(widgetX, pv.center.y - 9.0f));

        const bool inlineEditable = (state.zoom >= kInlineEditMinZoom);
        switch (pin->type)
        {
            case Scene::GraphPinType::Bool:
            {
                Scene::GraphPin* mutablePin = graph.FindPin(pv.id);
                if (mutablePin != nullptr && inlineEditable && ImGui::Checkbox(widgetId, &mutablePin->pinBool))
                {
                    MarkGraphChanged();
                }
                if (inlineEditable)
                {
                    defaultWidgetsOwnMouse = defaultWidgetsOwnMouse || ImGui::IsItemHovered() || ImGui::IsItemActive();
                }
                else if (mutablePin != nullptr && state.zoom >= kInlineOverviewMinZoom)
                {
                    ImGui::TextDisabled("%s", mutablePin->pinBool ? "true" : "false");
                }
                break;
            }
            case Scene::GraphPinType::Float:
            {
                Scene::GraphPin* mutablePin = graph.FindPin(pv.id);
                if (inlineEditable)
                {
                    ImGui::PushItemWidth(DefaultInputWidgetWidth(pin->type, nv->scale));
                }
                if (mutablePin != nullptr && inlineEditable && ImGui::DragFloat(widgetId, &mutablePin->pinFloat, 0.1f))
                {
                    MarkGraphChanged();
                }
                if (inlineEditable)
                {
                    defaultWidgetsOwnMouse = defaultWidgetsOwnMouse || ImGui::IsItemHovered() || ImGui::IsItemActive();
                    ImGui::PopItemWidth();
                }
                else if (mutablePin != nullptr && state.zoom >= kInlineOverviewMinZoom)
                {
                    ImGui::TextDisabled("%.3g", mutablePin->pinFloat);
                }
                break;
            }
            case Scene::GraphPinType::Vec3:
            {
                if (inlineEditable)
                {
                    ImGui::PushItemWidth(std::max(32.0f, 40.0f * nv->scale));
                }
                Scene::GraphPin* mutablePin = graph.FindPin(pv.id);

                char idX[64], idY[64], idZ[64];
                std::snprintf(idX, sizeof(idX), "##ipw_x_%llu_%llu", pv.id.low, pv.id.high);
                std::snprintf(idY, sizeof(idY), "##ipw_y_%llu_%llu", pv.id.low, pv.id.high);
                std::snprintf(idZ, sizeof(idZ), "##ipw_z_%llu_%llu", pv.id.low, pv.id.high);

                bool changed = false;
                if (mutablePin != nullptr)
                {
                    if (inlineEditable)
                    {
                        ImGui::TextUnformatted("X");
                        ImGui::SameLine(0.0f, 2.0f);
                        changed |= ImGui::DragFloat(idX, &mutablePin->pinVec3.x, 0.1f);
                        if (ImGui::IsItemHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Right))
                        {
                            m_contextPinId = pv.id;
                            m_contextAxisIndex = 0;
                            state.contextMenuGraphPosition = ScreenToGraph(io.MousePos, canvasMin, state.panOffset, state.zoom);
                            ImGui::OpenPopup("pin_context");
                        }
                        defaultWidgetsOwnMouse = defaultWidgetsOwnMouse || ImGui::IsItemHovered() || ImGui::IsItemActive();
                        ImGui::SameLine(0.0f, 4.0f);
                        ImGui::TextUnformatted("Y");
                        ImGui::SameLine(0.0f, 2.0f);
                        changed |= ImGui::DragFloat(idY, &mutablePin->pinVec3.y, 0.1f);
                        if (ImGui::IsItemHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Right))
                        {
                            m_contextPinId = pv.id;
                            m_contextAxisIndex = 1;
                            state.contextMenuGraphPosition = ScreenToGraph(io.MousePos, canvasMin, state.panOffset, state.zoom);
                            ImGui::OpenPopup("pin_context");
                        }
                        defaultWidgetsOwnMouse = defaultWidgetsOwnMouse || ImGui::IsItemHovered() || ImGui::IsItemActive();
                        ImGui::SameLine(0.0f, 4.0f);
                        ImGui::TextUnformatted("Z");
                        ImGui::SameLine(0.0f, 2.0f);
                        changed |= ImGui::DragFloat(idZ, &mutablePin->pinVec3.z, 0.1f);
                        if (ImGui::IsItemHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Right))
                        {
                            m_contextPinId = pv.id;
                            m_contextAxisIndex = 2;
                            state.contextMenuGraphPosition = ScreenToGraph(io.MousePos, canvasMin, state.panOffset, state.zoom);
                            ImGui::OpenPopup("pin_context");
                        }
                        defaultWidgetsOwnMouse = defaultWidgetsOwnMouse || ImGui::IsItemHovered() || ImGui::IsItemActive();
                    }
                    else if (state.zoom >= kInlineOverviewMinZoom)
                    {
                        ImGui::TextDisabled("%.3g, %.3g, %.3g",
                                            mutablePin->pinVec3.x,
                                            mutablePin->pinVec3.y,
                                            mutablePin->pinVec3.z);
                    }
                }
                if (changed) { MarkGraphChanged(); }
                if (inlineEditable)
                {
                    ImGui::PopItemWidth();
                }
                break;
            }
            case Scene::GraphPinType::Rotation:
            {
                Scene::GraphPin* mutablePin = graph.FindPin(pv.id);
                if (inlineEditable)
                {
                    ImGui::PushItemWidth(DefaultInputWidgetWidth(pin->type, nv->scale));
                }
                if (mutablePin != nullptr && inlineEditable)
                {
                    RotationPinEditState& editState = s_rotationPinEditStates[PackGraphId(mutablePin->id)];
                    const Quat normalizedRotation = NormalizeRotationForUi(mutablePin->pinRotation);
                    if (!editState.hasCachedValue
                        || !normalizedRotation.ApproxEqual(editState.cachedRotation, kSmallEpsilon))
                    {
                        SyncRotationPinEditState(editState, mutablePin->id, normalizedRotation);
                    }

                    Vec3 eulerDegrees = editState.cachedEulerDegrees;
                    if (ImGui::DragFloat3(widgetId, &eulerDegrees.x, 0.25f, -360.0f, 360.0f, "%.2f deg"))
                    {
                        mutablePin->pinRotation = ApplyEulerDeltaToRotation(
                            editState.cachedRotation,
                            editState.cachedEulerDegrees,
                            eulerDegrees);
                        editState.cachedEulerDegrees = eulerDegrees;
                        editState.cachedRotation = NormalizeRotationForUi(mutablePin->pinRotation);
                        editState.hasCachedValue = true;
                        MarkGraphChanged();
                    }
                }
                if (inlineEditable && ImGui::IsItemHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Right))
                {
                    m_contextPinId = pv.id;
                    m_contextAxisIndex = -1;
                    state.contextMenuGraphPosition = ScreenToGraph(io.MousePos, canvasMin, state.panOffset, state.zoom);
                    ImGui::OpenPopup("pin_context");
                }
                if (inlineEditable)
                {
                    defaultWidgetsOwnMouse = defaultWidgetsOwnMouse || ImGui::IsItemHovered() || ImGui::IsItemActive();
                    ImGui::PopItemWidth();
                }
                else if (mutablePin != nullptr && state.zoom >= kInlineOverviewMinZoom)
                {
                    const Vec3 eulerDegrees = RotationToEulerDegrees(mutablePin->pinRotation);
                    ImGui::TextDisabled("%.2g, %.2g, %.2g deg",
                                        eulerDegrees.x,
                                        eulerDegrees.y,
                                        eulerDegrees.z);
                }
                break;
            }
            default:
                break;
        }

        ImGui::SetCursorScreenPos(cursorOrig);
    }

    DrawMarquee(state);
    DrawMinimap(canvasMin, canvasMax, graph, state);
    drawList->PopClipRect();

    const bool controlsOwnedMouse = DrawCanvasControls(canvasMin, canvasMax, graph, state);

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

    const bool graphInputAllowed = canvasHovered && !controlsOwnedMouse && !defaultWidgetsOwnMouse;
    const bool leftClicked = graphInputAllowed && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
    if (leftClicked)
    {
        if (hoveredPin != nullptr)
        {
            if (io.KeyAlt)
            {
                // ALT + click on a pin: disconnect all links from this pin immediately.
                bool changed = false;
                if (hoveredPin->direction == Scene::GraphPinDirection::Input)
                {
                    if (HasIncomingLink(graph, hoveredPin->id))
                    {
                        if (m_onBeforeGraphEdit) { m_onBeforeGraphEdit(); }
                        graph.RemoveLinkByInputPin(hoveredPin->id);
                        changed = true;
                    }
                }
                else
                {
                    if (std::any_of(graph.links.begin(), graph.links.end(),
                        [id = hoveredPin->id](const Scene::GraphLink& l) { return l.outputPinId == id; }))
                    {
                        if (m_onBeforeGraphEdit) { m_onBeforeGraphEdit(); }
                    }
                    const usize before = graph.links.size();
                    graph.links.erase(
                        std::remove_if(graph.links.begin(), graph.links.end(),
                            [id = hoveredPin->id](const Scene::GraphLink& l) { return l.outputPinId == id; }),
                        graph.links.end());
                    changed = graph.links.size() != before;
                }
                if (changed) { MarkGraphChanged(); }
                // Do not start a drag on ALT disconnect.
            }
            else if (io.KeyCtrl)
            {
                // CTRL + drag on a pin steals an existing link instead of creating a new one.
                bool stoleLink = false;
                if (hoveredPin->direction == Scene::GraphPinDirection::Input)
                {
                    for (usize li = 0; li < graph.links.size(); ++li)
                    {
                        if (graph.links[li].inputPinId == hoveredPin->id)
                        {
                            if (m_onBeforeGraphEdit) { m_onBeforeGraphEdit(); }
                            const Asset::AssetID stolenOutput = graph.links[li].outputPinId;
                            graph.links.erase(graph.links.begin() + static_cast<ptrdiff_t>(li));
                            state.dragStartPinId = stolenOutput;
                            state.draggedNodeId = Asset::AssetID::Invalid();
                            MarkGraphChanged();
                            stoleLink = true;
                            break;
                        }
                    }
                }
                else if (hoveredPin->direction == Scene::GraphPinDirection::Output)
                {
                    for (usize li = graph.links.size(); li-- > 0;)
                    {
                        if (graph.links[li].outputPinId == hoveredPin->id)
                        {
                            if (m_onBeforeGraphEdit) { m_onBeforeGraphEdit(); }
                            const Asset::AssetID stolenInput = graph.links[li].inputPinId;
                            graph.links.erase(graph.links.begin() + static_cast<ptrdiff_t>(li));
                            state.dragStartPinId = stolenInput;
                            state.draggedNodeId = Asset::AssetID::Invalid();
                            MarkGraphChanged();
                            stoleLink = true;
                            break;
                        }
                    }
                }
                if (!stoleLink)
                {
                    state.dragStartPinId = hoveredPin->id;
                    state.draggedNodeId = Asset::AssetID::Invalid();
                }
            }
            else
            {
                state.dragStartPinId = hoveredPin->id;
                state.draggedNodeId = Asset::AssetID::Invalid();
            }
        }
        else if (state.hoveredNodeId.IsValid())
        {
            if (io.KeyAlt)
            {
                // ALT + click on a node: immediately disconnect all links from all pins.
                if (Scene::GraphNode* altNode = graph.FindNode(state.hoveredNodeId))
                {
                    bool changed = false;
                    // Check if any pin has a link before capturing the undo snapshot.
                    bool hasAnyLink = false;
                    for (const Scene::GraphPin& pin : altNode->inputs)
                    {
                        if (HasIncomingLink(graph, pin.id)) { hasAnyLink = true; break; }
                    }
                    if (!hasAnyLink)
                    {
                        for (const Scene::GraphPin& pin : altNode->outputs)
                        {
                            for (const Scene::GraphLink& lk : graph.links)
                            {
                                if (lk.outputPinId == pin.id) { hasAnyLink = true; break; }
                            }
                            if (hasAnyLink) break;
                        }
                    }
                    if (hasAnyLink && m_onBeforeGraphEdit) { m_onBeforeGraphEdit(); }
                    for (const Scene::GraphPin& pin : altNode->inputs)
                    {
                        if (HasIncomingLink(graph, pin.id))
                        {
                            graph.RemoveLinkByInputPin(pin.id);
                            changed = true;
                        }
                    }
                    const usize before = graph.links.size();
                    for (const Scene::GraphPin& pin : altNode->outputs)
                    {
                        graph.links.erase(
                            std::remove_if(graph.links.begin(), graph.links.end(),
                                [&pin](const Scene::GraphLink& l) { return l.outputPinId == pin.id; }),
                            graph.links.end());
                    }
                    changed = changed || (graph.links.size() != before);
                    if (changed) { MarkGraphChanged(); }
                }
                if (!io.KeyShift && state.selectedNodes.find(state.hoveredNodeId) == state.selectedNodes.end())
                    state.selectedNodes.clear();
                state.selectedNodes.insert(state.hoveredNodeId);
                state.draggedNodeId = state.hoveredNodeId;
                state.dragNodeAltDisconnect = false;
            }
            else if (io.KeyCtrl)
            {
                if (state.selectedNodes.find(state.hoveredNodeId) != state.selectedNodes.end())
                {
                    state.selectedNodes.erase(state.hoveredNodeId);
                }
                else
                {
                    state.selectedNodes.insert(state.hoveredNodeId);
                }
                state.draggedNodeId = state.hoveredNodeId;
                state.dragNodeAltDisconnect = false;
            }
            else
            {
                if (!io.KeyShift && state.selectedNodes.find(state.hoveredNodeId) == state.selectedNodes.end())
                {
                    state.selectedNodes.clear();
                }
                state.selectedNodes.insert(state.hoveredNodeId);
                state.draggedNodeId = state.hoveredNodeId;
                state.dragNodeAltDisconnect = false;

                if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && m_onNodeDoubleClick)
                {
                    m_onNodeDoubleClick(state.hoveredNodeId);
                }
            }
        }
        else
        {
            state.draggedNodeId = Asset::AssetID::Invalid();
            state.isMarqueeSelecting = true;
            state.marqueeAdditive = io.KeyShift;
            state.marqueeToggle = io.KeyCtrl;
            state.marqueeStartScreen = io.MousePos;
            state.marqueeEndScreen = io.MousePos;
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
            state.dragNodeAltDisconnect = false;
        }
    }

    if (state.isMarqueeSelecting)
    {
        state.marqueeEndScreen = io.MousePos;
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
        {
            const f32 dx = state.marqueeEndScreen.x - state.marqueeStartScreen.x;
            const f32 dy = state.marqueeEndScreen.y - state.marqueeStartScreen.y;
            if ((dx * dx + dy * dy) >= (kMarqueeThreshold * kMarqueeThreshold))
            {
                ApplyMarqueeSelection(graph, state);
            }
            else if (!state.marqueeAdditive && !state.marqueeToggle)
            {
                state.selectedNodes.clear();
            }
            state.isMarqueeSelecting = false;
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
            const f32 tangent = std::max(80.0f, std::abs(b.x - a.x) * 0.5f);
            const bool isExec = (dragStartPin->type == Scene::GraphPinType::Exec);
            const ImU32 dragColor = isExec ? IM_COL32(220, 220, 220, 220) : IM_COL32(132, 188, 255, 220);
            drawList->PushClipRect(canvasMin, canvasMax, true);
            drawList->AddBezierCubic(
                a,
                ImVec2(a.x + tangent, a.y),
                ImVec2(b.x - tangent, b.y),
                b,
                dragColor,
                isExec ? 2.5f : 2.0f);
            drawList->PopClipRect();

            if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
            {
                if (hoveredPin != nullptr
                    && hoveredPin->id != dragStartPin->id
                    && dragStartPin->direction != hoveredPin->direction)
                {
                    const Asset::AssetID outputPinId = (dragStartPin->direction == Scene::GraphPinDirection::Output)
                        ? dragStartPin->id : hoveredPin->id;
                    const Asset::AssetID inputPinId = (dragStartPin->direction == Scene::GraphPinDirection::Output)
                        ? hoveredPin->id : dragStartPin->id;
                    if (graph.CanCreateLink(outputPinId, inputPinId))
                    {
                        if (m_onBeforeGraphEdit) { m_onBeforeGraphEdit(); }
                        const bool created = graph.AddLink(outputPinId, inputPinId);
                        if (created)
                        {
                            MarkGraphChanged();
                        }
                    }
                }
                else if (hoveredPin == nullptr && m_onPinDragCreateNode)
                {
                    state.pinDragSourcePinId = dragStartPin->id;
                    state.pinDragCreationPosition = ScreenToGraph(io.MousePos, canvasMin, state.panOffset, state.zoom);
                    ImGui::OpenPopup("pin_drag_create");
                }

                state.dragStartPinId = Asset::AssetID::Invalid();
            }
        }
    }

    const bool rightClickInCanvas = canvasRightClicked && !controlsOwnedMouse && !defaultWidgetsOwnMouse;
    if (rightClickInCanvas && state.hoveredPinId.IsValid())
    {
        m_contextPinId = state.hoveredPinId;
        m_contextAxisIndex = -1;
        state.contextMenuGraphPosition = ScreenToGraph(io.MousePos, canvasMin, state.panOffset, state.zoom);
        ImGui::OpenPopup("pin_context");
    }
    else if (rightClickInCanvas && state.hoveredNodeId.IsValid() && !state.hoveredPinId.IsValid())
    {
        m_contextNodeId = state.hoveredNodeId;
        ImGui::OpenPopup("node_context");
    }
    else if (rightClickInCanvas && !state.hoveredNodeId.IsValid() && !state.hoveredPinId.IsValid())
    {
        state.contextMenuGraphPosition = ScreenToGraph(io.MousePos, canvasMin, state.panOffset, state.zoom);
        ImGui::OpenPopup("canvas_context");
    }

    if ((canvasHovered || canvasFocused) && ImGui::IsKeyPressed(ImGuiKey_Delete, false) && !state.selectedNodes.empty())
    {
        DeleteSelection(graph, state);
        if (m_contextNodeId.IsValid())
        {
            m_contextNodeId = Asset::AssetID::Invalid();
        }
    }

    if (canvasFocused && io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_A, false))
    {
        SelectAll(graph, state);
    }

    if (canvasFocused && io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_D, false))
    {
        DuplicateSelection(graph, state);
    }

    if (canvasFocused && ImGui::IsKeyPressed(ImGuiKey_F, false))
    {
        state.pendingFrameSelection = true;
    }

    if (canvasFocused && ImGui::IsKeyPressed(ImGuiKey_Home, false))
    {
        state.pendingFrameAll = true;
    }

    if (ImGui::BeginPopup("node_context"))
    {
        Scene::GraphNode* contextNode = graph.FindNode(m_contextNodeId);
        const bool canEditNode = (contextNode != nullptr && contextNode->deletable);
        const bool canRenameNode = canEditNode && (!m_canRenameNode || m_canRenameNode(*contextNode));

        if (ImGui::MenuItem("Rename", nullptr, false, canRenameNode))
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
            state.selectedNodes.clear();
            state.selectedNodes.insert(m_contextNodeId);
            DeleteSelection(graph, state);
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

    if (ImGui::BeginPopup("pin_context"))
    {
        const Scene::GraphPin* contextPin = graph.FindPin(m_contextPinId);
        const bool isVecPin = contextPin != nullptr && contextPin->type == Scene::GraphPinType::Vec3;
        const bool isRotationPin = contextPin != nullptr && contextPin->type == Scene::GraphPinType::Rotation;
        const bool isSplittablePin = isVecPin || isRotationPin;
        const bool unlinked = contextPin != nullptr && !IsPinLinked(graph, *contextPin);

        if (m_contextAxisIndex >= 0)
        {
            const bool canReconstruct = isVecPin
                && unlinked
                && contextPin->direction == Scene::GraphPinDirection::Input
                && m_onReconstructPin;
            if (ImGui::MenuItem("Reconstruct Pin", nullptr, false, canReconstruct))
            {
                if (m_onBeforeGraphEdit) { m_onBeforeGraphEdit(); }
                m_onReconstructPin(m_contextPinId,
                                   static_cast<u32>(m_contextAxisIndex),
                                   state.contextMenuGraphPosition);
                MarkGraphChanged();
                m_contextPinId = Asset::AssetID::Invalid();
                m_contextAxisIndex = -1;
                ImGui::CloseCurrentPopup();
            }
        }
        else
        {
            const bool canBreak = isSplittablePin && unlinked && m_onBreakPin;
            if (ImGui::MenuItem("Break Pin", nullptr, false, canBreak))
            {
                if (m_onBeforeGraphEdit) { m_onBeforeGraphEdit(); }
                m_onBreakPin(m_contextPinId, state.contextMenuGraphPosition);
                MarkGraphChanged();
                m_contextPinId = Asset::AssetID::Invalid();
                ImGui::CloseCurrentPopup();
            }
        }

        if (!isSplittablePin)
        {
            ImGui::TextDisabled("Only vector and rotation pins can be split.");
        }
        else if (!unlinked)
        {
            ImGui::TextDisabled("Remove existing links before splitting.");
        }

        ImGui::EndPopup();
    }

    DrawRenamePopup(graph);
    DrawPinDragCreatePopup(graph, state);
    DrawContextMenu(graph, state);

    ImGui::PopID();
}

void UniversalGraphEditor::DrawContextMenu(Scene::NodeGraph& graph, UniversalGraphEditorState& state)
{
    (void)graph;

    if (!ImGui::BeginPopup("canvas_context"))
    {
        return;
    }

    if (!m_palette.empty())
    {
        if (ImGui::IsWindowAppearing())
        {
            m_contextSearch[0] = '\0';
            ImGui::SetKeyboardFocusHere();
        }

        ImGui::SetNextItemWidth(260.0f);
        ImGui::InputTextWithHint("##CanvasNodeSearch", "Search nodes...", m_contextSearch, sizeof(m_contextSearch));
        ImGui::Separator();

        std::vector<const NodePaletteEntry*> filtered;
        filtered.reserve(m_palette.size());
        for (const NodePaletteEntry& entry : m_palette)
        {
            if (ContainsIgnoreCase(entry.displayName.c_str(), m_contextSearch)
                || ContainsIgnoreCase(entry.category.c_str(), m_contextSearch)
                || ContainsIgnoreCase(entry.typeId.c_str(), m_contextSearch))
            {
                filtered.push_back(&entry);
            }
        }

        if (filtered.empty())
        {
            ImGui::TextDisabled("No nodes match.");
        }
        else
        {
            const bool isSearching = m_contextSearch[0] != '\0';
            std::string currentCategory{};
            bool inOpenTree = false;

            for (const NodePaletteEntry* entry : filtered)
            {
                if (entry->category != currentCategory)
                {
                    if (!isSearching && inOpenTree)
                    {
                        ImGui::TreePop();
                        inOpenTree = false;
                    }
                    currentCategory = entry->category;
                    if (isSearching)
                    {
                        if (entry != filtered.front())
                            ImGui::Spacing();
                        ImGui::TextDisabled("%s", currentCategory.c_str());
                    }
                    else
                    {
                        inOpenTree = ImGui::TreeNodeEx(currentCategory.c_str(),
                            ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_SpanAvailWidth);
                    }
                }

                if (isSearching || inOpenTree)
                {
                    ImGui::PushID(entry->typeId.c_str());
                    if (ImGui::Selectable(entry->displayName.c_str()) && m_onCreateNode)
                    {
                        if (m_onBeforeGraphEdit) { m_onBeforeGraphEdit(); }
                        m_onCreateNode(entry->typeId, state.contextMenuGraphPosition);
                        MarkGraphChanged();
                        ImGui::CloseCurrentPopup();
                    }
                    ImGui::PopID();
                }
            }

            if (!isSearching && inOpenTree)
            {
                ImGui::TreePop();
            }
        }

        ImGui::Separator();
    }

    if (ImGui::MenuItem("Reset Graph View"))
    {
        state.panOffset = ImVec2(0.0f, 0.0f);
        state.zoom = 1.0f;
    }

    ImGui::EndPopup();
}

void UniversalGraphEditor::DrawPinDragCreatePopup(Scene::NodeGraph& graph, UniversalGraphEditorState& state)
{
    (void)graph;

    if (!ImGui::BeginPopup("pin_drag_create"))
    {
        return;
    }

    const PinVisual* sourcePin = FindPinVisual(state.pinDragSourcePinId);
    const char* pinTypeName = "?";
    if (sourcePin != nullptr)
    {
        switch (sourcePin->type)
        {
            case Scene::GraphPinType::Exec: pinTypeName = "Exec"; break;
            case Scene::GraphPinType::Float: pinTypeName = "Float"; break;
            case Scene::GraphPinType::Bool: pinTypeName = "Bool"; break;
            case Scene::GraphPinType::Int: pinTypeName = "Int"; break;
            case Scene::GraphPinType::Vec2: pinTypeName = "Vec2"; break;
            case Scene::GraphPinType::Vec3: pinTypeName = "Vec3"; break;
            case Scene::GraphPinType::Rotation: pinTypeName = "Rotation"; break;
            case Scene::GraphPinType::String: pinTypeName = "String"; break;
            case Scene::GraphPinType::Object: pinTypeName = "Object"; break;
            case Scene::GraphPinType::Pose: pinTypeName = "Pose"; break;
            default: pinTypeName = "?"; break;
        }
    }

    std::vector<NodePaletteEntry> candidatePalette{};
    if (sourcePin != nullptr && m_getPinDragPalette)
    {
        candidatePalette = m_getPinDragPalette(sourcePin->id, sourcePin->type, sourcePin->direction);
    }
    else
    {
        candidatePalette = m_palette;
    }

    if (ImGui::IsWindowAppearing())
    {
        m_pinDragSearch[0] = '\0';
        ImGui::SetKeyboardFocusHere();
    }

    ImGui::TextDisabled("From %s pin", pinTypeName);
    ImGui::SetNextItemWidth(260.0f);
    ImGui::InputTextWithHint("##PinDragNodeSearch", "Search compatible nodes...", m_pinDragSearch, sizeof(m_pinDragSearch));
    ImGui::Separator();

    if (candidatePalette.empty())
    {
        ImGui::TextDisabled("No compatible nodes.");
        ImGui::EndPopup();
        return;
    }

    std::vector<const NodePaletteEntry*> filtered;
    filtered.reserve(candidatePalette.size());
    for (const NodePaletteEntry& entry : candidatePalette)
    {
        if (ContainsIgnoreCase(entry.displayName.c_str(), m_pinDragSearch)
            || ContainsIgnoreCase(entry.category.c_str(), m_pinDragSearch)
            || ContainsIgnoreCase(entry.typeId.c_str(), m_pinDragSearch))
        {
            filtered.push_back(&entry);
        }
    }

    if (filtered.empty())
    {
        ImGui::TextDisabled("No nodes match.");
        ImGui::EndPopup();
        return;
    }

    for (usize categoryStart = 0u; categoryStart < filtered.size();)
    {
        const std::string& category = filtered[categoryStart]->category;
        usize categoryEnd = categoryStart;
        while (categoryEnd < filtered.size() && filtered[categoryEnd]->category == category)
        {
            ++categoryEnd;
        }

        if (categoryStart > 0u)
        {
            ImGui::Spacing();
        }

        char categoryLabel[128] = {};
        std::snprintf(categoryLabel,
                      sizeof(categoryLabel),
                      "%s (%d)###PinDragCategory_%s",
                      category.c_str(),
                      static_cast<int>(categoryEnd - categoryStart),
                      category.c_str());

        if (ImGui::CollapsingHeader(categoryLabel, ImGuiTreeNodeFlags_DefaultOpen))
        {
            for (usize entryIndex = categoryStart; entryIndex < categoryEnd; ++entryIndex)
            {
                const NodePaletteEntry* entry = filtered[entryIndex];
                ImGui::PushID(entry->typeId.c_str());
                if (ImGui::Selectable(entry->displayName.c_str()) && m_onPinDragCreateNode)
                {
                    if (m_onBeforeGraphEdit) { m_onBeforeGraphEdit(); }
                    m_onPinDragCreateNode(entry->typeId,
                                          state.pinDragCreationPosition,
                                          state.pinDragSourcePinId);
                    MarkGraphChanged();
                    state.pinDragSourcePinId = Asset::AssetID::Invalid();
                    ImGui::CloseCurrentPopup();
                }
                ImGui::PopID();
            }
        }

        categoryStart = categoryEnd;
    }

    ImGui::EndPopup();
}

void UniversalGraphEditor::DrawRenamePopup(Scene::NodeGraph& graph)
{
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
                if (m_onBeforeGraphEdit) { m_onBeforeGraphEdit(); }
                node->name = m_renameBuffer;
                MarkGraphChanged();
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
                if (m_onBeforeGraphEdit) { m_onBeforeGraphEdit(); }
                node->name = m_renameBuffer;
                MarkGraphChanged();
            }

            if (m_onRenameNode)
            {
                m_onRenameNode(m_renameNodeId, std::string(m_renameBuffer));
            }
            ImGui::CloseCurrentPopup();
        }

        ImGui::EndPopup();
    }
}

ImVec2 UniversalGraphEditor::GraphToScreen(const Vec2& graphPosition,
                                            const ImVec2& canvasOrigin,
                                            const ImVec2& panOffset,
                                            f32 zoom)
{
    return ImVec2(
        canvasOrigin.x + panOffset.x + (graphPosition.x * zoom),
        canvasOrigin.y + panOffset.y + (graphPosition.y * zoom));
}

Vec2 UniversalGraphEditor::ScreenToGraph(const ImVec2& screenPosition,
                                         const ImVec2& canvasOrigin,
                                         const ImVec2& panOffset,
                                         f32 zoom)
{
    const f32 safeZoom = std::max(zoom, 0.001f);
    return Vec2(
        (screenPosition.x - canvasOrigin.x - panOffset.x) / safeZoom,
        (screenPosition.y - canvasOrigin.y - panOffset.y) / safeZoom);
}

ImU32 UniversalGraphEditor::ResolvePinColor(Scene::GraphPinType type)
{
    switch (type)
    {
        case Scene::GraphPinType::Pose: return IM_COL32(91, 174, 210, 255);
        case Scene::GraphPinType::Float: return IM_COL32(103, 190, 124, 255);
        case Scene::GraphPinType::Bool: return IM_COL32(220, 185, 86, 255);
        case Scene::GraphPinType::Int: return IM_COL32(214, 143, 82, 255);
        case Scene::GraphPinType::Trigger: return IM_COL32(224, 118, 118, 255);
        case Scene::GraphPinType::Exec: return IM_COL32(210, 216, 220, 255);
        case Scene::GraphPinType::Vec2: return IM_COL32(92, 192, 172, 255);
        case Scene::GraphPinType::Vec3: return IM_COL32(86, 176, 215, 255);
        case Scene::GraphPinType::Rotation: return IM_COL32(92, 146, 232, 255);
        case Scene::GraphPinType::Vec4: return IM_COL32(156, 126, 214, 255);
        case Scene::GraphPinType::String: return IM_COL32(192, 103, 182, 255);
        case Scene::GraphPinType::Object: return IM_COL32(91, 145, 205, 255);
        case Scene::GraphPinType::AssetID: return IM_COL32(190, 166, 108, 255);
        case Scene::GraphPinType::Color: return IM_COL32(218, 111, 164, 255);
        default: return IM_COL32(178, 184, 190, 255);
    }
}

NodeStyle UniversalGraphEditor::ResolveNodeStyle(const std::string& nodeType) const
{
    NodeStyle style;
    style.titleColor = IM_COL32(48, 88, 122, 255);
    style.bodyColor = IM_COL32(36, 45, 54, 235);

    if (m_getNodeStyle)
    {
        style = m_getNodeStyle(nodeType);
    }

    return style;
}

const UniversalGraphEditor::PinVisual* UniversalGraphEditor::FindPinVisual(Asset::AssetID pinId) const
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

const UniversalGraphEditor::PinVisual* UniversalGraphEditor::FindHoveredPin(const ImVec2& mousePosition) const
{
    for (auto it = m_pinVisuals.rbegin(); it != m_pinVisuals.rend(); ++it)
    {
        const f32 hoverRadius = std::max(4.0f, it->radius + 3.0f);
        const f32 radiusSq = hoverRadius * hoverRadius;
        const f32 dx = mousePosition.x - it->center.x;
        const f32 dy = mousePosition.y - it->center.y;
        if ((dx * dx + dy * dy) <= radiusSq)
        {
            return &(*it);
        }
    }

    return nullptr;
}

Asset::AssetID UniversalGraphEditor::FindHoveredNode(const ImVec2& mousePosition) const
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

void UniversalGraphEditor::DrawBackgroundGrid(const ImVec2& canvasMin, const ImVec2& canvasMax, const UniversalGraphEditorState& state) const
{
    ImDrawList* drawList = ImGui::GetWindowDrawList();

    struct GridLevel
    {
        f32 baseStep;
        f32 baseAlpha;
    };

    static constexpr GridLevel kGridLevels[] = {
        {  8.0f, 0.05f },
        {  32.0f, 0.10f },
        { 128.0f, 0.16f },
        { 512.0f, 0.26f },
    };
    static constexpr usize kNumLevels = sizeof(kGridLevels) / sizeof(kGridLevels[0]);

    for (usize levelIdx = 0; levelIdx < kNumLevels; ++levelIdx)
    {
        const f32 scaled = kGridLevels[levelIdx].baseStep * state.zoom;

        if (scaled < 6.0f)
        {
            continue;
        }

        if (scaled > 800.0f)
        {
            continue;
        }

        f32 alpha = kGridLevels[levelIdx].baseAlpha;

        if (scaled < 14.0f)
        {
            alpha *= (scaled - 6.0f) / 8.0f;
        }

        if (scaled > 600.0f)
        {
            alpha *= (800.0f - scaled) / 200.0f;
        }

        alpha = std::clamp(alpha, 0.0f, 1.0f);

        const ImU32 color = IM_COL32(50, 58, 66, static_cast<int>(alpha * 255.0f));
        const f32 thickness = (levelIdx <= 1) ? 0.5f : 1.0f;

        const f32 offsetX = std::fmod(state.panOffset.x, scaled);
        const f32 offsetY = std::fmod(state.panOffset.y, scaled);

        for (f32 x = canvasMin.x + offsetX; x < canvasMax.x; x += scaled)
        {
            drawList->AddLine(ImVec2(x, canvasMin.y), ImVec2(x, canvasMax.y), color, thickness);
        }

        for (f32 y = canvasMin.y + offsetY; y < canvasMax.y; y += scaled)
        {
            drawList->AddLine(ImVec2(canvasMin.x, y), ImVec2(canvasMax.x, y), color, thickness);
        }
    }

    const f32 originX = canvasMin.x + state.panOffset.x;
    const f32 originY = canvasMin.y + state.panOffset.y;
    const ImU32 axisColor = IM_COL32(76, 92, 110, 60);
    if (originX >= canvasMin.x && originX <= canvasMax.x)
    {
        drawList->AddLine(ImVec2(originX, canvasMin.y), ImVec2(originX, canvasMax.y), axisColor, 1.25f);
    }
    if (originY >= canvasMin.y && originY <= canvasMax.y)
    {
        drawList->AddLine(ImVec2(canvasMin.x, originY), ImVec2(canvasMax.x, originY), axisColor, 1.25f);
    }
}

bool UniversalGraphEditor::DrawCanvasControls(const ImVec2& canvasMin,
                                              const ImVec2& canvasMax,
                                              Scene::NodeGraph& graph,
                                              UniversalGraphEditorState& state)
{
    bool ownsMouse = false;

    ImGui::PushID("GraphCanvasControls");
    ImGui::SetCursorScreenPos(ImVec2(canvasMin.x + 14.0f, canvasMax.y - 44.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 4.0f);
    ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(28, 36, 45, 235));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, IM_COL32(44, 58, 74, 255));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, IM_COL32(63, 91, 126, 255));

    if (ImGui::Button("-", ImVec2(30.0f, 28.0f)))
    {
        state.zoom = ClampZoom(state.zoom * 0.90f);
    }
    ownsMouse = ownsMouse || ImGui::IsItemHovered() || ImGui::IsItemActive();

    ImGui::SameLine(0.0f, 0.0f);
    char zoomText[32] = {};
    std::snprintf(zoomText, sizeof(zoomText), "%d%%", static_cast<int>(std::round(state.zoom * 100.0f)));
    if (ImGui::Button(zoomText, ImVec2(64.0f, 28.0f)))
    {
        state.zoom = 1.0f;
    }
    ownsMouse = ownsMouse || ImGui::IsItemHovered() || ImGui::IsItemActive();

    ImGui::SameLine(0.0f, 0.0f);
    if (ImGui::Button("+", ImVec2(30.0f, 28.0f)))
    {
        state.zoom = ClampZoom(state.zoom * 1.10f);
    }
    ownsMouse = ownsMouse || ImGui::IsItemHovered() || ImGui::IsItemActive();

    ImGui::SameLine(4.0f, 4.0f);
    const bool snapWasEnabled = state.snapEnabled;
    if (ImGui::Button(state.snapEnabled ? "Snap" : "Free", ImVec2(52.0f, 28.0f)))
    {
        state.snapEnabled = !state.snapEnabled;
    }
    ownsMouse = ownsMouse || ImGui::IsItemHovered() || ImGui::IsItemActive();
    if (snapWasEnabled != state.snapEnabled && ImGui::IsItemHovered())
    {
        ImGui::SetTooltip("Toggle grid snapping");
    }

    ImGui::SameLine(4.0f, 4.0f);
    if (ImGui::Button("Fit", ImVec2(42.0f, 28.0f)))
    {
        FrameGraph(graph, state, ImVec2(canvasMax.x - canvasMin.x, canvasMax.y - canvasMin.y), !state.selectedNodes.empty());
    }
    ownsMouse = ownsMouse || ImGui::IsItemHovered() || ImGui::IsItemActive();

    ImGui::SameLine(4.0f, 4.0f);
    if (ImGui::Button(state.showMinimap ? "Map" : "Map Off", ImVec2(state.showMinimap ? 46.0f : 66.0f, 28.0f)))
    {
        state.showMinimap = !state.showMinimap;
    }
    ownsMouse = ownsMouse || ImGui::IsItemHovered() || ImGui::IsItemActive();

    ImGui::PopStyleColor(3);
    ImGui::PopStyleVar();
    ImGui::PopID();

    return ownsMouse;
}

void UniversalGraphEditor::DrawMinimap(const ImVec2& canvasMin,
                                       const ImVec2& canvasMax,
                                       const Scene::NodeGraph& graph,
                                       const UniversalGraphEditorState& state) const
{
    if (graph.nodes.empty())
    {
        return;
    }

    if (!state.showMinimap)
    {
        return;
    }

    ImVec2 boundsMin(FLT_MAX, FLT_MAX);
    ImVec2 boundsMax(-FLT_MAX, -FLT_MAX);
    for (const Scene::GraphNode& node : graph.nodes)
    {
        const ImVec2 nodeSize = ComputeNodeSize(node, &graph);
        boundsMin.x = std::min(boundsMin.x, node.position.x);
        boundsMin.y = std::min(boundsMin.y, node.position.y);
        boundsMax.x = std::max(boundsMax.x, node.position.x + nodeSize.x);
        boundsMax.y = std::max(boundsMax.y, node.position.y + nodeSize.y);
    }

    const ImVec2 mapSize(180.0f, 112.0f);
    const ImVec2 mapMax(canvasMax.x - 18.0f, canvasMax.y - 18.0f);
    const ImVec2 mapMin(mapMax.x - mapSize.x, mapMax.y - mapSize.y);
    const f32 graphW = std::max(1.0f, boundsMax.x - boundsMin.x);
    const f32 graphH = std::max(1.0f, boundsMax.y - boundsMin.y);
    const f32 scale = std::min((mapSize.x - 22.0f) / graphW, (mapSize.y - 30.0f) / graphH);
    const ImVec2 innerMin(mapMin.x + 11.0f, mapMin.y + 22.0f);

    ImDrawList* drawList = ImGui::GetWindowDrawList();
    drawList->AddRectFilled(mapMin, mapMax, IM_COL32(17, 23, 29, 230), 5.0f);
    drawList->AddRect(mapMin, mapMax, IM_COL32(86, 103, 120, 210), 5.0f);
    drawList->AddText(ImVec2(mapMin.x + 8.0f, mapMin.y + 5.0f), IM_COL32(230, 236, 244, 255), "Minimap");

    for (const Scene::GraphNode& node : graph.nodes)
    {
        const NodeStyle style = ResolveNodeStyle(node.type);
        const ImVec2 nMin(
            innerMin.x + (node.position.x - boundsMin.x) * scale,
            innerMin.y + (node.position.y - boundsMin.y) * scale);
        const ImVec2 nMax(
            nMin.x + std::max(8.0f, node.size.x * scale),
            nMin.y + std::max(5.0f, node.size.y * scale));
        const bool selected = state.selectedNodes.find(node.id) != state.selectedNodes.end();
        drawList->AddRectFilled(nMin, nMax, style.titleColor, 1.0f);
        if (selected)
        {
            drawList->AddRect(nMin, nMax, IM_COL32(88, 169, 255, 255), 1.0f, 0, 1.5f);
        }
    }

    const Vec2 viewGraphMin = ScreenToGraph(canvasMin, canvasMin, state.panOffset, state.zoom);
    const Vec2 viewGraphMax = ScreenToGraph(canvasMax, canvasMin, state.panOffset, state.zoom);
    ImVec2 viewMin(
        innerMin.x + (viewGraphMin.x - boundsMin.x) * scale,
        innerMin.y + (viewGraphMin.y - boundsMin.y) * scale);
    ImVec2 viewMax(
        innerMin.x + (viewGraphMax.x - boundsMin.x) * scale,
        innerMin.y + (viewGraphMax.y - boundsMin.y) * scale);
    viewMin = MaxVec(viewMin, innerMin);
    viewMax = MinVec(viewMax, ImVec2(mapMax.x - 11.0f, mapMax.y - 8.0f));
    if (viewMax.x > viewMin.x && viewMax.y > viewMin.y)
    {
        drawList->AddRect(viewMin, viewMax, IM_COL32(66, 151, 255, 255), 0.0f, 0, 1.25f);
    }
}

void UniversalGraphEditor::DrawMarquee(const UniversalGraphEditorState& state) const
{
    if (!state.isMarqueeSelecting)
    {
        return;
    }

    const ImVec2 min = MinVec(state.marqueeStartScreen, state.marqueeEndScreen);
    const ImVec2 max = MaxVec(state.marqueeStartScreen, state.marqueeEndScreen);
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    drawList->AddRectFilled(min, max, IM_COL32(54, 137, 255, 34), 0.0f);
    drawList->AddRect(min, max, IM_COL32(76, 157, 255, 220), 0.0f, 0, 1.0f);
}

void UniversalGraphEditor::BuildVisuals(Scene::NodeGraph& graph, UniversalGraphEditorState& state, const ImVec2& canvasMin)
{
    m_pinVisuals.clear();
    m_nodeVisuals.clear();

    for (Scene::GraphNode& node : graph.nodes)
    {
        const FlowNodeStyle& style = kFlowNodeStyle;
        const ImVec2 computedSize = ComputeNodeSize(node, &graph);
        node.size.x = computedSize.x;
        node.size.y = computedSize.y;

        const f32 visualScale = state.zoom;
        const ImVec2 nodeMin = GraphToScreen(node.position, canvasMin, state.panOffset, state.zoom);
        const ImVec2 nodeSize = ImVec2(computedSize.x * visualScale, computedSize.y * visualScale);
        const ImVec2 nodeMax = ImVec2(nodeMin.x + nodeSize.x, nodeMin.y + nodeSize.y);

        m_nodeVisuals.push_back(NodeVisual{node.id, nodeMin, nodeMax, visualScale});

        const f32 pinCenterY = (style.headerHeight + style.paddingY + (style.pinRowHeight * 0.5f)) * visualScale;
        const f32 pinRowStep = style.pinRowHeight * visualScale;
        const f32 pinPaddingX = style.paddingX * visualScale;

        for (usize pinIndex = 0u; pinIndex < node.inputs.size(); ++pinIndex)
        {
            Scene::GraphPin& pin = node.inputs[pinIndex];
            pin.nodeId = node.id;

            m_pinVisuals.push_back(PinVisual{
                pin.id,
                node.id,
                pin.direction,
                pin.type,
                ImVec2(
                    nodeMin.x + pinPaddingX,
                    nodeMin.y + pinCenterY + (static_cast<f32>(pinIndex) * pinRowStep)),
                style.pinRadius * visualScale,
                pin.name.c_str()});
        }

        for (usize pinIndex = 0u; pinIndex < node.outputs.size(); ++pinIndex)
        {
            Scene::GraphPin& pin = node.outputs[pinIndex];
            pin.nodeId = node.id;

            m_pinVisuals.push_back(PinVisual{
                pin.id,
                node.id,
                pin.direction,
                pin.type,
                ImVec2(
                    nodeMax.x - pinPaddingX,
                    nodeMin.y + pinCenterY + (static_cast<f32>(pinIndex) * pinRowStep)),
                style.pinRadius * visualScale,
                pin.name.c_str()});
        }
    }
}

void UniversalGraphEditor::DrawLinks(Scene::NodeGraph& graph, const UniversalGraphEditorState& state) const
{
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    const f32 linkScale = std::max(0.35f, state.zoom);

    for (const Scene::GraphLink& link : graph.links)
    {
        const PinVisual* outputPin = FindPinVisual(link.outputPinId);
        const PinVisual* inputPin = FindPinVisual(link.inputPinId);
        if (outputPin == nullptr || inputPin == nullptr)
        {
            continue;
        }

        const bool isExec = (outputPin->type == Scene::GraphPinType::Exec);
        const ImU32 color = isExec ? IM_COL32(204, 211, 216, 210) : WithAlpha(ResolvePinColor(outputPin->type), 205u);
        const f32 thickness = (isExec ? 1.85f : 1.55f) * linkScale;
        const f32 tangent = std::max(80.0f * linkScale, std::abs(inputPin->center.x - outputPin->center.x) * 0.5f);

        drawList->AddBezierCubic(
            outputPin->center,
            ImVec2(outputPin->center.x + tangent, outputPin->center.y),
            ImVec2(inputPin->center.x - tangent, inputPin->center.y),
            inputPin->center,
            color,
            thickness);

        if (isExec)
        {
            ImVec2 dir = ImVec2(inputPin->center.x - outputPin->center.x, inputPin->center.y - outputPin->center.y);
            const f32 len = std::sqrt(dir.x * dir.x + dir.y * dir.y);
            if (len > 1e-3f)
            {
                dir.x /= len;
                dir.y /= len;
            }
            DrawArrowHead(drawList, inputPin->center, dir, color, linkScale);
        }
    }
}

void UniversalGraphEditor::DrawNodes(Scene::NodeGraph& graph, const UniversalGraphEditorState& state) const
{
    ImDrawList* drawList = ImGui::GetWindowDrawList();

    for (usize nodeIndex = 0u; nodeIndex < graph.nodes.size() && nodeIndex < m_nodeVisuals.size(); ++nodeIndex)
    {
        const Scene::GraphNode& node = graph.nodes[nodeIndex];
        const NodeVisual& visual = m_nodeVisuals[nodeIndex];
        const bool selected = (state.selectedNodes.find(node.id) != state.selectedNodes.end());

        const NodeStyle style = ResolveNodeStyle(node.type);

        const bool hovered = (state.hoveredNodeId == node.id);
        const FlowNodeStyle& flowStyle = kFlowNodeStyle;
        const f32 visualScale = visual.scale;
        const f32 rounding = flowStyle.rounding * visualScale;
        const f32 headerHeight = flowStyle.headerHeight * visualScale;
        const ImU32 nodeShadow = IM_COL32(0, 0, 0, 72);
        const ImU32 nodeBody = selected ? IM_COL32(24, 31, 38, 250) : IM_COL32(20, 25, 31, 246);
        const ImU32 nodeBorder = selected ? IM_COL32(78, 159, 255, 255)
                               : hovered ? IM_COL32(98, 125, 150, 235)
                               : IM_COL32(46, 58, 68, 220);

        drawList->AddRectFilled(
            ImVec2(visual.min.x + (flowStyle.shadowOffset * visualScale), visual.min.y + (flowStyle.shadowOffset * visualScale)),
            ImVec2(visual.max.x + (flowStyle.shadowOffset * visualScale), visual.max.y + (flowStyle.shadowOffset * visualScale)),
            nodeShadow,
            rounding);

        drawList->AddRectFilled(visual.min, visual.max, nodeBody, rounding);

        drawList->AddRectFilled(
            visual.min,
            ImVec2(visual.max.x, visual.min.y + headerHeight),
            style.titleColor,
            rounding,
            ImDrawFlags_RoundCornersTop);

        drawList->AddRectFilled(
            ImVec2(visual.min.x, visual.min.y + headerHeight - 1.0f),
            ImVec2(visual.max.x, visual.min.y + headerHeight + 1.0f),
            IM_COL32(0, 0, 0, 42));

        drawList->AddRect(visual.min, visual.max, nodeBorder, rounding, 0, flowStyle.borderThickness * visualScale);
        if (selected)
        {
            drawList->AddRect(
                ImVec2(visual.min.x - (3.0f * visualScale), visual.min.y - (3.0f * visualScale)),
                ImVec2(visual.max.x + (3.0f * visualScale), visual.max.y + (3.0f * visualScale)),
                IM_COL32(61, 145, 255, 58),
                rounding + (3.0f * visualScale),
                0,
                3.0f * visualScale);
            drawList->AddRect(
                ImVec2(visual.min.x - visualScale, visual.min.y - visualScale),
                ImVec2(visual.max.x + visualScale, visual.max.y + visualScale),
                IM_COL32(86, 167, 255, 235),
                rounding + visualScale,
                0,
                flowStyle.selectedBorderThickness * visualScale);
        }
        else if (hovered)
        {
            drawList->AddRect(
                visual.min,
                visual.max,
                IM_COL32(164, 183, 204, 205),
                rounding,
                0,
                1.5f * visualScale);
        }

        const char* title = node.name.empty() ? node.type.c_str() : node.name.c_str();
        ImFont* font = ImGui::GetFont();
        const f32 titleFontSize = std::max(1.0f, flowStyle.titleTextSize * visualScale);
        const f32 pinFontSize = std::max(1.0f, flowStyle.pinTextSize * visualScale);
        const ImVec2 titleSize = CalcTextSizeForStyle(title, titleFontSize);
        drawList->AddText(
            font,
            titleFontSize,
            PixelSnap(ImVec2(
                visual.min.x + (flowStyle.paddingX * visualScale),
                visual.min.y + (headerHeight - titleSize.y) * 0.5f)),
            IM_COL32(235, 241, 248, 255),
            title);

        for (const PinVisual& pin : m_pinVisuals)
        {
            if (pin.nodeId != node.id)
            {
                continue;
            }

            const ImU32 pinColor = ResolvePinColor(pin.type);
            const bool pinHovered = (state.hoveredPinId == pin.id);
            const f32 radius = (flowStyle.pinRadius * visualScale) + (pinHovered ? std::max(0.5f, visualScale) : 0.0f);
            drawList->AddCircleFilled(pin.center, radius + 1.0f, IM_COL32(6, 9, 12, 220), 16);
            drawList->AddCircleFilled(pin.center, radius, pinColor, 16);
            drawList->AddCircle(pin.center, radius + 0.75f, pinHovered ? IM_COL32(235, 245, 255, 240) : IM_COL32(9, 13, 17, 235), 16, 1.0f);

            if (pin.direction == Scene::GraphPinDirection::Input)
            {
                const ImVec2 textSize = CalcTextSizeForStyle(pin.name, pinFontSize);
                drawList->AddText(
                    font,
                    pinFontSize,
                    PixelSnap(ImVec2(pin.center.x + radius + (8.0f * visualScale), pin.center.y - (textSize.y * 0.5f))),
                    IM_COL32(196, 207, 217, 255),
                    pin.name);
            }
            else
            {
                const ImVec2 textSize = CalcTextSizeForStyle(pin.name, pinFontSize);
                drawList->AddText(
                    font,
                    pinFontSize,
                    PixelSnap(ImVec2(pin.center.x - radius - (8.0f * visualScale) - textSize.x, pin.center.y - (textSize.y * 0.5f))),
                    IM_COL32(196, 207, 217, 255),
                    pin.name);
            }
        }
    }
}

void UniversalGraphEditor::MoveDraggedNodes(Scene::NodeGraph& graph, UniversalGraphEditorState& state, const ImVec2& mouseDelta)
{
    if (std::abs(mouseDelta.x) <= 0.0001f && std::abs(mouseDelta.y) <= 0.0001f)
    {
        return;
    }

    const f32 invZoom = 1.0f / std::max(state.zoom, 0.001f);
    const Vec2 graphDelta(mouseDelta.x * invZoom, mouseDelta.y * invZoom);
    bool movedAny = false;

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
            if (state.snapEnabled && state.snapStep > 0.001f)
            {
                node.position.x = std::round(node.position.x / state.snapStep) * state.snapStep;
                node.position.y = std::round(node.position.y / state.snapStep) * state.snapStep;
            }
            movedAny = true;
        }
    }

    if (movedAny)
    {
        MarkGraphChanged();
    }
}

void UniversalGraphEditor::ApplyMarqueeSelection(Scene::NodeGraph& graph, UniversalGraphEditorState& state)
{
    const ImVec2 marqueeMin = MinVec(state.marqueeStartScreen, state.marqueeEndScreen);
    const ImVec2 marqueeMax = MaxVec(state.marqueeStartScreen, state.marqueeEndScreen);

    if (!state.marqueeAdditive && !state.marqueeToggle)
    {
        state.selectedNodes.clear();
    }

    for (usize nodeIndex = 0u; nodeIndex < graph.nodes.size() && nodeIndex < m_nodeVisuals.size(); ++nodeIndex)
    {
        const Scene::GraphNode& node = graph.nodes[nodeIndex];
        const NodeVisual& visual = m_nodeVisuals[nodeIndex];
        if (!RectsIntersect(marqueeMin, marqueeMax, visual.min, visual.max))
        {
            continue;
        }

        if (state.marqueeToggle)
        {
            if (state.selectedNodes.find(node.id) != state.selectedNodes.end())
            {
                state.selectedNodes.erase(node.id);
            }
            else
            {
                state.selectedNodes.insert(node.id);
            }
        }
        else
        {
            state.selectedNodes.insert(node.id);
        }
    }
}

void UniversalGraphEditor::FrameGraph(Scene::NodeGraph& graph,
                                      UniversalGraphEditorState& state,
                                      const ImVec2& canvasSize,
                                      bool selectionOnly) const
{
    ImVec2 boundsMin(FLT_MAX, FLT_MAX);
    ImVec2 boundsMax(-FLT_MAX, -FLT_MAX);
    bool found = false;

    for (const Scene::GraphNode& node : graph.nodes)
    {
        if (selectionOnly && state.selectedNodes.find(node.id) == state.selectedNodes.end())
        {
            continue;
        }

        const ImVec2 nodeSize = ComputeNodeSize(node, &graph);
        const f32 width = nodeSize.x;
        const f32 height = nodeSize.y;
        boundsMin.x = std::min(boundsMin.x, node.position.x);
        boundsMin.y = std::min(boundsMin.y, node.position.y);
        boundsMax.x = std::max(boundsMax.x, node.position.x + width);
        boundsMax.y = std::max(boundsMax.y, node.position.y + height);
        found = true;
    }

    if (!found && selectionOnly)
    {
        FrameGraph(graph, state, canvasSize, false);
        return;
    }

    if (!found)
    {
        state.panOffset = ImVec2(canvasSize.x * 0.5f, canvasSize.y * 0.5f);
        state.zoom = 1.0f;
        return;
    }

    const f32 graphW = std::max(1.0f, boundsMax.x - boundsMin.x);
    const f32 graphH = std::max(1.0f, boundsMax.y - boundsMin.y);
    const f32 padding = 120.0f;
    const f32 zoomX = (canvasSize.x - padding) / graphW;
    const f32 zoomY = (canvasSize.y - padding) / graphH;
    state.zoom = ClampZoom(std::min(zoomX, zoomY));

    const f32 centerX = (boundsMin.x + boundsMax.x) * 0.5f;
    const f32 centerY = (boundsMin.y + boundsMax.y) * 0.5f;
    state.panOffset = ImVec2(
        (canvasSize.x * 0.5f) - (centerX * state.zoom),
        (canvasSize.y * 0.5f) - (centerY * state.zoom));
}

void UniversalGraphEditor::DuplicateSelection(Scene::NodeGraph& graph, UniversalGraphEditorState& state)
{
    if (state.selectedNodes.empty())
    {
        return;
    }

    if (m_onBeforeGraphEdit)
    {
        m_onBeforeGraphEdit();
    }

    std::unordered_map<Asset::AssetID, Asset::AssetID, AssetIDHasher> pinIdMap{};
    std::vector<Scene::GraphNode> duplicatedNodes{};

    for (const Scene::GraphNode& node : graph.nodes)
    {
        if (state.selectedNodes.find(node.id) == state.selectedNodes.end())
        {
            continue;
        }

        Scene::GraphNode copy = node;
        copy.id = Scene::GenerateGraphId();
        copy.position.x += 32.0f;
        copy.position.y += 32.0f;

        for (Scene::GraphPin& pin : copy.inputs)
        {
            const Asset::AssetID oldPinId = pin.id;
            pin.id = Scene::GenerateGraphId();
            pin.nodeId = copy.id;
            pinIdMap[oldPinId] = pin.id;
        }

        for (Scene::GraphPin& pin : copy.outputs)
        {
            const Asset::AssetID oldPinId = pin.id;
            pin.id = Scene::GenerateGraphId();
            pin.nodeId = copy.id;
            pinIdMap[oldPinId] = pin.id;
        }

        duplicatedNodes.push_back(static_cast<Scene::GraphNode&&>(copy));
    }

    if (duplicatedNodes.empty())
    {
        return;
    }

    std::vector<Scene::GraphLink> duplicatedLinks{};
    for (const Scene::GraphLink& link : graph.links)
    {
        const auto outIt = pinIdMap.find(link.outputPinId);
        const auto inIt = pinIdMap.find(link.inputPinId);
        if (outIt == pinIdMap.end() || inIt == pinIdMap.end())
        {
            continue;
        }

        Scene::GraphLink copy{};
        copy.id = Scene::GenerateGraphId();
        copy.outputPinId = outIt->second;
        copy.inputPinId = inIt->second;
        duplicatedLinks.push_back(copy);
    }

    state.selectedNodes.clear();
    for (Scene::GraphNode& node : duplicatedNodes)
    {
        state.selectedNodes.insert(node.id);
        graph.nodes.push_back(static_cast<Scene::GraphNode&&>(node));
    }

    for (Scene::GraphLink& link : duplicatedLinks)
    {
        graph.links.push_back(static_cast<Scene::GraphLink&&>(link));
    }

    MarkGraphChanged();
}

void UniversalGraphEditor::MarkGraphChanged() const
{
    if (m_onGraphChanged)
    {
        m_onGraphChanged();
    }
}

} // namespace Genesis::Editor
