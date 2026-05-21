#include <Genesis/Renderer/ImGuiStyle.h>
#include <imgui.h>

namespace Genesis
{
void SetGenesisStyle()
{
    ImGuiStyle& style = ImGui::GetStyle();
    ImVec4* colors = style.Colors;

    // === Window / Frame Rounding ===
    style.WindowRounding    = 0.0f;
    style.FrameRounding     = 4.0f;
    style.GrabRounding      = 3.0f;
    style.TabRounding       = 5.0f;
    style.ChildRounding     = 6.0f;
    style.PopupRounding     = 4.0f;
    style.ScrollbarRounding = 2.0f;

    // === Sizing ===
    style.WindowPadding     = ImVec2(8, 8);
    style.FramePadding      = ImVec2(6, 4);
    style.ItemSpacing       = ImVec2(8, 5);
    style.ItemInnerSpacing  = ImVec2(4, 4);
    style.IndentSpacing     = 20.0f;
    style.ScrollbarSize     = 14.0f;
    style.GrabMinSize       = 10.0f;

    // === Borders ===
    style.WindowBorderSize  = 1.0f;
    style.ChildBorderSize   = 1.0f;
    style.FrameBorderSize   = 0.0f;
    style.TabBorderSize     = 0.0f;

    // === Colors (UE5-like dark charcoal theme) ===
    // Main backgrounds — UE5 uses ~#1f2020 ≈ 0.12 normalised
    colors[ImGuiCol_WindowBg]             = ImVec4(0.11f, 0.11f, 0.11f, 1.00f);
    colors[ImGuiCol_ChildBg]              = ImVec4(0.10f, 0.10f, 0.10f, 1.00f);
    colors[ImGuiCol_PopupBg]              = ImVec4(0.09f, 0.09f, 0.09f, 0.98f);

    // Headers (collapsing headers, tree nodes)
    colors[ImGuiCol_Header]               = ImVec4(0.16f, 0.16f, 0.16f, 1.00f);
    colors[ImGuiCol_HeaderHovered]        = ImVec4(0.22f, 0.22f, 0.22f, 1.00f);
    colors[ImGuiCol_HeaderActive]         = ImVec4(0.26f, 0.26f, 0.26f, 1.00f);

    // Buttons
    colors[ImGuiCol_Button]               = ImVec4(0.16f, 0.16f, 0.16f, 1.00f);
    colors[ImGuiCol_ButtonHovered]        = ImVec4(0.22f, 0.22f, 0.22f, 1.00f);
    colors[ImGuiCol_ButtonActive]         = ImVec4(0.28f, 0.28f, 0.28f, 1.00f);

    // Frame backgrounds (input fields, sliders)
    colors[ImGuiCol_FrameBg]              = ImVec4(0.09f, 0.09f, 0.09f, 1.00f);
    colors[ImGuiCol_FrameBgHovered]       = ImVec4(0.14f, 0.14f, 0.14f, 1.00f);
    colors[ImGuiCol_FrameBgActive]        = ImVec4(0.18f, 0.18f, 0.18f, 1.00f);

    // Title bar
    colors[ImGuiCol_TitleBg]              = ImVec4(0.08f, 0.08f, 0.08f, 1.00f);
    colors[ImGuiCol_TitleBgActive]        = ImVec4(0.10f, 0.10f, 0.10f, 1.00f);
    colors[ImGuiCol_TitleBgCollapsed]     = ImVec4(0.08f, 0.08f, 0.08f, 0.75f);

    // Tabs
    colors[ImGuiCol_Tab]                  = ImVec4(0.070f, 0.074f, 0.082f, 1.00f);
    colors[ImGuiCol_TabHovered]           = ImVec4(0.18f, 0.22f, 0.28f, 1.00f);
    colors[ImGuiCol_TabActive]            = ImVec4(0.145f, 0.160f, 0.185f, 1.00f);
    colors[ImGuiCol_TabUnfocused]         = ImVec4(0.060f, 0.064f, 0.070f, 1.00f);
    colors[ImGuiCol_TabUnfocusedActive]   = ImVec4(0.110f, 0.122f, 0.140f, 1.00f);
    colors[ImGuiCol_TabSelected]          = ImVec4(0.160f, 0.180f, 0.215f, 1.00f);
    colors[ImGuiCol_TabSelectedOverline]  = ImVec4(0.22f, 0.48f, 0.84f, 1.00f);

    // Separator / Border
    colors[ImGuiCol_Separator]            = ImVec4(0.10f, 0.10f, 0.10f, 1.00f);
    colors[ImGuiCol_SeparatorHovered]     = ImVec4(0.30f, 0.30f, 0.30f, 1.00f);
    colors[ImGuiCol_SeparatorActive]      = ImVec4(0.40f, 0.40f, 0.40f, 1.00f);
    colors[ImGuiCol_Border]               = ImVec4(0.10f, 0.10f, 0.10f, 1.00f);

    // Scrollbar
    colors[ImGuiCol_ScrollbarBg]          = ImVec4(0.08f, 0.08f, 0.08f, 1.00f);
    colors[ImGuiCol_ScrollbarGrab]        = ImVec4(0.22f, 0.22f, 0.22f, 1.00f);
    colors[ImGuiCol_ScrollbarGrabHovered] = ImVec4(0.28f, 0.28f, 0.28f, 1.00f);
    colors[ImGuiCol_ScrollbarGrabActive]  = ImVec4(0.34f, 0.34f, 0.34f, 1.00f);

    // Checkbox / Slider accent (subtle light checkmark, grabs bluish)
    colors[ImGuiCol_CheckMark]            = ImVec4(0.95f, 0.95f, 0.95f, 1.00f);
    colors[ImGuiCol_SliderGrab]           = ImVec4(0.20f, 0.30f, 0.46f, 1.00f);
    colors[ImGuiCol_SliderGrabActive]     = ImVec4(0.30f, 0.45f, 0.70f, 1.00f);

    // Selection highlight (scene hierarchy selection - subtle bluish)
    colors[ImGuiCol_NavHighlight]         = ImVec4(0.16f, 0.30f, 0.52f, 1.00f);

    // Menu bar
    colors[ImGuiCol_MenuBarBg]            = ImVec4(0.09f, 0.09f, 0.09f, 1.00f);

    // Tables / Headers
    colors[ImGuiCol_TableHeaderBg]        = ImVec4(0.20f, 0.20f, 0.20f, 1.00f);
    colors[ImGuiCol_TableBorderStrong]    = ImVec4(0.12f, 0.12f, 0.12f, 1.00f);
    colors[ImGuiCol_TableBorderLight]     = ImVec4(0.10f, 0.10f, 0.10f, 1.00f);
    colors[ImGuiCol_TableRowBg]           = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
    colors[ImGuiCol_TableRowBgAlt]        = ImVec4(1.00f, 1.00f, 1.00f, 0.03f);

    // Plots
    colors[ImGuiCol_PlotLines]            = ImVec4(0.75f, 0.75f, 0.75f, 1.00f);
    colors[ImGuiCol_PlotLinesHovered]     = ImVec4(0.90f, 0.70f, 0.00f, 1.00f);
    colors[ImGuiCol_PlotHistogram]        = ImVec4(0.90f, 0.70f, 0.00f, 1.00f);
    colors[ImGuiCol_PlotHistogramHovered] = ImVec4(1.00f, 0.60f, 0.00f, 1.00f);

    // Ensure full alpha for main backgrounds
    colors[ImGuiCol_WindowBg].w = 1.00f;
    colors[ImGuiCol_ChildBg].w  = 1.00f;

    // Text
    colors[ImGuiCol_Text]                 = ImVec4(0.94f, 0.94f, 0.94f, 1.00f); // Slightly brighter
    colors[ImGuiCol_TextDisabled]         = ImVec4(0.40f, 0.40f, 0.40f, 1.00f);

    // Resize grip
    colors[ImGuiCol_ResizeGrip]           = ImVec4(0.25f, 0.25f, 0.25f, 0.25f);
    colors[ImGuiCol_ResizeGripHovered]    = ImVec4(0.40f, 0.40f, 0.40f, 0.67f);
    colors[ImGuiCol_ResizeGripActive]     = ImVec4(0.50f, 0.50f, 0.50f, 0.95f);

    // Docking
    colors[ImGuiCol_DockingPreview]       = ImVec4(0.16f, 0.32f, 0.54f, 0.80f);
    colors[ImGuiCol_DockingEmptyBg]       = ImVec4(0.08f, 0.08f, 0.08f, 1.00f);
}

} // namespace Genesis
