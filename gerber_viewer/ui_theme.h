#pragma once

#include <SDL3/SDL.h>
#include "imgui.h"
#include "settings.h"

namespace ui_theme
{
    struct palette
    {
        bool is_dark{ true };
        ImVec4 accent;
        ImVec4 accent_hover;
        ImVec4 accent_active;
        ImVec4 accent_text;
        ImVec4 text_primary;
        ImVec4 text_muted;
        ImVec4 surface_bg;
        ImVec4 surface_elevated;
        ImVec4 border_subtle;
        ImVec4 danger_hover;
    };

    // Resolve settings::theme_system / theme_dark / theme_light into whether dark mode is active
    bool resolve_is_dark(int theme_setting);

    // Apply cohesive ImGui styling & colors for dark or light mode at the given UI scale
    void apply_imgui_theme(bool dark, float ui_scale = 1.0f);

    // Get semantic palette matching the currently applied theme
    palette const &current_palette();

}    // namespace ui_theme
