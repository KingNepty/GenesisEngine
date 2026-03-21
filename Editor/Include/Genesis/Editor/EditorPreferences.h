#pragma once

/// @file EditorPreferences.h
/// @brief Configurable editor settings — theme, camera speed, grid.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Math/Vec3.h>

namespace Genesis::Editor
{

/// @brief ImGui visual theme.
enum class EditorTheme : u8
{
    Dark,
    Light,
    Classic,
};

/// @brief Viewport selection visualization mode.
enum class SelectionVisualMode : u8
{
    Outline,
    Bounds,
};

/// @brief User-configurable editor preferences.
struct EditorPreferences
{
    EditorTheme theme             = EditorTheme::Dark;
    f32         cameraSpeed       = 5.0f;
    f32         cameraSensitivity = 0.002f;
    bool        showGrid          = true;
    f32         gridSize          = 10.0f;
    f32         gridSpacing       = 1.0f;
    Vec3        gridColor         = Vec3(0.3f, 0.3f, 0.3f);
    bool        vsyncEnabled      = true;
    bool        showFps           = true;
    bool        showUncappedFps   = false;
    bool        showStats         = false;
    SelectionVisualMode selectionVisualMode = SelectionVisualMode::Outline;
    Vec3               selectionColor = Vec3(0.95f, 0.65f, 0.15f);
    f32                selectionLineThickness = 2.0f;
    f32                selectionOutlinePadding = 6.0f;
    bool               showColliderOutlines = false;
    bool               colliderOutlinesOnlySelected = true;
    Vec3               colliderOutlineColor = Vec3(0.2f, 1.0f, 0.35f);

    /// @brief Applies the current theme to ImGui style.
    void ApplyTheme() const;

    /// @brief Draws the preferences editor panel (ImGui).
    /// @param open Optional open-state pointer for ImGui close button.
    /// @return true if any preference was modified.
    bool DrawPanel(bool* open = nullptr);
};

} // namespace Genesis::Editor
