#pragma once

/// @file ImGuiPanelHelpers.h
/// @brief Shared editor ImGui layout helpers for section cards and property grids.

#include <imgui.h>

namespace Genesis::Editor
{

struct InspectorSectionOptions
{
    const char* id = nullptr;
    const char* title = nullptr;
    const char* icon = nullptr;
    const char* description = nullptr;
    bool defaultOpen = true;
    bool* enabled = nullptr;
    const char* actionLabel = nullptr;
    bool* outActionClicked = nullptr;
};

[[nodiscard]] bool BeginInspectorSection(const InspectorSectionOptions& options);
void EndInspectorSection();

void DrawSectionDescription(const char* text);

[[nodiscard]] bool BeginPropertyGrid(const char* id = "PropertyGrid", float labelWidth = 154.0f);
void EndPropertyGrid();

void DrawPropertyRowLabel(const char* label);
void DrawPropertyValueText(const char* label, const char* format, ...);
void DrawPropertyValueTextUnformatted(const char* label, const char* value);

[[nodiscard]] bool DrawPropertyCheckbox(const char* label, bool* value);
[[nodiscard]] bool DrawPropertySliderFloat(const char* label, float* value, float minValue, float maxValue, const char* format = "%.3f");
[[nodiscard]] bool DrawPropertySliderInt(const char* label, int* value, int minValue, int maxValue, const char* format = "%d");
[[nodiscard]] bool DrawPropertyDragFloat(const char* label, float* value, float speed, float minValue, float maxValue, const char* format = "%.3f");
[[nodiscard]] bool DrawPropertyDragInt(const char* label, int* value, float speed, int minValue, int maxValue, const char* format = "%d");
[[nodiscard]] bool DrawPropertyDragFloat2(const char* label, float* value, float speed, float minValue, float maxValue, const char* format = "%.3f");
[[nodiscard]] bool DrawPropertyDragFloat3(const char* label, float* value, float speed, float minValue, float maxValue, const char* format = "%.3f");
[[nodiscard]] bool DrawPropertyCombo(const char* label, int* currentItem, const char* const items[], int itemCount);
[[nodiscard]] bool DrawPropertyCombo(const char* label, int* currentItem, const char* itemsSeparatedByZeros);
[[nodiscard]] bool DrawPropertyColor3(const char* label, float* color);
[[nodiscard]] bool DrawPropertyColor4(const char* label, float* color);

[[nodiscard]] bool DrawPresetChip(const char* label, bool selected = false);
[[nodiscard]] bool DrawIconButton(const char* label, const ImVec2& size = ImVec2(0.0f, 0.0f));
[[nodiscard]] bool DrawPanelSegmentedTabs(const char* id, const char* const labels[], int labelCount, int* activeIndex);

} // namespace Genesis::Editor
