/// @file EditorPreferences.cpp
/// @brief Editor preferences panel — theme, camera, grid settings.

#include <Genesis/Editor/EditorPreferences.h>

#include <imgui.h>
#include <Genesis/Renderer/ImGuiStyle.h>

namespace Genesis::Editor
{

void EditorPreferences::ApplyTheme() const
{
    switch (theme)
    {
    case EditorTheme::Dark:
        Genesis::SetGenesisStyle();
        break;
    case EditorTheme::Light:
        ImGui::StyleColorsLight();
        break;
    case EditorTheme::Classic:
        ImGui::StyleColorsClassic();
        break;
    }
}

bool EditorPreferences::DrawPanel(bool* open)
{
    bool changed = false;

    if (!ImGui::Begin("Preferences", open))
    {
        ImGui::End();
        return false;
    }

    // Theme selection.
    const char* themeNames[] = { "Dark", "Light", "Classic" };
    i32 currentTheme = static_cast<i32>(theme);
    if (ImGui::Combo("Theme", &currentTheme, themeNames, 3))
    {
        theme = static_cast<EditorTheme>(currentTheme);
        ApplyTheme();
        changed = true;
    }

    ImGui::Separator();
    ImGui::Text("Camera");

    if (ImGui::DragFloat("Move Speed", &cameraSpeed, 0.1f, 0.5f, 100.0f, "%.1f"))
    {
        changed = true;
    }

    if (ImGui::DragFloat("Look Sensitivity", &cameraSensitivity, 0.0001f, 0.001f, 0.01f, "%.4f"))
    {
        changed = true;
    }

    ImGui::Separator();
    ImGui::Text("Grid");

    if (ImGui::Checkbox("Show Grid", &showGrid))
    {
        changed = true;
    }

    if (showGrid)
    {
        if (ImGui::DragFloat("Grid Size", &gridSize, 0.5f, 1.0f, 100.0f, "%.1f"))
        {
            changed = true;
        }

        if (ImGui::DragFloat("Grid Spacing", &gridSpacing, 0.1f, 0.1f, 10.0f, "%.1f"))
        {
            changed = true;
        }

        f32 color[3] = { gridColor.x, gridColor.y, gridColor.z };
        if (ImGui::ColorEdit3("Grid Color", color))
        {
            gridColor = Vec3(color[0], color[1], color[2]);
            changed = true;
        }
    }

    ImGui::Separator();
    ImGui::Text("Display");

    if (ImGui::Checkbox("VSync", &vsyncEnabled))
    {
        changed = true;
    }

    ImGui::Separator();
    ImGui::Text("Debug FPS");

    if (ImGui::Checkbox("Show FPS", &showFps))
    {
        changed = true;
    }

    if (ImGui::Checkbox("Uncapped FPS", &showUncappedFps))
    {
        changed = true;
    }

    if (ImGui::Checkbox("Show Stats", &showStats))
    {
        changed = true;
    }

    ImGui::Separator();
    ImGui::Text("Selection");

    const char* selectionModeNames[] = { "Outline", "Bounds" };
    i32 currentSelectionMode = static_cast<i32>(selectionVisualMode);
    if (ImGui::Combo("Selection Mode", &currentSelectionMode, selectionModeNames, 2))
    {
        selectionVisualMode = static_cast<SelectionVisualMode>(currentSelectionMode);
        changed = true;
    }

    f32 selectionColorUi[3] = { selectionColor.x, selectionColor.y, selectionColor.z };
    if (ImGui::ColorEdit3("Selection Color", selectionColorUi))
    {
        selectionColor = Vec3(selectionColorUi[0], selectionColorUi[1], selectionColorUi[2]);
        changed = true;
    }

    if (selectionVisualMode == SelectionVisualMode::Outline)
    {
        if (ImGui::DragFloat("Selection Thickness", &selectionLineThickness, 0.1f, 1.0f, 8.0f, "%.1f"))
        {
            changed = true;
        }

        if (ImGui::DragFloat("Outline Padding", &selectionOutlinePadding, 0.25f, 0.0f, 32.0f, "%.1f"))
        {
            changed = true;
        }
    }

    ImGui::Separator();
    ImGui::Text("Colliders");

    if (ImGui::Checkbox("Show Collider Outlines", &showColliderOutlines))
    {
        changed = true;
    }

    if (showColliderOutlines)
    {
        if (ImGui::Checkbox("Selected Entities Only", &colliderOutlinesOnlySelected))
        {
            changed = true;
        }

        f32 colliderColorUi[3] = { colliderOutlineColor.x, colliderOutlineColor.y, colliderOutlineColor.z };
        if (ImGui::ColorEdit3("Collider Outline Color", colliderColorUi))
        {
            colliderOutlineColor = Vec3(colliderColorUi[0], colliderColorUi[1], colliderColorUi[2]);
            changed = true;
        }
    }

    ImGui::End();
    return changed;
}

} // namespace Genesis::Editor
