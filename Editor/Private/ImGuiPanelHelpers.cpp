/// @file ImGuiPanelHelpers.cpp
/// @brief Shared editor ImGui layout helpers.

#include <Genesis/Editor/ImGuiPanelHelpers.h>

#include <algorithm>
#include <cstdarg>
#include <cstdio>

namespace Genesis::Editor
{

namespace
{
constexpr ImVec4 kCardHeader = ImVec4(0.155f, 0.158f, 0.165f, 1.0f);
constexpr ImVec4 kCardHeaderHovered = ImVec4(0.205f, 0.210f, 0.220f, 1.0f);
constexpr ImVec4 kCardHeaderActive = ImVec4(0.235f, 0.245f, 0.260f, 1.0f);
constexpr ImVec4 kAccent = ImVec4(0.18f, 0.42f, 0.72f, 1.0f);
constexpr ImVec4 kAccentHovered = ImVec4(0.23f, 0.50f, 0.84f, 1.0f);
constexpr ImVec4 kInactiveButton = ImVec4(0.145f, 0.150f, 0.158f, 1.0f);
constexpr ImVec4 kInactiveButtonHovered = ImVec4(0.195f, 0.205f, 0.220f, 1.0f);

void BeginPropertyRow(const char* label)
{
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", label);
    ImGui::TableSetColumnIndex(1);
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::PushID(label);
}

void EndPropertyRow()
{
    ImGui::PopID();
}

void DrawFormattedValueBox(float value, const char* format)
{
    char valueText[64] = {};
    std::snprintf(valueText, sizeof(valueText), format, value);
    ImGui::TextDisabled("%s", valueText);
}

} // namespace

bool BeginInspectorSection(const InspectorSectionOptions& options)
{
    const char* id = options.id != nullptr ? options.id : options.title;
    const char* title = options.title != nullptr ? options.title : "";

    ImGui::PushID(id);
    ImGui::Spacing();
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(9.0f, 6.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
    ImGui::PushStyleColor(ImGuiCol_Header, kCardHeader);
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, kCardHeaderHovered);
    ImGui::PushStyleColor(ImGuiCol_HeaderActive, kCardHeaderActive);

    char headerLabel[192] = {};
    if (options.icon != nullptr && options.icon[0] != '\0')
    {
        std::snprintf(headerLabel, sizeof(headerLabel), "%s  %s", options.icon, title);
    }
    else
    {
        std::snprintf(headerLabel, sizeof(headerLabel), "%s", title);
    }

    ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_Framed
        | ImGuiTreeNodeFlags_SpanAvailWidth
        | ImGuiTreeNodeFlags_AllowOverlap
        | ImGuiTreeNodeFlags_FramePadding;
    if (options.defaultOpen)
    {
        flags |= ImGuiTreeNodeFlags_DefaultOpen;
    }

    const bool open = ImGui::TreeNodeEx("##Section", flags, "%s", headerLabel);
    ImGui::SetItemAllowOverlap();

    const float rightEdge = ImGui::GetWindowContentRegionMax().x;
    const float frameHeight = ImGui::GetFrameHeight();
    float nextRight = rightEdge;

    if (options.actionLabel != nullptr && options.actionLabel[0] != '\0')
    {
        const ImVec2 textSize = ImGui::CalcTextSize(options.actionLabel);
        const float actionWidth = std::max(frameHeight, textSize.x + 18.0f);
        nextRight -= actionWidth;
        ImGui::SameLine();
        ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), nextRight));
        const bool clicked = DrawIconButton(options.actionLabel, ImVec2(actionWidth, frameHeight));
        if (options.outActionClicked != nullptr)
        {
            *options.outActionClicked = clicked;
        }
        nextRight -= ImGui::GetStyle().ItemSpacing.x;
    }
    else if (options.outActionClicked != nullptr)
    {
        *options.outActionClicked = false;
    }

    if (options.enabled != nullptr)
    {
        nextRight -= frameHeight;
        ImGui::SameLine();
        ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), nextRight));
        ImGui::Checkbox("##SectionEnabled", options.enabled);
    }

    ImGui::PopStyleColor(3);
    ImGui::PopStyleVar(2);

    if (!open)
    {
        ImGui::PopID();
        return false;
    }

    if (options.description != nullptr && options.description[0] != '\0')
    {
        DrawSectionDescription(options.description);
    }

    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, 5.0f));
    ImGui::Indent(8.0f);
    return true;
}

void EndInspectorSection()
{
    ImGui::Unindent(8.0f);
    ImGui::PopStyleVar();
    ImGui::TreePop();
    ImGui::PopID();
    ImGui::Spacing();
}

void DrawSectionDescription(const char* text)
{
    if (text == nullptr || text[0] == '\0')
    {
        return;
    }

    ImGui::PushTextWrapPos(ImGui::GetContentRegionMax().x);
    ImGui::TextDisabled("%s", text);
    ImGui::PopTextWrapPos();
}

bool BeginPropertyGrid(const char* id, float labelWidth)
{
    const ImGuiTableFlags flags = ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_NoSavedSettings;
    if (!ImGui::BeginTable(id, 2, flags))
    {
        return false;
    }

    ImGui::TableSetupColumn("Label", ImGuiTableColumnFlags_WidthFixed, labelWidth);
    ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch);
    return true;
}

void EndPropertyGrid()
{
    ImGui::EndTable();
}

void DrawPropertyRowLabel(const char* label)
{
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", label);
    ImGui::TableSetColumnIndex(1);
}

void DrawPropertyValueText(const char* label, const char* format, ...)
{
    char buffer[256] = {};
    va_list args;
    va_start(args, format);
    std::vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);
    DrawPropertyValueTextUnformatted(label, buffer);
}

void DrawPropertyValueTextUnformatted(const char* label, const char* value)
{
    BeginPropertyRow(label);
    ImGui::TextUnformatted(value != nullptr ? value : "");
    EndPropertyRow();
}

bool DrawPropertyCheckbox(const char* label, bool* value)
{
    BeginPropertyRow(label);
    const bool changed = ImGui::Checkbox("##Value", value);
    EndPropertyRow();
    return changed;
}

bool DrawPropertySliderFloat(const char* label, float* value, float minValue, float maxValue, const char* format)
{
    BeginPropertyRow(label);
    const float valueWidth = 64.0f;
    const float sliderWidth = std::max(64.0f, ImGui::GetContentRegionAvail().x - valueWidth - ImGui::GetStyle().ItemSpacing.x);
    ImGui::SetNextItemWidth(sliderWidth);
    const bool changed = ImGui::SliderFloat("##Value", value, minValue, maxValue, format);
    ImGui::SameLine();
    DrawFormattedValueBox(*value, format);
    EndPropertyRow();
    return changed;
}

bool DrawPropertySliderInt(const char* label, int* value, int minValue, int maxValue, const char* format)
{
    BeginPropertyRow(label);
    const float valueWidth = 64.0f;
    const float sliderWidth = std::max(64.0f, ImGui::GetContentRegionAvail().x - valueWidth - ImGui::GetStyle().ItemSpacing.x);
    ImGui::SetNextItemWidth(sliderWidth);
    const bool changed = ImGui::SliderInt("##Value", value, minValue, maxValue, format);
    ImGui::SameLine();
    ImGui::TextDisabled(format, *value);
    EndPropertyRow();
    return changed;
}

bool DrawPropertyDragFloat(const char* label, float* value, float speed, float minValue, float maxValue, const char* format)
{
    BeginPropertyRow(label);
    const bool changed = ImGui::DragFloat("##Value", value, speed, minValue, maxValue, format);
    EndPropertyRow();
    return changed;
}

bool DrawPropertyDragInt(const char* label, int* value, float speed, int minValue, int maxValue, const char* format)
{
    BeginPropertyRow(label);
    const bool changed = ImGui::DragInt("##Value", value, speed, minValue, maxValue, format);
    EndPropertyRow();
    return changed;
}

bool DrawPropertyDragFloat2(const char* label, float* value, float speed, float minValue, float maxValue, const char* format)
{
    BeginPropertyRow(label);
    const bool changed = ImGui::DragFloat2("##Value", value, speed, minValue, maxValue, format);
    EndPropertyRow();
    return changed;
}

bool DrawPropertyDragFloat3(const char* label, float* value, float speed, float minValue, float maxValue, const char* format)
{
    BeginPropertyRow(label);
    const bool changed = ImGui::DragFloat3("##Value", value, speed, minValue, maxValue, format);
    EndPropertyRow();
    return changed;
}

bool DrawPropertyCombo(const char* label, int* currentItem, const char* const items[], int itemCount)
{
    BeginPropertyRow(label);
    const bool changed = ImGui::Combo("##Value", currentItem, items, itemCount);
    EndPropertyRow();
    return changed;
}

bool DrawPropertyCombo(const char* label, int* currentItem, const char* itemsSeparatedByZeros)
{
    BeginPropertyRow(label);
    const bool changed = ImGui::Combo("##Value", currentItem, itemsSeparatedByZeros);
    EndPropertyRow();
    return changed;
}

bool DrawPropertyColor3(const char* label, float* color)
{
    BeginPropertyRow(label);
    const bool changed = ImGui::ColorEdit3("##Value", color);
    EndPropertyRow();
    return changed;
}

bool DrawPropertyColor4(const char* label, float* color)
{
    BeginPropertyRow(label);
    const bool changed = ImGui::ColorEdit4("##Value", color);
    EndPropertyRow();
    return changed;
}

bool DrawPresetChip(const char* label, bool selected)
{
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 5.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(9.0f, 5.0f));
    ImGui::PushStyleColor(ImGuiCol_Button, selected ? kAccent : kInactiveButton);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, selected ? kAccentHovered : kInactiveButtonHovered);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, kAccent);
    const bool pressed = ImGui::Button(label);
    ImGui::PopStyleColor(3);
    ImGui::PopStyleVar(2);
    return pressed;
}

bool DrawIconButton(const char* label, const ImVec2& size)
{
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 5.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(6.0f, 3.0f));
    const bool pressed = ImGui::Button(label, size);
    ImGui::PopStyleVar(2);
    return pressed;
}

bool DrawPanelSegmentedTabs(const char* id, const char* const labels[], int labelCount, int* activeIndex)
{
    if (labels == nullptr || labelCount <= 0 || activeIndex == nullptr)
    {
        return false;
    }

    bool changed = false;
    ImGui::PushID(id);
    const float spacing = ImGui::GetStyle().ItemSpacing.x;
    const float availableWidth = ImGui::GetContentRegionAvail().x;
    const float buttonWidth = std::max(44.0f, (availableWidth - spacing * static_cast<float>(labelCount - 1)) / static_cast<float>(labelCount));

    for (int i = 0; i < labelCount; ++i)
    {
        if (i > 0)
        {
            ImGui::SameLine();
        }

        const bool selected = (*activeIndex == i);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 5.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(10.0f, 8.0f));
        ImGui::PushStyleColor(ImGuiCol_Button, selected ? kAccent : kInactiveButton);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, selected ? kAccentHovered : kInactiveButtonHovered);
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, kAccent);
        if (ImGui::Button(labels[i], ImVec2(buttonWidth, 0.0f)))
        {
            if (*activeIndex != i)
            {
                *activeIndex = i;
                changed = true;
            }
        }
        ImGui::PopStyleColor(3);
        ImGui::PopStyleVar(2);
    }

    ImGui::PopID();
    return changed;
}

} // namespace Genesis::Editor
