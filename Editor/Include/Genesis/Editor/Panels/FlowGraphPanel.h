#pragma once

/// @file FlowGraphPanel.h
/// @brief Standalone dockable Flow Graph editor panel with tabbed multi-document support.

#include <Genesis/Core/Types.h>
#include <Genesis/Editor/Graph/UniversalGraphEditor.h>
#include <Genesis/Editor/Graph/UniversalGraphEditorState.h>
#include <Genesis/Editor/PanelDrawContext.h>
#include <Genesis/Editor/UndoRedo.h>
#include <Genesis/Editor/VisualScript/NodeRegistry.h>
#include <Genesis/Scene/FlowScriptGraph.h>

#include <string>
#include <vector>

namespace Genesis::Editor
{

struct FlowGraphDocument
{
    Scene::FlowScriptGraph graph{};
    UniversalGraphEditorState editorState{};
    std::vector<Scene::FlowScriptGraphValidationError> validationErrors{};
    char filePath[512] = {};
    bool modified = false;
    bool needsValidation = true;
    std::unique_ptr<UndoRedoSystem> undoRedo = std::make_unique<UndoRedoSystem>();

    [[nodiscard]] const char* DisplayName() const
    {
        if (filePath[0] == '\0')
        {
            return "Untitled";
        }

        const char* lastSlash = std::strrchr(filePath, '/');
        if (lastSlash != nullptr)
        {
            return lastSlash + 1;
        }

        const char* lastBackslash = std::strrchr(filePath, '\\');
        if (lastBackslash != nullptr)
        {
            return lastBackslash + 1;
        }

        return filePath;
    }

    [[nodiscard]] bool HasFilePath() const { return filePath[0] != '\0'; }
};

class FlowGraphPanel
{
public:
    FlowGraphPanel();
    ~FlowGraphPanel() = default;

    /// @brief Draws the Flow Graph panel as a standalone ImGui window.
    /// @return true if any document was modified.
    [[nodiscard]] bool Draw(PanelDrawContext& ctx, bool* pOpen = nullptr);

    /// @brief Draws content into an existing ImGui window (for embedding).
    void DrawContent(PanelDrawContext& ctx);

    /// @brief Opens a .gscript file in the editor, creating a new tab.
    /// @return Index of the opened document, or -1 on failure.
    int OpenGScriptFile(const char* filePath);

    /// @brief Returns the file path of the active document, or empty.
    [[nodiscard]] StringView GetCurrentFilePath() const;

    /// @brief Finds the document matching the given file path.
    [[nodiscard]] FlowGraphDocument* FindDocumentByPath(const char* filePath);

    /// @brief Applies a graph snapshot for undo/redo (called by the undo command).
    void ApplyUndoGraphSnapshot(const char* filePath, const Scene::NodeGraph& snapshot);

    /// @brief Returns true when the graph canvas window currently has focus.
    [[nodiscard]] bool IsGraphCanvasFocused() const { return m_graphCanvasFocused; }

private:
    void DrawToolbar();
    void DrawTabBar();
    void DrawLeftSidebar();
    void DrawNodePalette();
    void DrawNodeInspector();
    void DrawBottomPanel();
    void DrawCanvas();

    void DrawVariableList();
    void DrawLibraryFooter();
    void OnCreateNode(const std::string& typeId, const Vec2& position);
    void OnDeleteNode(Asset::AssetID nodeId);
    void OnPinDragCreateNode(const std::string& typeId, const Vec2& position, Asset::AssetID sourcePinId);
    void OnBreakPin(Asset::AssetID pinId, const Vec2& position);
    void OnReconstructPin(Asset::AssetID pinId, u32 axisIndex, const Vec2& position);
    void AppendSequenceOutputPin(Scene::GraphNode& node);
    void MarkActiveDocumentModified(bool needsValidation = true);
    NodeStyle OnGetNodeStyle(const std::string& nodeTypeId) const;
    Scene::GraphNode* CreateNodeInternal(const std::string& typeId, const Vec2& position);

    void RebuildPalette();
    void ValidateActiveGraph();
    void SaveActiveGraph();
    bool CloseDocument(int index);

    [[nodiscard]] FlowGraphDocument* ActiveDocument();
    [[nodiscard]] const FlowGraphDocument* ActiveDocument() const;

private:
    UniversalGraphEditor m_editor{};
    FlowGraphNodeRegistry m_registry{};

    std::vector<FlowGraphDocument> m_documents{};
    int m_activeDocumentIndex = -1;

    float m_leftSidebarRatio = 0.18f;
    float m_rightInspectorRatio = 0.22f;
    float m_bottomPanelRatio = 0.18f;

    char m_paletteFilter[64] = {};
    char m_selectedVarName[64] = {};
    int m_diagnosticsFilter = 0;

    Scene::NodeGraph m_undoPendingBefore{};
    bool m_undoHasPendingBefore = false;
    bool m_undoInhibit = false;
    bool m_undoWasDraggingNodes = false;
    Scene::NodeGraph m_undoNodeMoveBefore{};
    bool m_graphCanvasFocused = false;
};

} // namespace Genesis::Editor
