#pragma once

#include <string_view>

namespace ui_fonts
{
    // Load (or reload) ImGui's font atlas using system UI fonts ordered for the
    // given BCP-47 locale tag (e.g. "en", "ru", "zh-CN", "ja", "ko") plus the
    // embedded Material Symbols icon subset.
    // Must only be called outside ImGui::NewFrame() / ImGui::Render().
    void load_fonts(std::string_view locale_tag, bool dark_mode);
}    // namespace ui_fonts
