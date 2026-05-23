#pragma once

/// @file EditorState.h
/// @brief Central editor state — selection, mode, and shared data.

#include <Genesis/Core/Types.h>
#include <Genesis/ECS/Entity.h>

namespace Genesis::Editor
{

/// @brief Editor interaction mode.
enum class EditorMode : u8
{
    Edit,       ///< Scene editing mode (default).
    Play,       ///< Simulating the scene.
};

/// @brief Simulation clock state while editor is in play mode.
enum class SimulationClockState : u8
{
    Stopped,    ///< Not in play mode.
    Playing,    ///< Continuous fixed-step simulation.
    Paused,     ///< Simulation paused; advances only through explicit step.
    Stepping,   ///< Executing one or more queued single fixed steps.
};

/// @brief Active gizmo operation.
enum class GizmoOperation : u8
{
    Translate,
    Rotate,
    Scale,
};

/// @brief Active gizmo coordinate space.
enum class GizmoSpace : u8
{
    World,
    Local,
};

/// @brief Active gizmo pivot mode.
enum class GizmoPivotMode : u8
{
    Pivot,
    Center,
};

/// @brief Central state shared across all editor panels.
struct EditorState
{
    static constexpr u32 kInvalidSubMeshIndex = 0xFFFFFFFFu;

    EditorMode      mode           = EditorMode::Edit;
    SimulationClockState simClockState = SimulationClockState::Stopped;
    ECS::Entity     selectedEntity = ECS::Entity::Invalid();
    u32             selectedSubMeshIndex = kInvalidSubMeshIndex;
    GizmoOperation  gizmoOp        = GizmoOperation::Translate;
    GizmoSpace      gizmoSpace     = GizmoSpace::World;
    GizmoPivotMode  gizmoPivotMode = GizmoPivotMode::Pivot;
    bool            gizmoSnapEnabled = false;
    f32             translateSnapIncrement = 1.0f;
    f32             rotateSnapIncrementDegrees = 15.0f;
    f32             scaleSnapIncrement = 0.1f;

    bool viewportHovered    = false;
    bool viewportMouseOwned = false;
    bool viewportFocused    = false;
    bool sceneDirty         = false;
    f32  viewportScreenX  = 0.0f;
    f32  viewportScreenY  = 0.0f;
    f32  viewportWidth    = 800.0f;
    f32  viewportHeight   = 600.0f;
    f32  viewportUvMinX   = 0.0f;
    f32  viewportUvMinY   = 0.0f;
    f32  viewportUvMaxX   = 1.0f;
    f32  viewportUvMaxY   = 1.0f;

    bool requestOpenFlowGraph = false;
    char flowGraphAssetPath[512] = {};

    /// @brief Returns true if an entity is currently selected.
    [[nodiscard]] bool HasSelection() const { return selectedEntity.IsValid(); }

    /// @brief Returns true if a specific submesh on the selected entity is active.
    [[nodiscard]] bool HasSubMeshSelection() const
    {
        return selectedEntity.IsValid() && selectedSubMeshIndex != kInvalidSubMeshIndex;
    }

    /// @brief Clears the current entity selection.
    void ClearSelection()
    {
        selectedEntity = ECS::Entity::Invalid();
        selectedSubMeshIndex = kInvalidSubMeshIndex;
    }
};

} // namespace Genesis::Editor
