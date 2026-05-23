/// @file FlowGraphPanel.cpp
/// @brief Standalone dockable Flow Graph editor panel with tabbed multi-document support.

#include <Genesis/Editor/Panels/FlowGraphPanel.h>

#include <Genesis/Core/Log/Log.h>
#include <Genesis/Core/String/StringView.h>
#include <Genesis/Editor/FontAwesomeIcons.h>
#include <Genesis/Scene/NodeGraph.h>
#include <Genesis/Scene/FlowScriptGraphIO.h>

#include <imgui.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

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

    m_editor.SetDeleteNodeCallback([this](Asset::AssetID nodeId)
    {
        OnDeleteNode(nodeId);
    });

    m_editor.SetGetNodeStyleCallback([this](const std::string& nodeTypeId)
    {
        return OnGetNodeStyle(nodeTypeId);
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
    const float leftWidth = std::max(kSidebarMinWidth, contentWidth * m_leftSidebarRatio);
    const float rightWidth = std::max(kInspectorMinWidth, contentWidth * m_rightInspectorRatio);
    const float canvasWidth = contentWidth - leftWidth - rightWidth - kSplitterThickness * 2.0f;

    // ── Left Sidebar ──────────────────────────────────────────────────────
    if (leftWidth > 0.0f && canvasWidth > kCanvasMinWidth)
    {
        ImGui::BeginChild("##FlowGraphLeft", ImVec2(leftWidth, contentHeight),
                          ImGuiChildFlags_Border);
        DrawLeftSidebar();
        ImGui::EndChild();
        ImGui::SameLine();

        static DraggableSplitter leftSplitter(m_leftSidebarRatio, 0.10f, 0.35f);
        leftSplitter.Draw(true, contentHeight,
                          ImGui::GetID("LeftSplitter"));
        ImGui::SameLine();
    }

    // ── Center Canvas ─────────────────────────────────────────────────────
    ImGui::BeginChild("##FlowGraphCanvas", ImVec2(canvasWidth, contentHeight),
                      ImGuiChildFlags_Border);
    DrawCanvas();
    ImGui::EndChild();
    ImGui::SameLine();

    // ── Right Inspector ───────────────────────────────────────────────────
    if (rightWidth > 0.0f && canvasWidth > kCanvasMinWidth)
    {
        static DraggableSplitter rightSplitter(m_rightInspectorRatio, 0.10f, 0.40f);
        rightSplitter.Draw(true, contentHeight,
                           ImGui::GetID("RightSplitter"));
        ImGui::SameLine();

        ImGui::BeginChild("##FlowGraphInspector", ImVec2(0.0f, contentHeight),
                          ImGuiChildFlags_Border);
        DrawNodeInspector();
        ImGui::EndChild();
    }

    // ── Bottom Panel ──────────────────────────────────────────────────────
    static DraggableSplitter bottomSplitter(m_bottomPanelRatio, 0.08f, 0.50f);
    bottomSplitter.Draw(false, contentAvail.x,
                        ImGui::GetID("BottomSplitter"));

    ImGui::BeginChild("##FlowGraphBottom", ImVec2(0.0f, 0.0f),
                      ImGuiChildFlags_Border);
    DrawBottomPanel();
    ImGui::EndChild();
}

void FlowGraphPanel::DrawToolbar()
{
    const float availWidth = ImGui::GetContentRegionAvail().x;
    const float buttonWidth = 100.0f;

    FlowGraphDocument* doc = ActiveDocument();
    const bool hasDoc = doc != nullptr;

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

    ImGui::EndDisabled();

    ImGui::SameLine(availWidth - 60.0f);
    if (hasDoc && doc->modified)
    {
        ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.2f, 1.0f), ICON_FA_CIRCLE);
    }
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
        m_documents.push_back(static_cast<FlowGraphDocument&&>(newDoc));
        m_activeDocumentIndex = static_cast<int>(m_documents.size()) - 1;
    }

    ImGui::EndTabBar();
}

void FlowGraphPanel::DrawLeftSidebar()
{
    DrawNodePalette();

    ImGui::Separator();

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
                doc->modified = true;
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
                doc->modified = true;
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
            doc->modified = true;
        }

        if (ImGui::Button("+ Add Variable"))
        {
            Scene::FlowScriptVariable variable{};
            variable.name = "NewVar";
            variable.type = Scene::GraphPinType::Float;
            variable.defaultFloat = 0.0f;
            doc->graph.variables.push_back(static_cast<Scene::FlowScriptVariable&&>(variable));
            doc->modified = true;
        }
    }
}

void FlowGraphPanel::DrawNodePalette()
{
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

    ImGui::BeginChild("##PaletteList", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None);

    if (filtered.empty())
    {
        ImGui::TextDisabled("No nodes match filter.");
        ImGui::EndChild();
        return;
    }

    std::string lastCategory{};
    for (const NodePaletteEntry* entry : filtered)
    {
        if (lastCategory != entry->category)
        {
            if (!lastCategory.empty())
            {
                ImGui::Spacing();
            }
            lastCategory = entry->category;

            ImU32 catColor = entry->categoryColor;
            ImGui::PushStyleColor(ImGuiCol_Text, catColor);
            ImGui::TextUnformatted(entry->category.c_str());
            ImGui::PopStyleColor();
        }

        ImGui::PushID(entry->typeId.c_str());
        if (ImGui::Selectable(entry->displayName.c_str(), false))
        {
            // Create node at a visible spot in the canvas
            FlowGraphDocument* doc = ActiveDocument();
            if (doc != nullptr)
            {
                OnCreateNode(entry->typeId, Vec2(400.0f, 200.0f));
            }
        }
        ImGui::PopID();
    }

    ImGui::EndChild();
}

void FlowGraphPanel::DrawNodeInspector()
{
    FlowGraphDocument* doc = ActiveDocument();
    if (doc == nullptr)
    {
        ImGui::TextDisabled("No graph open.");
        return;
    }

    if (doc->editorState.selectedNodes.empty())
    {
        ImGui::TextDisabled("Select a node to edit its properties.");
        return;
    }

    // Inspector works with the first selected node
    const Asset::AssetID selectedId = *doc->editorState.selectedNodes.begin();
    Scene::GraphNode* node = doc->graph.graph.FindNode(selectedId);
    if (node == nullptr)
    {
        ImGui::TextDisabled("Node not found.");
        return;
    }

    ImGui::Text("Node: %s", node->name.c_str());
    ImGui::Text("Type: %s", node->type.c_str());
    ImGui::Separator();

    // Position
    f32 pos[2] = { node->position.x, node->position.y };
    if (ImGui::DragFloat2("Position", pos, 1.0f))
    {
        node->position.x = pos[0];
        node->position.y = pos[1];
        doc->modified = true;
    }

    // Node name (editable)
    char nameBuf[128] = {};
    std::snprintf(nameBuf, sizeof(nameBuf), "%s", node->name.c_str());
    if (ImGui::InputText("Name", nameBuf, sizeof(nameBuf)))
    {
        node->name = nameBuf;
        doc->modified = true;
    }

    ImGui::Separator();

    // Input Pins
    if (!node->inputs.empty())
    {
        ImGui::TextColored(ImVec4(0.5f, 0.8f, 1.0f, 1.0f), "Input Pins:");
        for (const Scene::GraphPin& pin : node->inputs)
        {
            ImGui::BulletText("%s  [%s]",
                             pin.name.c_str(),
                             Scene::PinTypeToString(pin.type));
        }
    }

    // Output Pins
    if (!node->outputs.empty())
    {
        ImGui::Spacing();
        ImGui::TextColored(ImVec4(0.5f, 1.0f, 0.5f, 1.0f), "Output Pins:");
        for (const Scene::GraphPin& pin : node->outputs)
        {
            ImGui::BulletText("%s  [%s]",
                             pin.name.c_str(),
                             Scene::PinTypeToString(pin.type));
        }
    }

    ImGui::Separator();
    ImGui::Spacing();

    // Delete button
    if (ImGui::Button("Delete Node", ImVec2(ImGui::GetContentRegionAvail().x, 0.0f)))
    {
        OnDeleteNode(selectedId);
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

    const ImVec2 panelSize = ImGui::GetContentRegionAvail();

    ImGui::BeginChild("##ErrorsHeader", ImVec2(0.0f, 24.0f), ImGuiChildFlags_None);
    if (doc->validationErrors.empty())
    {
        ImGui::TextColored(ImVec4(0.3f, 0.9f, 0.4f, 1.0f),
                          "OK  No errors. Graph is valid.");
    }
    else
    {
        usize errorCount = 0;
        usize warningCount = 0;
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

        ImGui::TextColored(ImVec4(1.0f, 0.3f, 0.3f, 1.0f),
                          "%zu Errors, %zu Warnings", errorCount, warningCount);
    }
    ImGui::EndChild();

    ImGui::BeginChild("##ErrorsList", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Border);
    for (const Scene::FlowScriptGraphValidationError& error : doc->validationErrors)
    {
        const ImVec4 color = error.isWarning
            ? ImVec4(1.0f, 0.8f, 0.2f, 1.0f)
            : ImVec4(1.0f, 0.3f, 0.3f, 1.0f);

        const char* prefix = error.isWarning ? "[WARN] " : "[ERR]  ";

        ImGui::TextColored(color, "%s%s", prefix, error.message.c_str());
    }
    ImGui::EndChild();
}

void FlowGraphPanel::DrawCanvas()
{
    FlowGraphDocument* doc = ActiveDocument();
    if (doc == nullptr)
    {
        return;
    }

    m_editor.Draw(doc->graph.graph, doc->editorState);
}

void FlowGraphPanel::OnCreateNode(const std::string& typeId, const Vec2& position)
{
    FlowGraphDocument* doc = ActiveDocument();
    if (doc == nullptr)
    {
        return;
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
    doc->modified = true;
    doc->needsValidation = true;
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
    doc->modified = true;
    doc->needsValidation = true;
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
        return;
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

    FlowGraphDocument newDoc{};
    newDoc.graph = static_cast<Scene::FlowScriptGraph&&>(loadedGraph);
    std::snprintf(newDoc.filePath, sizeof(newDoc.filePath), "%s", filePath);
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
