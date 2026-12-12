#include "ui_theme.h"

namespace ui_theme
{
    namespace
    {
        palette g_palette{};

        constexpr ImVec4 rgba(uint8_t r, uint8_t g, uint8_t b, float a = 1.0f)
        {
            return ImVec4(r / 255.0f, g / 255.0f, b / 255.0f, a);
        }

        void apply_geometry(ImGuiStyle &s)
        {
            s.WindowPadding = ImVec2(10.0f, 8.0f);
            s.FramePadding = ImVec2(8.0f, 5.0f);
            s.CellPadding = ImVec2(6.0f, 4.0f);
            s.ItemSpacing = ImVec2(8.0f, 6.0f);
            s.ItemInnerSpacing = ImVec2(6.0f, 4.0f);
            s.TouchExtraPadding = ImVec2(0.0f, 0.0f);
            s.IndentSpacing = 18.0f;
            s.ScrollbarSize = 11.0f;
            s.GrabMinSize = 10.0f;

            s.WindowBorderSize = 1.0f;
            s.ChildBorderSize = 1.0f;
            s.PopupBorderSize = 1.0f;
            s.FrameBorderSize = 1.0f;
            s.TabBorderSize = 0.0f;
            s.DockingSeparatorSize = 1.0f;

            s.WindowRounding = 6.0f;
            s.ChildRounding = 5.0f;
            s.FrameRounding = 5.0f;
            s.PopupRounding = 6.0f;
            s.ScrollbarRounding = 6.0f;
            s.GrabRounding = 4.0f;
            s.TabRounding = 5.0f;

            s.WindowTitleAlign = ImVec2(0.0f, 0.5f);
            s.WindowMenuButtonPosition = ImGuiDir_None;
            s.ColorButtonPosition = ImGuiDir_Right;
            s.ButtonTextAlign = ImVec2(0.5f, 0.5f);
            s.SelectableTextAlign = ImVec2(0.0f, 0.5f);
            s.SeparatorTextBorderSize = 1.0f;
            s.SeparatorTextPadding = ImVec2(8.0f, 3.0f);
            s.HoverStationaryDelay = 0.35f;
        }
    }    // namespace

    //////////////////////////////////////////////////////////////////////

    bool resolve_is_dark(int theme_setting)
    {
        if(theme_setting == settings::theme_dark) {
            return true;
        }
        if(theme_setting == settings::theme_light) {
            return false;
        }
        SDL_SystemTheme sys = SDL_GetSystemTheme();
        if(sys == SDL_SYSTEM_THEME_LIGHT) {
            return false;
        }
        return true;    // Default to dark if OS reports dark or unknown
    }

    //////////////////////////////////////////////////////////////////////

    void apply_imgui_theme(bool dark, float ui_scale)
    {
        if(ui_scale <= 0.0f) {
            ui_scale = 1.0f;
        }
        ImGuiStyle &style = ImGui::GetStyle();
        style = ImGuiStyle();
        apply_geometry(style);
        if(ui_scale != 1.0f) {
            style.ScaleAllSizes(ui_scale);
        }
        style.FontScaleDpi = ui_scale;

        ImVec4 *c = style.Colors;

        if(dark) {
            // Neutral charcoal desktop palette (inspired by native macOS / Win11 dark / Linear / Zed)
            ImVec4 const bg_deep = rgba(24, 25, 29);        // #18191D - recessed areas / dock bg
            ImVec4 const bg_panel = rgba(33, 35, 40);       // #212328 - window / sidebar surface
            ImVec4 const bg_popup = rgba(39, 41, 48);       // #272930 - popups / menus
            ImVec4 const bg_control = rgba(46, 49, 57);     // #2E3139 - inputs / buttons
            ImVec4 const bg_hover = rgba(57, 61, 71);       // #393D47 - hovered control
            ImVec4 const bg_active = rgba(68, 73, 85);      // #444955 - pressed control
            ImVec4 const border = rgba(255, 255, 255, 0.09f);
            ImVec4 const border_soft = rgba(255, 255, 255, 0.05f);

            ImVec4 const text_pri = rgba(232, 235, 240);    // #E8EBF0
            ImVec4 const text_mut = rgba(145, 152, 166);    // #9198A6

            ImVec4 const accent = rgba(59, 130, 246);       // #3B82F6
            ImVec4 const accent_hov = rgba(79, 146, 252);   // #4F92FC
            ImVec4 const accent_act = rgba(37, 99, 235);    // #2563EB
            ImVec4 const accent_sel = rgba(59, 130, 246, 0.24f);
            ImVec4 const accent_sel_hov = rgba(59, 130, 246, 0.34f);

            c[ImGuiCol_Text] = text_pri;
            c[ImGuiCol_TextDisabled] = text_mut;
            c[ImGuiCol_WindowBg] = bg_panel;
            c[ImGuiCol_ChildBg] = rgba(0, 0, 0, 0.0f);
            c[ImGuiCol_PopupBg] = bg_popup;
            c[ImGuiCol_Border] = border;
            c[ImGuiCol_BorderShadow] = rgba(0, 0, 0, 0.0f);

            c[ImGuiCol_FrameBg] = bg_control;
            c[ImGuiCol_FrameBgHovered] = bg_hover;
            c[ImGuiCol_FrameBgActive] = bg_active;

            c[ImGuiCol_TitleBg] = bg_deep;
            c[ImGuiCol_TitleBgActive] = bg_deep;
            c[ImGuiCol_TitleBgCollapsed] = bg_deep;
            c[ImGuiCol_MenuBarBg] = bg_panel;

            c[ImGuiCol_ScrollbarBg] = rgba(0, 0, 0, 0.0f);
            c[ImGuiCol_ScrollbarGrab] = rgba(255, 255, 255, 0.16f);
            c[ImGuiCol_ScrollbarGrabHovered] = rgba(255, 255, 255, 0.28f);
            c[ImGuiCol_ScrollbarGrabActive] = rgba(255, 255, 255, 0.38f);

            c[ImGuiCol_CheckMark] = accent_hov;
            c[ImGuiCol_SliderGrab] = accent;
            c[ImGuiCol_SliderGrabActive] = accent_hov;

            c[ImGuiCol_Button] = bg_control;
            c[ImGuiCol_ButtonHovered] = bg_hover;
            c[ImGuiCol_ButtonActive] = bg_active;

            c[ImGuiCol_Header] = accent_sel;
            c[ImGuiCol_HeaderHovered] = accent_sel_hov;
            c[ImGuiCol_HeaderActive] = rgba(59, 130, 246, 0.42f);

            c[ImGuiCol_Separator] = border;
            c[ImGuiCol_SeparatorHovered] = accent;
            c[ImGuiCol_SeparatorActive] = accent_hov;

            c[ImGuiCol_ResizeGrip] = rgba(255, 255, 255, 0.08f);
            c[ImGuiCol_ResizeGripHovered] = accent;
            c[ImGuiCol_ResizeGripActive] = accent_hov;

            c[ImGuiCol_Tab] = bg_deep;
            c[ImGuiCol_TabHovered] = bg_hover;
            c[ImGuiCol_TabSelected] = bg_panel;
            c[ImGuiCol_TabSelectedOverline] = accent;
            c[ImGuiCol_TabDimmed] = bg_deep;
            c[ImGuiCol_TabDimmedSelected] = bg_panel;
            c[ImGuiCol_TabDimmedSelectedOverline] = rgba(59, 130, 246, 0.4f);

            c[ImGuiCol_DockingPreview] = rgba(59, 130, 246, 0.35f);
            c[ImGuiCol_DockingEmptyBg] = bg_deep;

            c[ImGuiCol_PlotLines] = accent;
            c[ImGuiCol_PlotLinesHovered] = accent_hov;
            c[ImGuiCol_PlotHistogram] = accent;
            c[ImGuiCol_PlotHistogramHovered] = accent_hov;

            c[ImGuiCol_TableHeaderBg] = bg_deep;
            c[ImGuiCol_TableBorderStrong] = border;
            c[ImGuiCol_TableBorderLight] = border_soft;
            c[ImGuiCol_TableRowBg] = rgba(0, 0, 0, 0.0f);
            c[ImGuiCol_TableRowBgAlt] = rgba(255, 255, 255, 0.025f);

            c[ImGuiCol_TextLink] = accent_hov;
            c[ImGuiCol_TextSelectedBg] = accent_sel;
            c[ImGuiCol_DragDropTarget] = accent_hov;
            c[ImGuiCol_NavCursor] = accent;
            c[ImGuiCol_NavWindowingHighlight] = rgba(255, 255, 255, 0.7f);
            c[ImGuiCol_NavWindowingDimBg] = rgba(0, 0, 0, 0.35f);
            c[ImGuiCol_ModalWindowDimBg] = rgba(0, 0, 0, 0.55f);

            g_palette = palette{
                true,
                accent,
                accent_hov,
                accent_act,
                rgba(255, 255, 255),
                text_pri,
                text_mut,
                bg_panel,
                bg_deep,
                border,
                rgba(220, 76, 76, 0.85f),
            };
        } else {
            // Crisp native light palette (inspired by macOS Sequoia / Windows 11 Light)
            ImVec4 const bg_deep = rgba(235, 237, 242);     // #EBEDF2 - recessed / dock bg
            ImVec4 const bg_panel = rgba(245, 246, 248);    // #F5F6F8 - window / sidebar surface
            ImVec4 const bg_popup = rgba(255, 255, 255);    // #FFFFFF - popups / menus
            ImVec4 const bg_control = rgba(255, 255, 255);  // #FFFFFF - inputs / buttons
            ImVec4 const bg_hover = rgba(232, 235, 242);    // #E8EBF2 - hovered control
            ImVec4 const bg_active = rgba(218, 223, 233);   // #DADFE9 - pressed control
            ImVec4 const border = rgba(0, 0, 0, 0.12f);
            ImVec4 const border_soft = rgba(0, 0, 0, 0.06f);

            ImVec4 const text_pri = rgba(24, 27, 34);       // #181B22
            ImVec4 const text_mut = rgba(100, 108, 122);    // #646C7A

            ImVec4 const accent = rgba(37, 99, 235);        // #2563EB
            ImVec4 const accent_hov = rgba(29, 78, 216);    // #1D4ED8
            ImVec4 const accent_act = rgba(30, 64, 175);    // #1E40AF
            ImVec4 const accent_sel = rgba(37, 99, 235, 0.16f);
            ImVec4 const accent_sel_hov = rgba(37, 99, 235, 0.24f);

            c[ImGuiCol_Text] = text_pri;
            c[ImGuiCol_TextDisabled] = text_mut;
            c[ImGuiCol_WindowBg] = bg_panel;
            c[ImGuiCol_ChildBg] = rgba(0, 0, 0, 0.0f);
            c[ImGuiCol_PopupBg] = bg_popup;
            c[ImGuiCol_Border] = border;
            c[ImGuiCol_BorderShadow] = rgba(0, 0, 0, 0.0f);

            c[ImGuiCol_FrameBg] = bg_control;
            c[ImGuiCol_FrameBgHovered] = bg_hover;
            c[ImGuiCol_FrameBgActive] = bg_active;

            c[ImGuiCol_TitleBg] = bg_deep;
            c[ImGuiCol_TitleBgActive] = bg_deep;
            c[ImGuiCol_TitleBgCollapsed] = bg_deep;
            c[ImGuiCol_MenuBarBg] = bg_panel;

            c[ImGuiCol_ScrollbarBg] = rgba(0, 0, 0, 0.0f);
            c[ImGuiCol_ScrollbarGrab] = rgba(0, 0, 0, 0.18f);
            c[ImGuiCol_ScrollbarGrabHovered] = rgba(0, 0, 0, 0.30f);
            c[ImGuiCol_ScrollbarGrabActive] = rgba(0, 0, 0, 0.42f);

            c[ImGuiCol_CheckMark] = accent;
            c[ImGuiCol_SliderGrab] = accent;
            c[ImGuiCol_SliderGrabActive] = accent_hov;

            c[ImGuiCol_Button] = bg_control;
            c[ImGuiCol_ButtonHovered] = bg_hover;
            c[ImGuiCol_ButtonActive] = bg_active;

            c[ImGuiCol_Header] = accent_sel;
            c[ImGuiCol_HeaderHovered] = accent_sel_hov;
            c[ImGuiCol_HeaderActive] = rgba(37, 99, 235, 0.30f);

            c[ImGuiCol_Separator] = border;
            c[ImGuiCol_SeparatorHovered] = accent;
            c[ImGuiCol_SeparatorActive] = accent_hov;

            c[ImGuiCol_ResizeGrip] = rgba(0, 0, 0, 0.10f);
            c[ImGuiCol_ResizeGripHovered] = accent;
            c[ImGuiCol_ResizeGripActive] = accent_hov;

            c[ImGuiCol_Tab] = bg_deep;
            c[ImGuiCol_TabHovered] = bg_hover;
            c[ImGuiCol_TabSelected] = bg_panel;
            c[ImGuiCol_TabSelectedOverline] = accent;
            c[ImGuiCol_TabDimmed] = bg_deep;
            c[ImGuiCol_TabDimmedSelected] = bg_panel;
            c[ImGuiCol_TabDimmedSelectedOverline] = rgba(37, 99, 235, 0.4f);

            c[ImGuiCol_DockingPreview] = rgba(37, 99, 235, 0.25f);
            c[ImGuiCol_DockingEmptyBg] = bg_deep;

            c[ImGuiCol_PlotLines] = accent;
            c[ImGuiCol_PlotLinesHovered] = accent_hov;
            c[ImGuiCol_PlotHistogram] = accent;
            c[ImGuiCol_PlotHistogramHovered] = accent_hov;

            c[ImGuiCol_TableHeaderBg] = bg_deep;
            c[ImGuiCol_TableBorderStrong] = border;
            c[ImGuiCol_TableBorderLight] = border_soft;
            c[ImGuiCol_TableRowBg] = rgba(0, 0, 0, 0.0f);
            c[ImGuiCol_TableRowBgAlt] = rgba(0, 0, 0, 0.025f);

            c[ImGuiCol_TextLink] = accent;
            c[ImGuiCol_TextSelectedBg] = accent_sel;
            c[ImGuiCol_DragDropTarget] = accent;
            c[ImGuiCol_NavCursor] = accent;
            c[ImGuiCol_NavWindowingHighlight] = rgba(0, 0, 0, 0.5f);
            c[ImGuiCol_NavWindowingDimBg] = rgba(0, 0, 0, 0.25f);
            c[ImGuiCol_ModalWindowDimBg] = rgba(0, 0, 0, 0.35f);

            g_palette = palette{
                false,
                accent,
                accent_hov,
                accent_act,
                rgba(255, 255, 255),
                text_pri,
                text_mut,
                bg_panel,
                bg_deep,
                border,
                rgba(210, 56, 56, 0.90f),
            };
        }
    }

    //////////////////////////////////////////////////////////////////////

    palette const &current_palette()
    {
        return g_palette;
    }

}    // namespace ui_theme
