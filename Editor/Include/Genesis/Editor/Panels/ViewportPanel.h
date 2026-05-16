#pragma once

/// @file ViewportPanel.h
/// @brief Editor viewport panel — displays offscreen render via ImGui::Image.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Math/Mat4x4.h>

namespace Genesis::Render { class Renderer; }
namespace Genesis::Render { enum class EditorViewportDebugView : u8; }
namespace Genesis::Runtime { struct EngineContext; }
namespace Genesis::Runtime { class AssetManager; }

namespace Genesis::Editor
{

struct EditorPreferences;
struct EditorState;
class EditorCamera;
class Gizmos;
class GizmoRenderer;
class EditorSelectionSystem;
class SubMeshProxyStore;
class UndoRedoSystem;

/// @brief ImGui panel displaying the offscreen scene render target.
///
/// The scene is rendered to an offscreen framebuffer by the Renderer.
/// This panel displays that framebuffer via ImGui::Image() and handles
/// viewport resize, mouse input forwarding, and gizmo overlay.
class ViewportPanel
{
public:
    ViewportPanel() = default;
    ~ViewportPanel() = default;

    /// @brief Draws the viewport panel with the rendered scene.
    /// @param state    Editor state for viewport info.
    /// @param renderer The renderer (for viewport texture access).
    /// @param ctx      Engine context for registry/database access.
    /// @param assetManager Runtime asset manager for AssetID -> runtime handle resolution.
    /// @param camera   Editor camera for gizmo view/proj matrices.
    /// @param gizmos   Gizmo system for transform handles.
    /// @param undoRedo Undo/redo system.
    void Draw(EditorState& state,
              Render::Renderer& renderer,
              Runtime::EngineContext& ctx,
              Runtime::AssetManager* assetManager,
              EditorCamera& camera,
              Render::EditorViewportDebugView viewportDebugView,
              bool allowEntitySelection,
              EditorSelectionSystem& selectionSystem,
              EditorPreferences& preferences,
              GizmoRenderer& gizmoRenderer,
              const Mat4x4& iconViewProjection,
              Gizmos& gizmos,
              SubMeshProxyStore& subMeshProxyStore,
              UndoRedoSystem& undoRedo,
              bool* pOpen = nullptr);

    /// @brief Clears the mesh view cache (e.g. after asset reimport).
    /// Call when editor mesh cache is invalidated so selection bounds stay correct.
    static void ClearMeshViewCache();

private:
    enum class ViewportScalingMode : u8
    {
        StretchToFit = 0,
        MaxAspectFit,
        OriginalCentered,
    };

    ViewportScalingMode m_scalingMode = ViewportScalingMode::OriginalCentered;
    u32 m_nativeWidth = 0;
    u32 m_nativeHeight = 0;
    u32 m_lastRenderWidth = 0;
    u32 m_lastRenderHeight = 0;
};

} // namespace Genesis::Editor
