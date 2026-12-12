#pragma once

#include <cstddef>
#include <format>
#include <span>
#include <string>
#include <string_view>

namespace i18n
{
    struct locale_info
    {
        char const *code;           // Canonical BCP-47 tag: "en", "fr", "de", "es", "nl", "ru", "zh-CN", "ja", "ko"
        char const *native_name;    // Display name in its own script: "English", "Français", "日本語", ...
    };

    // Ordered list of all embedded locales (index 0 is always "en").
    std::span<locale_info const> supported_locales();

    // Resolve a setting ("system", "", or a BCP-47 tag) to a canonical supported locale code.
    std::string resolve_locale(std::string_view language_setting);

    // Load the English fallback catalog and activate the resolved locale.
    void init(std::string_view language_setting);

    // Switch active locale at runtime. Returns true if the resolved locale changed.
    bool set_locale(std::string_view language_setting);

    // Currently active resolved locale code (e.g. "en", "ja", "zh-CN").
    std::string_view current_locale();

    // Look up a translated string by dot-separated key.
    // Returns a pointer valid until the next set_locale() call (falls back to English, then key).
    char const *tr(std::string_view key);

    // Look up a translated string and format positional placeholders ({0}, {1}, ...).
    // Falls back to English or raw template on format error.
    template <typename... Args>
    std::string tr_fmt(std::string_view key, Args const &...args)
    {
        char const *tmpl = tr(key);
        try {
            return std::vformat(tmpl, std::make_format_args(args...));
        } catch(std::format_error const &) {
            return std::string(tmpl);
        }
    }

    // Pluralized lookup: selects "<base_key>.one" / "<base_key>.few" / "<base_key>.other"
    // according to the active locale's CLDR plural rules and formats `count` as {0}.
    std::string tr_plural(std::string_view base_key, size_t count);

    // Helper for ImGui labels that need a stable ID independent of translation: "<tr(key)>###<stable_id>".
    std::string tr_id(std::string_view key, std::string_view stable_id);

    // Helper for icon + translated text: "<icon> <tr(key)>".
    std::string tr_icon(char const *icon, std::string_view key);

    // Helper for icon + translated text + stable ImGui ID: "<icon> <tr(key)>###<stable_id>".
    std::string tr_icon_id(char const *icon, std::string_view key, std::string_view stable_id);

    // Register translated ImGui built-in strings (called automatically by init/set_locale when an ImGui context exists).
    void apply_imgui_localization();
}    // namespace i18n
