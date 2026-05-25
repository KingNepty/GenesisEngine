/// @file FlowGraphPanel.cpp
/// @brief Standalone dockable Flow Graph editor panel with tabbed multi-document support.

#include <Genesis/Editor/Panels/FlowGraphPanel.h>

#include <Genesis/Core/Log/Log.h>
#include <Genesis/Core/String/StringView.h>
#include <Genesis/Editor/FontAwesomeIcons.h>
#include <Genesis/Editor/UndoRedo.h>
#include <Genesis/Scene/NodeGraph.h>
#include <Genesis/Scene/FlowScriptGraphIO.h>

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <unordered_map>

#include <windows.h>
#include <commdlg.h>

namespace Genesis::Editor
{

namespace
{

static constexpr auto kLogCategory = Core::Log::Category::Editor;
static constexpr f32 kSplitterThickness = 4.0f;
static constexpr f32 kCanvasMinWidth = 200.0f;
static constexpr f32 kSidebarMinWidth = 180.0f;
static constexpr f32 kInspectorMinWidth = 180.0f;
static constexpr f32 kBottomMinHeight = 60.0f;
static constexpr f32 kToolbarHeight = 32.0f;
static constexpr const char* kNodePaletteDragDropPayload = "GENESIS_FLOW_NODE_TYPE";

struct FlowGraphNodeGraphEditCommand final : EditorCommand
{
    FlowGraphPanel* panel = nullptr;
    char filePath[512] = {};
    Scene::NodeGraph before{};
    Scene::NodeGraph after{};

    void Execute() override { panel->ApplyUndoGraphSnapshot(filePath, after); }
    void Undo()    override { panel->ApplyUndoGraphSnapshot(filePath, before); }
};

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

[[nodiscard]] const char* DisplayCategoryName(const std::string& category)
{
    if (category == "Event") { return "Events"; }
    if (category == "Variable") { return "Variables"; }
    if (category == "Literal") { return "Literals"; }
    if (category == "Input") { return "Input"; }
    if (category == "Character") { return "Character"; }
    if (category == "Time") { return "Time"; }
    if (category == "Debug") { return "Debug"; }
    return category.c_str();
}

[[nodiscard]] const char* CategoryGlyph(const std::string& category)
{
    if (category == "Event") { return ICON_FA_PLAY; }
    if (category == "Flow") { return ICON_FA_ARROWS; }
    if (category == "Math") { return "+"; }
    if (category == "Entity") { return ICON_FA_CUBE; }
    if (category == "Variable") { return ICON_FA_TAG; }
    if (category == "Literal") { return ICON_FA_FILE_CODE; }
    if (category == "Animator") { return ICON_FA_PLAY; }
    if (category == "Input") { return "IN"; }
    if (category == "Character") { return ICON_FA_USER; }
    if (category == "Time") { return "DT"; }
    if (category == "Debug") { return "!"; }
    return ICON_FA_CIRCLE;
}

[[nodiscard]] bool IsInspectorRenameableFlowNode(const Scene::GraphNode& node)
{
    if (node.type == "GetVariable" || node.type == "SetVariable")
    {
        return true;
    }

    return node.type.find("CustomEvent") != std::string::npos
        || node.type.find("CustomFunction") != std::string::npos
        || node.type.find("Function") != std::string::npos;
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

[[nodiscard]] bool IsRotationPin(const Scene::NodeGraph& graph, const Scene::GraphPin& pin)
{
    if (pin.name.find("Rotation") != std::string::npos)
    {
        return true;
    }

    const Scene::GraphNode* node = graph.FindNode(pin.nodeId);
    return node != nullptr && node->type.find("Rotation") != std::string::npos;
}

[[nodiscard]] Scene::GraphPin* FindInputPin(Scene::GraphNode& node, const char* name)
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

[[nodiscard]] Scene::GraphPin* FindOutputPin(Scene::GraphNode& node, const char* name)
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

struct DraggableSplitter
{
    float ratio;
    float minRatio;
    float maxRatio;
    bool dragging;

    DraggableSplitter(float r, float minR, float maxR)
        : ratio(r), minRatio(minR), maxRatio(maxR), dragging(false) {}

    bool Draw(bool horizontal, float availableSize, ImGuiID id)
    {
        const ImVec2 cursor = ImGui::GetCursorPos();
        const ImVec2 size = horizontal
            ? ImVec2(kSplitterThickness, availableSize)
            : ImVec2(availableSize, kSplitterThickness);

        if (horizontal)
        {
            ImGui::SetCursorPos(ImVec2(cursor.x, cursor.y - 4.0f));
        }

        ImGui::PushID(static_cast<int>(id));
        ImGui::InvisibleButton("##splitter", size,
                               horizontal ? ImGuiButtonFlags_MouseButtonLeft
                                          : ImGuiButtonFlags_MouseButtonLeft);
        const bool hovered = ImGui::IsItemHovered();
        const bool active = ImGui::IsItemActive();
        ImGui::PopID();

        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 screenMin = ImGui::GetItemRectMin();
        const ImVec2 screenMax = ImGui::GetItemRectMax();
        const ImU32 color = active ? IM_COL32(100, 140, 200, 255)
                           : hovered ? IM_COL32(70, 95, 130, 255)
                           : IM_COL32(48, 56, 64, 255);
        dl->AddRectFilled(screenMin, screenMax, color);

        if (active)
        {
            const ImVec2 mouseDelta = ImGui::GetIO().MouseDelta;
            const float delta = horizontal ? mouseDelta.x : mouseDelta.y;
            if (availableSize > 1.0f)
            {
                ratio += delta / availableSize;
                ratio = std::clamp(ratio, minRatio, maxRatio);
            }
            dragging = true;
            return true;
        }

        if (dragging && ImGui::IsMouseReleased(ImGuiMouseButton_Left))
        {
            dragging = false;
            return true;
        }

        return false;
    }
};

} // namespace

FlowGraphPanel::FlowGraphPanel()
{
    m_editor.SetCreateNodeCallback([this](const std::string& typeId, const Vec2& pos)
    {
        OnCreateNode(typeId, pos);
    });

    m_editor.SetPinDragCreateNodeCallback([this](const std::string& typeId, const Vec2& pos, Asset::AssetID sourcePinId)
    {
        OnPinDragCreateNode(typeId, pos, sourcePinId);
    });

    m_editor.SetPinDragPaletteProvider([this](Asset::AssetID sourcePinId,
                                              Scene::GraphPinType sourceType,
                                              Scene::GraphPinDirection sourceDirection)
    {
        FlowGraphDocument* doc = ActiveDocument();
        if (doc == nullptr || doc->graph.graph.FindPin(sourcePinId) == nullptr)
        {
            return std::vector<NodePaletteEntry>{};
        }

        return m_registry.GetCompatiblePalette(sourceType, sourceDirection);
    });

    m_editor.SetBreakPinCallback([this](Asset::AssetID pinId, const Vec2& pos)
    {
        OnBreakPin(pinId, pos);
    });

    m_editor.SetReconstructPinCallback([this](Asset::AssetID pinId, u32 axisIndex, const Vec2& pos)
    {
        OnReconstructPin(pinId, axisIndex, pos);
    });

    m_editor.SetDeleteNodeCallback([this](Asset::AssetID nodeId)
    {
        OnDeleteNode(nodeId);
    });

    m_editor.SetGetNodeStyleCallback([this](const std::string& nodeTypeId)
    {
        return OnGetNodeStyle(nodeTypeId);
    });

    m_editor.SetBeforeGraphEditCallback([this]()
    {
        FlowGraphDocument* doc = ActiveDocument();
        if (!doc || m_undoInhibit || m_undoHasPendingBefore)
        {
            return;
        }
        m_undoPendingBefore = doc->graph.graph;
        m_undoHasPendingBefore = true;
    });

    m_editor.SetGraphChangedCallback([this]()
    {
        FlowGraphDocument* doc = ActiveDocument();
        if (!doc)
        {
            return;
        }
        doc->modified = true;
        doc->needsValidation = true;

        if (!m_undoInhibit && m_undoHasPendingBefore)
        {
            // Do not commit while the user is actively dragging a node — wait until the drag ends.
            const bool isDraggingNodes = doc->editorState.draggedNodeId.IsValid()
                                      && !doc->editorState.dragStartPinId.IsValid();
            if (!isDraggingNodes)
            {
                auto* cmd = new FlowGraphNodeGraphEditCommand{};
                cmd->panel = this;
                std::strncpy(cmd->filePath, doc->filePath, sizeof(cmd->filePath) - 1);
                cmd->before = std::move(m_undoPendingBefore);
                cmd->after  = doc->graph.graph;
                doc->undoRedo->Execute(cmd);
                m_undoHasPendingBefore = false;
            }
        }
    });

    m_editor.SetCanRenameNodeCallback([](const Scene::GraphNode& node)
    {
        return IsInspectorRenameableFlowNode(node);
    });

    RebuildPalette();
}

bool FlowGraphPanel::Draw(PanelDrawContext& ctx, bool* pOpen)
{
    const bool hasDocs = !m_documents.empty();
    const char* activeName = hasDocs && m_activeDocumentIndex >= 0
        ? m_documents[static_cast<usize>(m_activeDocumentIndex)].DisplayName()
        : nullptr;

    char windowTitle[256] = {};
    if (activeName != nullptr)
    {
        std::snprintf(windowTitle, sizeof(windowTitle), "Flow Graph - %s###FlowGraphPanel", activeName);
    }
    else
    {
        std::snprintf(windowTitle, sizeof(windowTitle), "Flow Graph###FlowGraphPanel");
    }

    if (!ImGui::Begin(windowTitle, pOpen))
    {
        ImGui::End();
        return false;
    }

    DrawContent(ctx);

    ImGui::End();

    // Report if any document was modified
    for (FlowGraphDocument& doc : m_documents)
    {
        if (doc.modified)
        {
            return true;
        }
    }
    return false;
}

void FlowGraphPanel::DrawContent(PanelDrawContext& ctx)
{
    (void)ctx;

    const ImVec2 contentAvail = ImGui::GetContentRegionAvail();
    if (contentAvail.x < 32.0f || contentAvail.y < 32.0f)
    {
        return;
    }

    DrawToolbar();
    ImGui::Separator();

    DrawTabBar();
    ImGui::Separator();

    if (m_activeDocumentIndex < 0 || m_activeDocumentIndex >= static_cast<int>(m_documents.size()))
    {
        const char* emptyText = "No graph open. Use Asset Browser to create or open a .gscript file.";
        const f32 textWidth = ImGui::CalcTextSize(emptyText).x;
        const f32 availWidth = ImGui::GetContentRegionAvail().x;
        ImGui::SetCursorPosX((availWidth - textWidth) * 0.5f);
        ImGui::TextDisabled("%s", emptyText);
        return;
    }

    const float remainingY = ImGui::GetContentRegionAvail().y;
    const float bottomHeight = std::clamp(remainingY * m_bottomPanelRatio, kBottomMinHeight, remainingY * 0.5f);
    const float contentHeight = remainingY - bottomHeight - kSplitterThickness;

    const float contentWidth = contentAvail.x;
    const float leftWidth = std::clamp(contentWidth * m_leftSidebarRatio, kSidebarMinWidth, contentWidth * 0.45f);
    const float rightWidth = std::clamp(contentWidth * m_rightInspectorRatio, kInspectorMinWidth, contentWidth * 0.45f);
    const float canvasWidth = std::max(kCanvasMinWidth, contentWidth - leftWidth - rightWidth - (kSplitterThickness * 2.0f));

    // ── Left Sidebar ──────────────────────────────────────────────────────
    if (leftWidth > 0.0f)
    {
        ImGui::BeginChild("##FlowGraphLeft", ImVec2(leftWidth, contentHeight),
                          ImGuiChildFlags_Border);
        DrawLeftSidebar();
        ImGui::EndChild();
        ImGui::SameLine();

        static DraggableSplitter leftSplitter(m_leftSidebarRatio, 0.08f, 0.45f);
        if (!leftSplitter.dragging)
        {
            leftSplitter.ratio = m_leftSidebarRatio;
        }
        if (leftSplitter.Draw(true, contentHeight, ImGui::GetID("LeftSplitter")))
        {
            m_leftSidebarRatio = leftSplitter.ratio;
        }
        ImGui::SameLine();
    }

    // ── Center Canvas ─────────────────────────────────────────────────────
    ImGui::BeginChild("##FlowGraphCanvas", ImVec2(canvasWidth, contentHeight),
                      ImGuiChildFlags_Border);
    DrawCanvas();
    ImGui::EndChild();
    ImGui::SameLine();

    // ── Right Inspector ───────────────────────────────────────────────────
    if (rightWidth > 0.0f)
    {
        static DraggableSplitter rightSplitter(m_rightInspectorRatio, 0.10f, 0.40f);
        if (!rightSplitter.dragging)
        {
            rightSplitter.ratio = m_rightInspectorRatio;
        }
        if (rightSplitter.Draw(true, contentHeight, ImGui::GetID("RightSplitter")))
        {
            m_rightInspectorRatio = rightSplitter.ratio;
        }
        ImGui::SameLine();

        ImGui::BeginChild("##FlowGraphInspector", ImVec2(rightWidth, contentHeight),
                          ImGuiChildFlags_Border);
        DrawNodeInspector();
        ImGui::EndChild();
    }

    // ── Bottom Panel ──────────────────────────────────────────────────────
    static DraggableSplitter bottomSplitter(m_bottomPanelRatio, 0.08f, 0.50f);
    if (!bottomSplitter.dragging)
    {
        bottomSplitter.ratio = m_bottomPanelRatio;
    }
    if (bottomSplitter.Draw(false, contentAvail.x, ImGui::GetID("BottomSplitter")))
    {
        m_bottomPanelRatio = bottomSplitter.ratio;
    }

    ImGui::BeginChild("##FlowGraphBottom", ImVec2(0.0f, 0.0f),
                      ImGuiChildFlags_Border);
    DrawBottomPanel();
    ImGui::EndChild();
}

void FlowGraphPanel::DrawToolbar()
{
    const float availWidth = ImGui::GetContentRegionAvail().x;
    const float buttonWidth = 98.0f;

    FlowGraphDocument* doc = ActiveDocument();
    const bool hasDoc = doc != nullptr;

    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 4.0f);
    ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(27, 35, 44, 255));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, IM_COL32(42, 55, 70, 255));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, IM_COL32(55, 82, 116, 255));

    ImGui::BeginDisabled(!hasDoc);

    if (ImGui::Button(ICON_FA_FILE " Save", ImVec2(buttonWidth, 0.0f)))
    {
        SaveActiveGraph();
    }
    ImGui::SameLine();

    if (ImGui::Button(ICON_FA_GEAR " Compile", ImVec2(buttonWidth, 0.0f)))
    {
        if (hasDoc)
        {
            doc->needsValidation = true;
            ValidateActiveGraph();
        }
    }
    ImGui::SameLine();

    ImGui::BeginDisabled(true);
    if (ImGui::Button(ICON_FA_PLAY " Play/Test", ImVec2(buttonWidth, 0.0f)))
    {
    }
    ImGui::SameLine();

    if (ImGui::Button(ICON_FA_MAGNET " Debug", ImVec2(buttonWidth, 0.0f)))
    {
    }
    ImGui::EndDisabled();

    ImGui::SameLine();
    ImGui::Dummy(ImVec2(24.0f, 0.0f));
    ImGui::SameLine();

    if (ImGui::Button(ICON_FA_EXPAND " Auto Arrange", ImVec2(132.0f, 0.0f)))
    {
        if (hasDoc)
        {
            constexpr f32 columnWidth = 260.0f;
            constexpr f32 rowHeight = 145.0f;
            for (usize i = 0; i < doc->graph.graph.nodes.size(); ++i)
            {
                Scene::GraphNode& node = doc->graph.graph.nodes[i];
                node.position.x = static_cast<f32>(i % 4u) * columnWidth;
                node.position.y = static_cast<f32>(i / 4u) * rowHeight;
            }
            MarkActiveDocumentModified(false);
            m_editor.RequestFrameAll(doc->editorState);
        }
    }
    ImGui::SameLine();

    if (ImGui::Button(ICON_FA_CROSSHAIRS " Frame Selection", ImVec2(150.0f, 0.0f)))
    {
        if (hasDoc)
        {
            m_editor.RequestFrameSelection(doc->editorState);
        }
    }
    ImGui::SameLine();

    ImGui::BeginDisabled(true);
    ImGui::Button("Undo", ImVec2(52.0f, 0.0f));
    ImGui::SameLine();
    ImGui::Button("Redo", ImVec2(52.0f, 0.0f));
    ImGui::EndDisabled();
    ImGui::SameLine();

    if (ImGui::Button("Del", ImVec2(42.0f, 0.0f)))
    {
        if (hasDoc)
        {
            m_editor.DeleteSelection(doc->graph.graph, doc->editorState);
        }
    }
    ImGui::SameLine();

    if (ImGui::Button("-", ImVec2(32.0f, 0.0f)))
    {
        if (hasDoc)
        {
            doc->editorState.zoom = std::clamp(doc->editorState.zoom * 0.9f, 0.35f, 2.25f);
        }
    }
    ImGui::SameLine(0.0f, 0.0f);
    char zoomLabel[32] = {};
    if (hasDoc)
    {
        std::snprintf(zoomLabel, sizeof(zoomLabel), "%d%%", static_cast<int>(doc->editorState.zoom * 100.0f));
    }
    else
    {
        std::snprintf(zoomLabel, sizeof(zoomLabel), "100%%");
    }
    if (ImGui::Button(zoomLabel, ImVec2(64.0f, 0.0f)) && hasDoc)
    {
        doc->editorState.zoom = 1.0f;
    }
    ImGui::SameLine(0.0f, 0.0f);
    if (ImGui::Button("+", ImVec2(32.0f, 0.0f)))
    {
        if (hasDoc)
        {
            doc->editorState.zoom = std::clamp(doc->editorState.zoom * 1.1f, 0.35f, 2.25f);
        }
    }
    ImGui::SameLine();

    if (ImGui::Button(ICON_FA_EXPAND " Fit", ImVec2(72.0f, 0.0f)))
    {
        if (hasDoc)
        {
            if (doc->editorState.selectedNodes.empty())
            {
                m_editor.RequestFrameAll(doc->editorState);
            }
            else
            {
                m_editor.RequestFrameSelection(doc->editorState);
            }
        }
    }
    ImGui::SameLine();
    if (ImGui::Button(hasDoc && doc->editorState.showMinimap ? "Map" : "Map Off", ImVec2(70.0f, 0.0f)))
    {
        if (hasDoc)
        {
            doc->editorState.showMinimap = !doc->editorState.showMinimap;
        }
    }

    ImGui::EndDisabled();

    ImGui::SameLine(availWidth - 60.0f);
    if (hasDoc && doc->modified)
    {
        ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.2f, 1.0f), ICON_FA_CIRCLE);
    }

    ImGui::PopStyleColor(3);
    ImGui::PopStyleVar();
}

void FlowGraphPanel::DrawTabBar()
{
    if (!ImGui::BeginTabBar("##FlowGraphTabs", ImGuiTabBarFlags_AutoSelectNewTabs
                                              | ImGuiTabBarFlags_Reorderable
                                              | ImGuiTabBarFlags_FittingPolicyScroll))
    {
        return;
    }

    int tabToClose = -1;

    for (int i = 0; i < static_cast<int>(m_documents.size()); ++i)
    {
        FlowGraphDocument& doc = m_documents[static_cast<usize>(i)];

        char tabLabel[256] = {};
        if (doc.modified)
        {
            std::snprintf(tabLabel, sizeof(tabLabel), "%s *###Tab_%d", doc.DisplayName(), i);
        }
        else
        {
            std::snprintf(tabLabel, sizeof(tabLabel), "%s###Tab_%d", doc.DisplayName(), i);
        }

        bool tabOpen = true;

        ImGuiTabItemFlags flags = ImGuiTabItemFlags_None;
        if (doc.modified)
        {
            flags |= ImGuiTabItemFlags_UnsavedDocument;
        }

        if (ImGui::BeginTabItem(tabLabel, &tabOpen, flags))
        {
            m_activeDocumentIndex = i;
            ImGui::EndTabItem();
        }

        if (!tabOpen)
        {
            tabToClose = i;
        }
    }

    if (tabToClose >= 0)
    {
        CloseDocument(tabToClose);
    }

    // "+" button to create a new untitled graph
    if (ImGui::TabItemButton("+", ImGuiTabItemFlags_Trailing))
    {
        FlowGraphDocument newDoc{};
        static_cast<void>(Scene::EnsureDefaultFlowScriptGraphNodes(newDoc.graph));
        newDoc.modified = true;
        newDoc.needsValidation = true;
        m_documents.push_back(static_cast<FlowGraphDocument&&>(newDoc));
        m_activeDocumentIndex = static_cast<int>(m_documents.size()) - 1;
    }

    ImGui::EndTabBar();
}

void FlowGraphPanel::DrawLeftSidebar()
{
    ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(245, 247, 250, 255));
    ImGui::PushStyleColor(ImGuiCol_TextDisabled, IM_COL32(245, 247, 250, 255));
    DrawNodePalette();
    ImGui::Separator();
    DrawVariableList();
    ImGui::Separator();
    DrawLibraryFooter();
    ImGui::PopStyleColor(2);
}

void FlowGraphPanel::DrawVariableList()
{
    FlowGraphDocument* doc = ActiveDocument();
    if (doc == nullptr)
    {
        return;
    }

    if (ImGui::CollapsingHeader("Variables", ImGuiTreeNodeFlags_DefaultOpen))
    {
        int variableToRemove = -1;

        for (int i = 0; i < static_cast<int>(doc->graph.variables.size()); ++i)
        {
            Scene::FlowScriptVariable& variable = doc->graph.variables[static_cast<usize>(i)];
            ImGui::PushID(i);

            char nameBuf[64] = {};
            std::snprintf(nameBuf, sizeof(nameBuf), "%s", variable.name.c_str());
            if (ImGui::InputText("##VarName", nameBuf, sizeof(nameBuf)))
            {
                variable.name = nameBuf;
                MarkActiveDocumentModified(false);
            }
            ImGui::SameLine();

            const char* typeItems = "Float\0Bool\0Int\0String\0";
            int typeIndex = 0;
            switch (variable.type)
            {
                case Scene::GraphPinType::Bool: typeIndex = 1; break;
                case Scene::GraphPinType::Int: typeIndex = 2; break;
                case Scene::GraphPinType::String: typeIndex = 3; break;
                default: typeIndex = 0; break;
            }
            if (ImGui::Combo("##VarType", &typeIndex, typeItems))
            {
                switch (typeIndex)
                {
                    case 0: variable.type = Scene::GraphPinType::Float; break;
                    case 1: variable.type = Scene::GraphPinType::Bool; break;
                    case 2: variable.type = Scene::GraphPinType::Int; break;
                    case 3: variable.type = Scene::GraphPinType::String; break;
                    default: break;
                }
                MarkActiveDocumentModified(false);
            }

            if (ImGui::Button("X##VarRemove"))
            {
                variableToRemove = i;
            }

            ImGui::PopID();
        }

        if (variableToRemove >= 0)
        {
            doc->graph.variables.erase(doc->graph.variables.begin() + variableToRemove);
            MarkActiveDocumentModified(true);
        }
    }
}

void FlowGraphPanel::DrawNodePalette()
{
    ImGui::TextUnformatted("Library");
    ImGui::SameLine(ImGui::GetContentRegionAvail().x - 12.0f);
    ImGui::TextDisabled("x");

    ImGui::InputTextWithHint("##PaletteFilter", "Search nodes...",
                             m_paletteFilter, sizeof(m_paletteFilter));

    Span<const NodePaletteEntry> palette = m_registry.GetPalette();

    std::vector<const NodePaletteEntry*> filtered;
    filtered.reserve(palette.Size());

    for (const NodePaletteEntry& entry : palette)
    {
        if (ContainsIgnoreCase(entry.displayName.c_str(), m_paletteFilter)
            || ContainsIgnoreCase(entry.category.c_str(), m_paletteFilter))
        {
            filtered.push_back(&entry);
        }
    }

    if (filtered.empty())
    {
        ImGui::TextDisabled("No nodes match filter.");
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

        const int categoryCount = static_cast<int>(categoryEnd - categoryStart);
        char headerLabel[128] = {};
        std::snprintf(headerLabel,
                      sizeof(headerLabel),
                      "%s  %s  %d###FlowPaletteCategory_%s",
                      CategoryGlyph(category),
                      DisplayCategoryName(category),
                      categoryCount,
                      category.c_str());

        const bool categoryOpen = ImGui::CollapsingHeader(headerLabel, ImGuiTreeNodeFlags_DefaultOpen);

        if (categoryOpen)
        {
            for (usize entryIndex = categoryStart; entryIndex < categoryEnd; ++entryIndex)
            {
                const NodePaletteEntry* entry = filtered[entryIndex];
                ImGui::PushID(entry->typeId.c_str());
                ImGui::Indent(10.0f);
                ImGui::Selectable(entry->displayName.c_str(), false, ImGuiSelectableFlags_None, ImVec2(0.0f, 22.0f));

                if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID))
                {
                    ImGui::SetDragDropPayload(kNodePaletteDragDropPayload,
                                              entry->typeId.c_str(),
                                              entry->typeId.size() + 1u);
                    ImGui::TextUnformatted(entry->displayName.c_str());
                    ImGui::EndDragDropSource();
                }

                ImGui::Unindent(10.0f);
                ImGui::PopID();
            }
        }

        categoryStart = categoryEnd;
    }
}

void FlowGraphPanel::DrawLibraryFooter()
{
    ImGui::Dummy(ImVec2(0.0f, 8.0f));
    ImGui::BeginDisabled(true);
    ImGui::Button("+ Add Custom Node", ImVec2(ImGui::GetContentRegionAvail().x, 0.0f));
    ImGui::EndDisabled();

    FlowGraphDocument* doc = ActiveDocument();
    ImGui::BeginDisabled(doc == nullptr);
    if (ImGui::Button("+ Add Variable", ImVec2(ImGui::GetContentRegionAvail().x, 0.0f)) && doc != nullptr)
    {
        Scene::FlowScriptVariable variable{};
        variable.name = "NewVar";
        variable.type = Scene::GraphPinType::Float;
        variable.defaultFloat = 0.0f;
        doc->graph.variables.push_back(static_cast<Scene::FlowScriptVariable&&>(variable));
        MarkActiveDocumentModified(true);
    }
    ImGui::EndDisabled();
}

void FlowGraphPanel::DrawNodeInspector()
{
    FlowGraphDocument* doc = ActiveDocument();
    if (doc == nullptr)
    {
        ImGui::TextDisabled("No graph open.");
        return;
    }

    ImGui::Text("%s Inspector", ICON_FA_GEAR);
    ImGui::Separator();

    if (doc->editorState.selectedNodes.empty())
    {
        ImGui::Spacing();
        ImGui::TextDisabled("Select a node to edit its properties.");
        return;
    }

    const usize selectedCount = doc->editorState.selectedNodes.size();
    if (selectedCount > 1u)
    {
        ImGui::TextColored(ImVec4(0.45f, 0.70f, 1.0f, 1.0f), "%zu nodes selected", selectedCount);
        ImGui::Separator();

        if (ImGui::BeginTabBar("##FlowInspectorTabs"))
        {
            if (ImGui::BeginTabItem("Details"))
            {
                if (ImGui::CollapsingHeader("Common", ImGuiTreeNodeFlags_DefaultOpen))
                {
                    ImGui::Text("Title");
                    ImGui::SameLine(110.0f);
                    ImGui::TextDisabled("Multiple Values");
                    ImGui::Text("Comment");
                    ImGui::SameLine(110.0f);
                    ImGui::TextDisabled("Add a comment...");
                    bool disabled = false;
                    ImGui::Checkbox("Disabled", &disabled);
                }

                if (ImGui::CollapsingHeader("Selection", ImGuiTreeNodeFlags_DefaultOpen))
                {
                    if (ImGui::Button("Focus Selection", ImVec2(ImGui::GetContentRegionAvail().x, 0.0f)))
                    {
                        m_editor.RequestFrameSelection(doc->editorState);
                    }
                    if (ImGui::Button("Delete Selection", ImVec2(ImGui::GetContentRegionAvail().x, 0.0f)))
                    {
                        m_editor.DeleteSelection(doc->graph.graph, doc->editorState);
                    }
                }
                ImGui::EndTabItem();
            }

            if (ImGui::BeginTabItem("Advanced"))
            {
                ImGui::TextDisabled("Select one node to edit node-specific properties.");
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
        }
        return;
    }

    const Asset::AssetID selectedId = *doc->editorState.selectedNodes.begin();
    Scene::GraphNode* node = doc->graph.graph.FindNode(selectedId);
    if (node == nullptr)
    {
        ImGui::TextDisabled("Node not found.");
        return;
    }

    ImGui::TextColored(ImVec4(0.45f, 0.70f, 1.0f, 1.0f), "%s", node->name.c_str());
    ImGui::TextDisabled("%s", node->type.c_str());
    ImGui::Separator();

    if (ImGui::BeginTabBar("##FlowInspectorTabs"))
    {
        if (ImGui::BeginTabItem("Details"))
        {
            if (ImGui::CollapsingHeader("Common", ImGuiTreeNodeFlags_DefaultOpen))
            {
                const bool canRenameTitle = IsInspectorRenameableFlowNode(*node);
                if (canRenameTitle)
                {
                    char nameBuf[128] = {};
                    std::snprintf(nameBuf, sizeof(nameBuf), "%s", node->name.c_str());
                    if (ImGui::InputText("Title", nameBuf, sizeof(nameBuf)))
                    {
                        node->name = nameBuf;
                        MarkActiveDocumentModified(false);
                    }
                }
                else
                {
                    ImGui::Text("Title");
                    ImGui::SameLine(110.0f);
                    ImGui::TextDisabled("%s", node->name.c_str());
                    ImGui::TextDisabled("Built-in node titles are fixed.");
                }

                static char commentBuf[128] = {};
                ImGui::InputTextWithHint("Comment", "Add a comment...", commentBuf, sizeof(commentBuf));

                bool disabled = false;
                ImGui::Checkbox("Disabled", &disabled);
            }

            if (ImGui::CollapsingHeader("Node Properties", ImGuiTreeNodeFlags_DefaultOpen))
            {
                if (node->type == "Sequence")
                {
                    if (ImGui::Button("+ Pin", ImVec2(ImGui::GetContentRegionAvail().x, 0.0f)))
                    {
                        AppendSequenceOutputPin(*node);
                    }
                    ImGui::Spacing();
                }

                if (node->type == "GetRotation" || node->type == "SetRotation")
                {
                    ImGui::TextWrapped(
                        "Euler rotation nodes are for display and one-time convenience. Avoid Get Rotation Euler -> "
                        "modify -> Set Rotation Euler every frame; use Rotate Entity Around Axis or Add Local Rotation.");
                    ImGui::Spacing();
                }

                if (!node->inputs.empty())
                {
                    ImGui::TextColored(ImVec4(0.5f, 0.8f, 1.0f, 1.0f), "Input Pins");
                    for (size_t i = 0; i < node->inputs.size(); ++i)
                    {
                        Scene::GraphPin& pin = node->inputs[i];

                        bool hasLink = false;
                        for (const Scene::GraphLink& link : doc->graph.graph.links)
                        {
                            if (link.inputPinId == pin.id)
                            {
                                hasLink = true;
                                break;
                            }
                        }

                        if (hasLink)
                        {
                            ImGui::BulletText("%s  [%s]", pin.name.c_str(), Scene::PinTypeToString(pin.type));
                        }
                        else
                        {
                            switch (pin.type)
                            {
                                case Scene::GraphPinType::Bool:
                                {
                                    if (ImGui::Checkbox(pin.name.c_str(), &pin.pinBool))
                                    {
                                        MarkActiveDocumentModified(false);
                                    }
                                    break;
                                }
                                case Scene::GraphPinType::Float:
                                {
                                    char label[64];
                                    std::snprintf(label, sizeof(label), "%s##pinfloat_%zu", pin.name.c_str(), i);
                                    if (ImGui::DragFloat(label, &pin.pinFloat, 0.1f))
                                    {
                                        MarkActiveDocumentModified(false);
                                    }
                                    break;
                                }
                                case Scene::GraphPinType::Vec3:
                                {
                                    char label[64];
                                    std::snprintf(label, sizeof(label), "%s##pinvec3_%zu", pin.name.c_str(), i);
                                    if (ImGui::InputFloat3(label, &pin.pinVec3[0]))
                                    {
                                        MarkActiveDocumentModified(false);
                                    }
                                    break;
                                }
                                case Scene::GraphPinType::Rotation:
                                {
                                    char label[64];
                                    std::snprintf(label, sizeof(label), "%s##pinrotation_%zu", pin.name.c_str(), i);
                                    RotationPinEditState& editState = s_rotationPinEditStates[PackGraphId(pin.id)];
                                    const Quat normalizedRotation = NormalizeRotationForUi(pin.pinRotation);
                                    if (!editState.hasCachedValue
                                        || !normalizedRotation.ApproxEqual(editState.cachedRotation, kSmallEpsilon))
                                    {
                                        SyncRotationPinEditState(editState, pin.id, normalizedRotation);
                                    }

                                    Vec3 eulerDegrees = editState.cachedEulerDegrees;
                                    if (ImGui::InputFloat3(label, &eulerDegrees.x))
                                    {
                                        pin.pinRotation = ApplyEulerDeltaToRotation(
                                            editState.cachedRotation,
                                            editState.cachedEulerDegrees,
                                            eulerDegrees);
                                        editState.cachedEulerDegrees = eulerDegrees;
                                        editState.cachedRotation = NormalizeRotationForUi(pin.pinRotation);
                                        editState.hasCachedValue = true;
                                        MarkActiveDocumentModified(false);
                                    }
                                    break;
                                }
                                default:
                                    ImGui::BulletText("%s  [%s]", pin.name.c_str(), Scene::PinTypeToString(pin.type));
                                    break;
                            }
                        }
                    }
                }

                if (!node->outputs.empty())
                {
                    ImGui::Spacing();
                    ImGui::TextColored(ImVec4(0.5f, 1.0f, 0.5f, 1.0f), "Output Pins");
                    for (const Scene::GraphPin& pin : node->outputs)
                    {
                        ImGui::BulletText("%s  [%s]", pin.name.c_str(), Scene::PinTypeToString(pin.type));
                    }
                }
            }

            if (ImGui::Button("Focus Selection", ImVec2(ImGui::GetContentRegionAvail().x, 0.0f)))
            {
                m_editor.RequestFrameSelection(doc->editorState);
            }

            if (ImGui::Button("Delete Node", ImVec2(ImGui::GetContentRegionAvail().x, 0.0f)))
            {
                m_editor.DeleteSelection(doc->graph.graph, doc->editorState);
            }

            ImGui::EndTabItem();
        }

        if (ImGui::BeginTabItem("Advanced"))
        {
            ImGui::TextDisabled("Advanced node metadata is not authored yet.");
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
}

void FlowGraphPanel::DrawBottomPanel()
{
    FlowGraphDocument* doc = ActiveDocument();
    if (doc == nullptr)
    {
        ImGui::TextDisabled("No graph open.");
        return;
    }

    if (doc->needsValidation)
    {
        ValidateActiveGraph();
    }

    usize errorCount = 0;
    usize warningCount = 0;
    usize infoCount = 0;
    for (const Scene::FlowScriptGraphValidationError& e : doc->validationErrors)
    {
        if (e.isWarning)
        {
            ++warningCount;
        }
        else
        {
            ++errorCount;
        }
    }

    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 4.0f);
    ImGui::Text("Messages");
    ImGui::SameLine();
    ImGui::TextColored(ImVec4(0.95f, 0.28f, 0.30f, 1.0f), "[%zu]", errorCount);
    ImGui::SameLine(150.0f);
    ImGui::Text("Warnings");
    ImGui::SameLine();
    ImGui::TextColored(ImVec4(0.95f, 0.73f, 0.25f, 1.0f), "[%zu]", warningCount);
    ImGui::SameLine(300.0f);
    ImGui::Text("Info");
    ImGui::SameLine();
    ImGui::TextColored(ImVec4(0.40f, 0.65f, 1.0f, 1.0f), "[%zu]", infoCount);

    ImGui::SameLine(ImGui::GetContentRegionAvail().x - 170.0f);
    if (ImGui::Button("Clear", ImVec2(70.0f, 0.0f)))
    {
        doc->validationErrors.clear();
        doc->needsValidation = false;
    }
    ImGui::SameLine();
    const char* filters = "Show All\0Messages\0Warnings\0Info\0";
    ImGui::SetNextItemWidth(100.0f);
    ImGui::Combo("##DiagFilter", &m_diagnosticsFilter, filters);
    ImGui::PopStyleVar();

    ImGui::Separator();

    ImGui::BeginChild("##DiagnosticsList", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None);
    if (doc->validationErrors.empty())
    {
        ImGui::TextColored(ImVec4(0.35f, 0.9f, 0.48f, 1.0f), "OK  No diagnostics.");
        ImGui::EndChild();
        return;
    }

    ImGui::Columns(5, "##DiagColumns", false);
    ImGui::SetColumnWidth(0, 28.0f);
    ImGui::SetColumnWidth(1, 90.0f);
    ImGui::SetColumnWidth(3, 170.0f);
    ImGui::SetColumnWidth(4, 80.0f);
    ImGui::TextDisabled(" "); ImGui::NextColumn();
    ImGui::TextDisabled("Severity"); ImGui::NextColumn();
    ImGui::TextDisabled("Message"); ImGui::NextColumn();
    ImGui::TextDisabled("Node"); ImGui::NextColumn();
    ImGui::TextDisabled("Location"); ImGui::NextColumn();
    ImGui::Separator();

    for (const Scene::FlowScriptGraphValidationError& error : doc->validationErrors)
    {
        const bool isWarning = error.isWarning;
        if ((m_diagnosticsFilter == 1 && isWarning)
            || (m_diagnosticsFilter == 2 && !isWarning)
            || m_diagnosticsFilter == 3)
        {
            continue;
        }

        const ImVec4 color = isWarning
            ? ImVec4(1.0f, 0.78f, 0.24f, 1.0f)
            : ImVec4(1.0f, 0.30f, 0.32f, 1.0f);
        const char* severity = isWarning ? "Warning" : "Error";
        const char* icon = isWarning ? "!" : "x";
        const Scene::GraphNode* node = doc->graph.graph.FindNode(error.nodeId);
        const char* nodeName = node != nullptr ? node->name.c_str() : "-";

        ImGui::PushID(static_cast<int>(error.nodeId.low));
        ImGui::TextColored(color, "%s", icon); ImGui::NextColumn();
        ImGui::TextColored(color, "%s", severity); ImGui::NextColumn();
        if (ImGui::Selectable(error.message.c_str(), false, ImGuiSelectableFlags_SpanAllColumns))
        {
            if (error.nodeId.IsValid())
            {
                doc->editorState.selectedNodes.clear();
                doc->editorState.selectedNodes.insert(error.nodeId);
                m_editor.RequestFrameSelection(doc->editorState);
            }
        }
        ImGui::NextColumn();
        ImGui::TextUnformatted(nodeName); ImGui::NextColumn();
        ImGui::TextDisabled("Line 1"); ImGui::NextColumn();
        ImGui::PopID();
    }
    ImGui::Columns(1);
    ImGui::EndChild();
}

void FlowGraphPanel::DrawCanvas()
{
    FlowGraphDocument* doc = ActiveDocument();
    if (doc == nullptr)
    {
        return;
    }

    // Discard any unclaimed before-snapshot from the previous frame (no-op mutation).
    m_undoHasPendingBefore = false;

    m_graphCanvasFocused = ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows);

    // Node-move undo: capture graph state when a drag begins.
    const bool isDraggingNow = doc->editorState.draggedNodeId.IsValid()
                             && !doc->editorState.dragStartPinId.IsValid();
    if (isDraggingNow && !m_undoWasDraggingNodes && !m_undoInhibit)
    {
        m_undoNodeMoveBefore = doc->graph.graph;
    }

    m_editor.Draw(doc->graph.graph, doc->editorState);

    // Node-move undo: commit when drag ends.
    const bool isDraggingAfter = doc->editorState.draggedNodeId.IsValid()
                              && !doc->editorState.dragStartPinId.IsValid();
    if (m_undoWasDraggingNodes && !isDraggingAfter && !m_undoInhibit)
    {
        bool anyMoved = false;
        for (const Scene::GraphNode& nodeAfter : doc->graph.graph.nodes)
        {
            for (const Scene::GraphNode& nodeBefore : m_undoNodeMoveBefore.nodes)
            {
                if (nodeBefore.id == nodeAfter.id
                    && (std::abs(nodeBefore.position.x - nodeAfter.position.x) > 0.01f
                        || std::abs(nodeBefore.position.y - nodeAfter.position.y) > 0.01f))
                {
                    anyMoved = true;
                    break;
                }
            }
            if (anyMoved) break;
        }
        if (anyMoved)
        {
            auto* cmd = new FlowGraphNodeGraphEditCommand{};
            cmd->panel = this;
            std::strncpy(cmd->filePath, doc->filePath, sizeof(cmd->filePath) - 1);
            cmd->before = std::move(m_undoNodeMoveBefore);
            cmd->after  = doc->graph.graph;
            doc->undoRedo->Execute(cmd);
        }
    }
    m_undoWasDraggingNodes = isDraggingAfter;

    // Ctrl+Z / Ctrl+Y when the graph canvas has focus.
    if (m_graphCanvasFocused && !ImGui::GetIO().WantTextInput)
    {
        const bool ctrl = ImGui::GetIO().KeyCtrl;
        if (ctrl && ImGui::IsKeyPressed(ImGuiKey_Z, false))
        {
            if (ImGui::GetIO().KeyShift) { doc->undoRedo->Redo(); }
            else                          { doc->undoRedo->Undo(); }
        }
        if (ctrl && ImGui::IsKeyPressed(ImGuiKey_Y, false))
        {
            doc->undoRedo->Redo();
        }
    }
}

FlowGraphDocument* FlowGraphPanel::FindDocumentByPath(const char* filePath)
{
    if (filePath == nullptr)
    {
        return nullptr;
    }
    for (FlowGraphDocument& doc : m_documents)
    {
        if (std::strcmp(doc.filePath, filePath) == 0)
        {
            return &doc;
        }
    }
    return nullptr;
}

void FlowGraphPanel::ApplyUndoGraphSnapshot(const char* filePath, const Scene::NodeGraph& snapshot)
{
    FlowGraphDocument* doc = FindDocumentByPath(filePath);
    if (doc == nullptr)
    {
        return;
    }
    m_undoInhibit = true;
    doc->graph.graph = snapshot;
    doc->editorState.selectedNodes.clear();
    doc->modified = true;
    doc->needsValidation = true;
    m_undoInhibit = false;
}

void FlowGraphPanel::AppendSequenceOutputPin(Scene::GraphNode& node)
{
    if (node.type != "Sequence")
    {
        return;
    }

    Scene::GraphPin pin{};
    pin.id = Scene::GenerateGraphId();
    pin.direction = Scene::GraphPinDirection::Output;
    pin.type = Scene::GraphPinType::Exec;
    pin.nodeId = node.id;

    char pinName[32] = {};
    std::snprintf(pinName, sizeof(pinName), "Then %zu", node.outputs.size());
    pin.name = pinName;

    node.outputs.push_back(static_cast<Scene::GraphPin&&>(pin));
    node.size.y = 0.0f;
    MarkActiveDocumentModified(true);
}

void FlowGraphPanel::OnCreateNode(const std::string& typeId, const Vec2& position)
{
    static_cast<void>(CreateNodeInternal(typeId, position));
}

Scene::GraphNode* FlowGraphPanel::CreateNodeInternal(const std::string& typeId, const Vec2& position)
{
    FlowGraphDocument* doc = ActiveDocument();
    if (doc == nullptr)
    {
        return nullptr;
    }

    const Scene::FlowScriptNodeType nodeType = Scene::ParseFlowScriptNodeType(typeId);
    const Scene::FlowScriptNodeTypeInfo info = Scene::GetFlowScriptNodeTypeInfo(nodeType);

    Scene::GraphNode node{};
    node.id = Scene::GenerateGraphId();
    node.type = info.typeId;
    node.name = info.displayName;
    node.position = position;
    node.deletable = true;

    for (const Scene::FlowScriptNodePinDef& pinDef : info.inputs)
    {
        Scene::GraphPin pin{};
        pin.id = Scene::GenerateGraphId();
        pin.name = pinDef.name;
        pin.direction = Scene::GraphPinDirection::Input;
        pin.type = pinDef.type;
        pin.nodeId = node.id;
        node.inputs.push_back(static_cast<Scene::GraphPin&&>(pin));
    }

    for (const Scene::FlowScriptNodePinDef& pinDef : info.outputs)
    {
        Scene::GraphPin pin{};
        pin.id = Scene::GenerateGraphId();
        pin.name = pinDef.name;
        pin.direction = Scene::GraphPinDirection::Output;
        pin.type = pinDef.type;
        pin.nodeId = node.id;
        node.outputs.push_back(static_cast<Scene::GraphPin&&>(pin));
    }

    doc->graph.graph.nodes.push_back(static_cast<Scene::GraphNode&&>(node));
    MarkActiveDocumentModified(true);
    return &doc->graph.graph.nodes.back();
}

void FlowGraphPanel::OnDeleteNode(Asset::AssetID nodeId)
{
    FlowGraphDocument* doc = ActiveDocument();
    if (doc == nullptr)
    {
        return;
    }

    static_cast<void>(doc->graph.graph.RemoveNode(nodeId));
    doc->editorState.selectedNodes.erase(nodeId);
    MarkActiveDocumentModified(true);
}

void FlowGraphPanel::OnPinDragCreateNode(const std::string& typeId,
                                         const Vec2& position,
                                         Asset::AssetID sourcePinId)
{
    FlowGraphDocument* doc = ActiveDocument();
    if (doc == nullptr)
    {
        return;
    }

    OnCreateNode(typeId, position);

    if (doc->graph.graph.nodes.empty())
    {
        return;
    }

    const Scene::GraphPin* sourcePin = doc->graph.graph.FindPin(sourcePinId);
    if (sourcePin == nullptr)
    {
        return;
    }

    Scene::GraphNode& newNode = doc->graph.graph.nodes.back();

    if (sourcePin->direction == Scene::GraphPinDirection::Output)
    {
        for (const Scene::GraphPin& pin : newNode.inputs)
        {
            if (doc->graph.graph.CanCreateLink(sourcePinId, pin.id))
            {
                static_cast<void>(doc->graph.graph.AddLink(sourcePinId, pin.id));
                break;
            }
        }
    }
    else
    {
        for (const Scene::GraphPin& pin : newNode.outputs)
        {
            if (doc->graph.graph.CanCreateLink(pin.id, sourcePinId))
            {
                static_cast<void>(doc->graph.graph.AddLink(pin.id, sourcePinId));
                break;
            }
        }
    }
}

void FlowGraphPanel::OnBreakPin(Asset::AssetID pinId, const Vec2& position)
{
    FlowGraphDocument* doc = ActiveDocument();
    if (doc == nullptr)
    {
        return;
    }

    Scene::GraphPin* sourcePin = doc->graph.graph.FindPin(pinId);
    if (sourcePin == nullptr
        || (sourcePin->type != Scene::GraphPinType::Vec3 && sourcePin->type != Scene::GraphPinType::Rotation)
        || IsPinLinked(doc->graph.graph, *sourcePin))
    {
        return;
    }

    const Asset::AssetID sourcePinId = sourcePin->id;
    const Scene::GraphPinDirection sourceDirection = sourcePin->direction;
    const Scene::GraphPinType sourceType = sourcePin->type;
    const Vec3 sourceDefault = sourcePin->pinVec3;
    const Quat sourceRotationDefault = sourcePin->pinRotation;
    const bool quaternionPin = sourceType == Scene::GraphPinType::Rotation;
    const bool eulerRotationPin = !quaternionPin && IsRotationPin(doc->graph.graph, *sourcePin);
    if (sourceDirection == Scene::GraphPinDirection::Output)
    {
        const char* helperType = quaternionPin
            ? "BreakRotationQuaternion"
            : (eulerRotationPin ? "BreakRotation" : "BreakVector");
        Scene::GraphNode* helperNode = CreateNodeInternal(helperType, Vec2(position.x + 36.0f, position.y - 42.0f));
        if (helperNode == nullptr)
        {
            return;
        }

        Scene::GraphPin* helperInput = FindInputPin(*helperNode, (quaternionPin || eulerRotationPin) ? "Rotation" : "Vector");
        if (helperInput != nullptr && doc->graph.graph.AddLink(sourcePinId, helperInput->id))
        {
            MarkActiveDocumentModified(true);
        }
        return;
    }

    const char* helperType = quaternionPin
        ? "MakeRotationQuaternion"
        : (eulerRotationPin ? "MakeRotation" : "MakeVector");
    Scene::GraphNode* helperNode = CreateNodeInternal(helperType, Vec2(position.x - 260.0f, position.y - 42.0f));
    if (helperNode == nullptr)
    {
        return;
    }

    if (quaternionPin)
    {
        if (Scene::GraphPin* xPin = FindInputPin(*helperNode, "X")) { xPin->pinFloat = sourceRotationDefault.x; }
        if (Scene::GraphPin* yPin = FindInputPin(*helperNode, "Y")) { yPin->pinFloat = sourceRotationDefault.y; }
        if (Scene::GraphPin* zPin = FindInputPin(*helperNode, "Z")) { zPin->pinFloat = sourceRotationDefault.z; }
        if (Scene::GraphPin* wPin = FindInputPin(*helperNode, "W")) { wPin->pinFloat = sourceRotationDefault.w; }
    }
    else
    {
        if (Scene::GraphPin* xPin = FindInputPin(*helperNode, "X")) { xPin->pinFloat = sourceDefault.x; }
        if (Scene::GraphPin* yPin = FindInputPin(*helperNode, "Y")) { yPin->pinFloat = sourceDefault.y; }
        if (Scene::GraphPin* zPin = FindInputPin(*helperNode, "Z")) { zPin->pinFloat = sourceDefault.z; }
    }

    Scene::GraphPin* helperOutput = FindOutputPin(*helperNode, (quaternionPin || eulerRotationPin) ? "Rotation" : "Vector");
    if (helperOutput != nullptr && doc->graph.graph.AddLink(helperOutput->id, sourcePinId))
    {
        MarkActiveDocumentModified(true);
    }
}

void FlowGraphPanel::OnReconstructPin(Asset::AssetID pinId, u32 axisIndex, const Vec2& position)
{
    (void)axisIndex;

    FlowGraphDocument* doc = ActiveDocument();
    if (doc == nullptr)
    {
        return;
    }

    Scene::GraphPin* sourcePin = doc->graph.graph.FindPin(pinId);
    if (sourcePin == nullptr
        || (sourcePin->type != Scene::GraphPinType::Vec3 && sourcePin->type != Scene::GraphPinType::Rotation)
        || sourcePin->direction != Scene::GraphPinDirection::Input
        || IsPinLinked(doc->graph.graph, *sourcePin))
    {
        return;
    }

    OnBreakPin(pinId, position);
}

void FlowGraphPanel::MarkActiveDocumentModified(bool needsValidation)
{
    FlowGraphDocument* doc = ActiveDocument();
    if (doc == nullptr)
    {
        return;
    }

    doc->modified = true;
    if (needsValidation)
    {
        doc->needsValidation = true;
    }
}

NodeStyle FlowGraphPanel::OnGetNodeStyle(const std::string& nodeTypeId) const
{
    return m_registry.ResolveNodeStyle(nodeTypeId);
}

void FlowGraphPanel::RebuildPalette()
{
    m_editor.SetNodePalette(m_registry.GetPalette());
}

void FlowGraphPanel::ValidateActiveGraph()
{
    FlowGraphDocument* doc = ActiveDocument();
    if (doc == nullptr)
    {
        return;
    }

    doc->graph.ValidateGraph(doc->validationErrors);
    doc->needsValidation = false;
}

void FlowGraphPanel::SaveActiveGraph()
{
    FlowGraphDocument* doc = ActiveDocument();
    if (doc == nullptr)
    {
        return;
    }

    if (doc->filePath[0] == '\0')
    {
        char buffer[MAX_PATH] = {};
        OPENFILENAMEA ofn = {};
        ofn.lStructSize = sizeof(ofn);
        ofn.lpstrFilter = "Genesis Flow Graph (*.gscript)\0*.gscript\0All Files (*.*)\0*.*\0";
        ofn.lpstrFile = buffer;
        ofn.nMaxFile = sizeof(buffer);
        ofn.lpstrDefExt = "gscript";
        ofn.Flags = OFN_PATHMUSTEXIST | OFN_OVERWRITEPROMPT | OFN_EXPLORER;

        if (!GetSaveFileNameA(&ofn))
        {
            return;
        }

        std::strncpy(doc->filePath, buffer, sizeof(doc->filePath) - 1);
        doc->filePath[sizeof(doc->filePath) - 1] = '\0';
    }

    if (Scene::SaveFlowScriptGraph(doc->graph, doc->filePath))
    {
        doc->modified = false;
        GEN_LOG_INFO(kLogCategory, "[FlowGraphPanel] Saved %s", doc->filePath);
    }
    else
    {
        GEN_LOG_WARN(kLogCategory, "[FlowGraphPanel] Failed to save %s", doc->filePath);
    }
}

bool FlowGraphPanel::CloseDocument(int index)
{
    if (index < 0 || index >= static_cast<int>(m_documents.size()))
    {
        return false;
    }

    FlowGraphDocument& doc = m_documents[static_cast<usize>(index)];

    if (doc.modified)
    {
        // In a real implementation, we'd show a save dialog here.
        // For MVP, just drop unsaved changes silently.
    }

    m_documents.erase(m_documents.begin() + index);

    if (m_documents.empty())
    {
        m_activeDocumentIndex = -1;
    }
    else if (m_activeDocumentIndex >= static_cast<int>(m_documents.size()))
    {
        m_activeDocumentIndex = static_cast<int>(m_documents.size()) - 1;
    }
    else if (m_activeDocumentIndex > index)
    {
        --m_activeDocumentIndex;
    }

    return true;
}

FlowGraphDocument* FlowGraphPanel::ActiveDocument()
{
    if (m_activeDocumentIndex < 0 || m_activeDocumentIndex >= static_cast<int>(m_documents.size()))
    {
        return nullptr;
    }
    return &m_documents[static_cast<usize>(m_activeDocumentIndex)];
}

const FlowGraphDocument* FlowGraphPanel::ActiveDocument() const
{
    if (m_activeDocumentIndex < 0 || m_activeDocumentIndex >= static_cast<int>(m_documents.size()))
    {
        return nullptr;
    }
    return &m_documents[static_cast<usize>(m_activeDocumentIndex)];
}

int FlowGraphPanel::OpenGScriptFile(const char* filePath)
{
    if (filePath == nullptr || filePath[0] == '\0')
    {
        return -1;
    }

    Scene::FlowScriptGraph loadedGraph{};
    if (!Scene::LoadFlowScriptGraph(loadedGraph, filePath))
    {
        GEN_LOG_WARN(kLogCategory, "[FlowGraphPanel] Failed to load .gscript: %s", filePath);
        return -1;
    }

    // Check if this file is already open
    for (int i = 0; i < static_cast<int>(m_documents.size()); ++i)
    {
        if (std::strcmp(m_documents[static_cast<usize>(i)].filePath, filePath) == 0)
        {
            m_activeDocumentIndex = i;
            return i;
        }
    }

    const bool seededDefaults = Scene::EnsureDefaultFlowScriptGraphNodes(loadedGraph);

    FlowGraphDocument newDoc{};
    newDoc.graph = static_cast<Scene::FlowScriptGraph&&>(loadedGraph);
    std::snprintf(newDoc.filePath, sizeof(newDoc.filePath), "%s", filePath);
    newDoc.modified = seededDefaults;
    newDoc.needsValidation = true;

    m_documents.push_back(static_cast<FlowGraphDocument&&>(newDoc));
    m_activeDocumentIndex = static_cast<int>(m_documents.size()) - 1;

    GEN_LOG_INFO(kLogCategory, "[FlowGraphPanel] Opened %s (tab %d)", filePath, m_activeDocumentIndex);
    return m_activeDocumentIndex;
}

StringView FlowGraphPanel::GetCurrentFilePath() const
{
    const FlowGraphDocument* doc = ActiveDocument();
    if (doc == nullptr)
    {
        return StringView();
    }
    return StringView(doc->filePath);
}

} // namespace Genesis::Editor
