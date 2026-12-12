#include "i18n.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <functional>
#include <unordered_map>

#include <SDL3/SDL.h>
#include <cmrc/cmrc.hpp>
#include <nlohmann/json.hpp>

#include "imgui.h"
#include "imgui_internal.h"
#include "gerber_log.h"

CMRC_DECLARE(my_assets);

LOG_CONTEXT("i18n", info);

namespace i18n
{
    namespace
    {
        struct string_view_hash
        {
            using is_transparent = void;

            size_t operator()(std::string_view sv) const noexcept
            {
                return std::hash<std::string_view>{}(sv);
            }
            size_t operator()(std::string const &s) const noexcept
            {
                return std::hash<std::string_view>{}(s);
            }
            size_t operator()(char const *s) const noexcept
            {
                return std::hash<std::string_view>{}(s);
            }
        };

        using catalog_map = std::unordered_map<std::string, std::string, string_view_hash, std::equal_to<>>;

        constexpr std::array<locale_info, 9> k_locales = { {
            { "en", "English" },
            { "fr", "Fran\xc3\xa7" "ais" },
            { "de", "Deutsch" },
            { "es", "Espa\xc3\xb1" "ol" },
            { "nl", "Nederlands" },
            { "ru", "\xd0\xa0\xd1\x83\xd1\x81\xd1\x81\xd0\xba\xd0\xb8\xd0\xb9" },
            { "zh-CN", "\xe7\xae\x80\xe4\xbd\x93\xe4\xb8\xad\xe6\x96\x87" },
            { "ja", "\xe6\x97\xa5\xe6\x9c\xac\xe8\xaa\x9e" },
            { "ko", "\xed\x95\x9c\xea\xb5\xad\xec\x96\xb4" },
        } };

        catalog_map g_english;
        catalog_map g_active;
        std::string g_current_locale = "en";
        bool g_initialized = false;

        std::string to_lower_ascii(std::string_view sv)
        {
            std::string out(sv);
            for(char &c : out) {
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            }
            return out;
        }

        char const *match_supported_tag(std::string_view raw_tag)
        {
            if(raw_tag.empty()) {
                return nullptr;
            }
            std::string norm = to_lower_ascii(raw_tag);
            std::replace(norm.begin(), norm.end(), '_', '-');

            // Exact match (case-insensitive)
            for(auto const &loc : k_locales) {
                if(to_lower_ascii(loc.code) == norm) {
                    return loc.code;
                }
            }

            // Extract primary language subtag (before first '-')
            std::string_view base = norm;
            if(auto dash = base.find('-'); dash != std::string_view::npos) {
                base = base.substr(0, dash);
            }

            // Chinese variants -> zh-CN (only Simplified Chinese is shipped)
            if(base == "zh") {
                return "zh-CN";
            }

            for(auto const &loc : k_locales) {
                if(to_lower_ascii(loc.code) == base) {
                    return loc.code;
                }
            }
            return nullptr;
        }

        bool load_embedded_json(std::string_view locale_code, catalog_map &dst)
        {
            auto fs = cmrc::my_assets::get_filesystem();
            std::string path = std::format("i18n/{}.json", locale_code);
            if(!fs.exists(path)) {
                LOG_WARNING("Embedded localization catalog not found: {}", path);
                return false;
            }
            try {
                auto f = fs.open(path);
                nlohmann::json j = nlohmann::json::parse(f.begin(), f.end());
                if(!j.is_object()) {
                    LOG_WARNING("Localization catalog {} is not a JSON object", path);
                    return false;
                }
                for(auto const &[k, v] : j.items()) {
                    if(k.starts_with("_")) {
                        continue;
                    }
                    if(v.is_string()) {
                        dst[k] = v.get<std::string>();
                    }
                }
                return true;
            } catch(std::exception const &e) {
                LOG_WARNING("Failed to parse localization catalog {}: {}", path, e.what());
                return false;
            }
        }

        char const *plural_category(std::string_view locale, size_t n)
        {
            if(locale == "zh-CN" || locale == "ja" || locale == "ko") {
                return "other";
            }
            if(locale == "ru") {
                size_t mod10 = n % 10;
                size_t mod100 = n % 100;
                if(mod10 == 1 && mod100 != 11) {
                    return "one";
                }
                if(mod10 >= 2 && mod10 <= 4 && (mod100 < 12 || mod100 > 14)) {
                    return "few";
                }
                return "other";
            }
            if(locale == "fr") {
                return (n == 0 || n == 1) ? "one" : "other";
            }
            // en, de, es, nl
            return (n == 1) ? "one" : "other";
        }
    }    // namespace

    //////////////////////////////////////////////////////////////////////

    std::span<locale_info const> supported_locales()
    {
        return k_locales;
    }

    //////////////////////////////////////////////////////////////////////

    std::string resolve_locale(std::string_view language_setting)
    {
        if(!language_setting.empty() && to_lower_ascii(language_setting) != "system") {
            if(char const *matched = match_supported_tag(language_setting)) {
                return matched;
            }
            return "en";
        }

        int count = 0;
        SDL_Locale **locales = SDL_GetPreferredLocales(&count);
        if(locales != nullptr) {
            std::string chosen;
            for(int i = 0; i < count && locales[i] != nullptr; ++i) {
                if(locales[i]->language == nullptr) {
                    continue;
                }
                std::string tag = locales[i]->language;
                if(locales[i]->country != nullptr && locales[i]->country[0] != '\0') {
                    tag.push_back('-');
                    tag.append(locales[i]->country);
                }
                if(char const *matched = match_supported_tag(tag)) {
                    chosen = matched;
                    break;
                }
            }
            SDL_free(locales);
            if(!chosen.empty()) {
                return chosen;
            }
        }
        return "en";
    }

    //////////////////////////////////////////////////////////////////////

    void init(std::string_view language_setting)
    {
        g_english.clear();
        load_embedded_json("en", g_english);
        g_initialized = true;
        g_current_locale.clear();
        set_locale(language_setting);
    }

    //////////////////////////////////////////////////////////////////////

    bool set_locale(std::string_view language_setting)
    {
        if(!g_initialized) {
            g_english.clear();
            load_embedded_json("en", g_english);
            g_initialized = true;
        }

        std::string resolved = resolve_locale(language_setting);
        if(resolved == g_current_locale && !g_active.empty()) {
            return false;
        }

        // Start from English so missing keys always fall back cleanly with a single lookup
        g_active = g_english;
        if(resolved != "en") {
            load_embedded_json(resolved, g_active);
        }
        g_current_locale = std::move(resolved);
        LOG_INFO("Active locale: {}", g_current_locale);

        apply_imgui_localization();
        return true;
    }

    //////////////////////////////////////////////////////////////////////

    std::string_view current_locale()
    {
        return g_current_locale;
    }

    //////////////////////////////////////////////////////////////////////

    char const *tr(std::string_view key)
    {
        auto it = g_active.find(key);
        if(it != g_active.end()) {
            return it->second.c_str();
        }
        auto en_it = g_english.find(key);
        if(en_it != g_english.end()) {
            return en_it->second.c_str();
        }
        return key.data();
    }

    //////////////////////////////////////////////////////////////////////

    std::string tr_plural(std::string_view base_key, size_t count)
    {
        char const *cat = plural_category(g_current_locale, count);
        std::string specific_key = std::format("{}.{}", base_key, cat);
        auto it = g_active.find(specific_key);
        if(it == g_active.end()) {
            specific_key = std::format("{}.other", base_key);
            it = g_active.find(specific_key);
        }
        std::string_view tmpl = (it != g_active.end()) ? std::string_view(it->second) : base_key;
        try {
            return std::vformat(tmpl, std::make_format_args(count));
        } catch(std::format_error const &) {
            return std::string(tmpl);
        }
    }

    //////////////////////////////////////////////////////////////////////

    std::string tr_id(std::string_view key, std::string_view stable_id)
    {
        return std::format("{}###{}", tr(key), stable_id);
    }

    //////////////////////////////////////////////////////////////////////

    std::string tr_icon(char const *icon, std::string_view key)
    {
        return std::format("{} {}", icon, tr(key));
    }

    //////////////////////////////////////////////////////////////////////

    std::string tr_icon_id(char const *icon, std::string_view key, std::string_view stable_id)
    {
        return std::format("{} {}###{}", icon, tr(key), stable_id);
    }

    //////////////////////////////////////////////////////////////////////

    void apply_imgui_localization()
    {
        if(ImGui::GetCurrentContext() == nullptr) {
            return;
        }
        ImGuiLocEntry const entries[] = {
            { ImGuiLocKey_TableSizeOne, tr("imgui.table_size_one") },
            { ImGuiLocKey_TableSizeAllFit, tr("imgui.table_size_all_fit") },
            { ImGuiLocKey_TableSizeAllDefault, tr("imgui.table_size_all_default") },
            { ImGuiLocKey_TableResetOrder, tr("imgui.table_reset_order") },
            { ImGuiLocKey_DockingHideTabBar, tr("imgui.docking_hide_tab_bar") },
            { ImGuiLocKey_CopyLink, tr("imgui.copy_link") },
        };
        ImGui::LocalizeRegisterEntries(entries, static_cast<int>(std::size(entries)));
    }

}    // namespace i18n
