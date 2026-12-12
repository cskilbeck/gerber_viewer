#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <nlohmann/json.hpp>

namespace
{
    int g_failures = 0;

    void check(bool cond, std::string const &msg)
    {
        if(!cond) {
            std::cerr << "FAIL: " << msg << "\n";
            ++g_failures;
        }
    }

    // Extract placeholder specs like {0}, {0:.4f}, {1}, {2:.1f} as ordered map index -> spec
    struct placeholder_set
    {
        std::set<int> indices;
        bool valid{ true };
    };

    placeholder_set parse_placeholders(std::string_view s)
    {
        placeholder_set out{};
        for(size_t i = 0; i < s.size(); ++i) {
            if(s[i] == '{') {
                if(i + 1 < s.size() && s[i + 1] == '{') {
                    ++i;
                    continue;
                }
                size_t end = s.find('}', i + 1);
                if(end == std::string_view::npos) {
                    out.valid = false;
                    return out;
                }
                std::string_view inner = s.substr(i + 1, end - i - 1);
                size_t colon = inner.find(':');
                std::string_view idx_str = (colon == std::string_view::npos) ? inner : inner.substr(0, colon);
                if(idx_str.empty()) {
                    out.valid = false;
                    return out;
                }
                int idx = 0;
                for(char c : idx_str) {
                    if(c < '0' || c > '9') {
                        out.valid = false;
                        return out;
                    }
                    idx = idx * 10 + (c - '0');
                }
                out.indices.insert(idx);
                i = end;
            } else if(s[i] == '}') {
                if(i + 1 < s.size() && s[i + 1] == '}') {
                    ++i;
                    continue;
                }
                out.valid = false;
                return out;
            }
        }
        return out;
    }

    std::string extract_imgui_id_suffix(std::string_view s)
    {
        auto pos = s.find("###");
        if(pos == std::string_view::npos) {
            return {};
        }
        return std::string(s.substr(pos));
    }

    bool load_catalog(std::filesystem::path const &path,
                      std::unordered_map<std::string, std::string> &entries,
                      std::string &meta_locale,
                      std::string &meta_name)
    {
        std::ifstream f(path, std::ios::binary);
        if(!f) {
            return false;
        }
        nlohmann::json j = nlohmann::json::parse(f);
        if(!j.is_object()) {
            return false;
        }
        if(j.contains("_meta") && j["_meta"].is_object()) {
            auto const &m = j["_meta"];
            if(m.contains("locale") && m["locale"].is_string()) {
                meta_locale = m["locale"].get<std::string>();
            }
            if(m.contains("native_name") && m["native_name"].is_string()) {
                meta_name = m["native_name"].get<std::string>();
            }
        }
        for(auto const &[k, v] : j.items()) {
            if(k.starts_with("_")) {
                continue;
            }
            check(v.is_string(), path.filename().string() + ": key '" + k + "' is not a string");
            if(v.is_string()) {
                entries[k] = v.get<std::string>();
            }
        }
        return true;
    }
}    // namespace

int main(int argc, char **argv)
{
    if(argc < 2) {
        std::cerr << "Usage: i18n_tests <path-to-assets/i18n>\n";
        return 1;
    }

    std::filesystem::path const i18n_dir(argv[1]);
    std::vector<std::string> const locales = { "en", "fr", "de", "es", "nl", "ru", "zh-CN", "ja", "ko" };

    std::unordered_map<std::string, std::string> en_entries;
    std::string en_locale, en_name;
    check(load_catalog(i18n_dir / "en.json", en_entries, en_locale, en_name), "Failed to load en.json");
    check(en_locale == "en" && !en_name.empty(), "en.json _meta invalid");
    check(!en_entries.empty(), "en.json is empty");

    for(auto const &code : locales) {
        std::filesystem::path p = i18n_dir / (code + ".json");
        std::unordered_map<std::string, std::string> entries;
        std::string meta_locale, meta_name;
        bool ok = load_catalog(p, entries, meta_locale, meta_name);
        check(ok, "Failed to load " + p.string());
        if(!ok) {
            continue;
        }

        check(meta_locale == code, code + ": _meta.locale mismatch ('" + meta_locale + "')");
        check(!meta_name.empty(), code + ": _meta.native_name missing");

        // 1. Every key in en.json must exist and be non-empty, with matching placeholders & ImGui ### IDs
        for(auto const &[key, en_val] : en_entries) {
            auto it = entries.find(key);
            if(it == entries.end()) {
                check(false, code + ": missing key '" + key + "'");
                continue;
            }
            std::string const &val = it->second;
            check(!val.empty(), code + ": empty translation for key '" + key + "'");

            auto en_ph = parse_placeholders(en_val);
            auto tr_ph = parse_placeholders(val);
            check(en_ph.valid, "en: invalid format placeholders in '" + key + "'");
            check(tr_ph.valid, code + ": invalid format placeholders in '" + key + "': " + val);
            check(en_ph.indices == tr_ph.indices, code + ": placeholder index mismatch for '" + key + "'");

            std::string en_id = extract_imgui_id_suffix(en_val);
            std::string tr_id = extract_imgui_id_suffix(val);
            check(en_id == tr_id, code + ": ImGui ### ID suffix mismatch for '" + key + "'");
        }

        // 2. No unexpected orphan keys (allow locale-specific plural keys like *.few when *.other exists in en.json)
        for(auto const &[key, val] : entries) {
            if(en_entries.contains(key)) {
                continue;
            }
            bool is_plural_variant = false;
            if(key.ends_with(".few")) {
                std::string companion = key.substr(0, key.size() - 4) + ".other";
                if(en_entries.contains(companion)) {
                    is_plural_variant = true;
                    auto en_ph = parse_placeholders(en_entries.at(companion));
                    auto tr_ph = parse_placeholders(val);
                    check(tr_ph.valid && tr_ph.indices == en_ph.indices, code + ": placeholder mismatch in plural key '" + key + "'");
                }
            }
            check(is_plural_variant, code + ": unknown/orphan key '" + key + "'");
        }

        // 3. Smoke-test std::vformat on representative formatted keys
        auto check_fmt = [&](std::string const &key, auto &&...args) {
            auto it = entries.find(key);
            if(it == entries.end()) {
                return;
            }
            try {
                std::string formatted = std::vformat(it->second, std::make_format_args(args...));
                check(!formatted.empty(), code + ": formatted output empty for '" + key + "'");
            } catch(std::format_error const &e) {
                check(false, code + ": std::vformat failed for '" + key + "': " + e.what());
            }
        };

        std::string app = "Gerber Viewer";
        std::string units = "mm";
        std::string macro = "THERMAL";
        int i1 = 42, i2 = 120;
        size_t sz1 = 3, sz2 = 12;
        double d1 = 12.3456, d2 = 90.0, d3 = 180.0;

        check_fmt("macos.about", app);
        check_fmt("macos.hide", app);
        check_fmt("macos.quit", app);
        check_fmt("layers.count.one", sz1);
        check_fmt("layers.count.other", sz1);
        if(entries.contains("layers.count.few")) {
            check_fmt("layers.count.few", sz1);
        }
        check_fmt("info.dist", d1, units);
        check_fmt("info.entity.id_with_line", i1, i2);
        check_fmt("info.entity.angles_fmt", d1, d2, d3);
        check_fmt("info.entity.type.region", sz1, sz2);
        check_fmt("info.aperture.macro", i1, macro);
        check_fmt("info.aperture.circle_diameter", d1, units);
        check_fmt("info.aperture.rect_size", d1, d2, units);
        check_fmt("info.aperture.oval_size", d1, d2, units);
        check_fmt("info.aperture.invalid", i1);
        check_fmt("prefs.msaa_fmt", i1);
        check_fmt("job_pool.status", sz1, sz2);
    }

    if(g_failures == 0) {
        std::cout << "All i18n catalog checks passed (" << locales.size() << " locales, " << en_entries.size() << " keys).\n";
        return 0;
    }
    std::cerr << g_failures << " i18n catalog check(s) failed.\n";
    return 1;
}
