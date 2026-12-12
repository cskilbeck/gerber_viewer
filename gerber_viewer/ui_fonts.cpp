#include "ui_fonts.h"

#include <algorithm>
#include <filesystem>
#include <string>
#include <vector>

#include <cmrc/cmrc.hpp>
#include "imgui.h"
#include "imgui_freetype.h"
#include "gerber_log.h"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shlobj.h>
#elif !defined(__APPLE__)
#include <dlfcn.h>
#endif

CMRC_DECLARE(my_assets);

LOG_CONTEXT("ui_fonts", info);

namespace ui_fonts
{
    struct font_entry
    {
        std::string path;
        int font_no{ 0 };
        float size_scale{ 1.0f };
    };

#if defined(__APPLE__)
    // Implemented in ui_fonts_macos.mm using CoreText + static fallbacks
    void collect_macos_fonts(std::string_view locale_tag, std::vector<font_entry> &primary, std::vector<font_entry> &fallbacks);
#endif

    namespace
    {
        bool file_exists_utf8(std::string const &utf8_path)
        {
            if(utf8_path.empty()) {
                return false;
            }
            std::error_code ec;
            auto p = std::filesystem::path(reinterpret_cast<char8_t const *>(utf8_path.c_str()));
            return std::filesystem::is_regular_file(p, ec);
        }

        void append_unique(std::vector<font_entry> &dst, font_entry const &e)
        {
            if(!file_exists_utf8(e.path)) {
                return;
            }
            for(auto const &existing : dst) {
                if(existing.path == e.path && existing.font_no == e.font_no) {
                    return;
                }
            }
            dst.push_back(e);
        }

#if defined(_WIN32)
        std::string get_windows_fonts_dir()
        {
            PWSTR wide_path = nullptr;
            std::string result;
            if(SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Fonts, 0, nullptr, &wide_path)) && wide_path != nullptr) {
                int len = WideCharToMultiByte(CP_UTF8, 0, wide_path, -1, nullptr, 0, nullptr, nullptr);
                if(len > 1) {
                    result.resize(static_cast<size_t>(len - 1));
                    WideCharToMultiByte(CP_UTF8, 0, wide_path, -1, result.data(), len, nullptr, nullptr);
                }
                CoTaskMemFree(wide_path);
            }
            if(result.empty()) {
                result = "C:\\Windows\\Fonts";
            }
            return result;
        }

        void collect_platform_fonts(std::string_view locale_tag, std::vector<font_entry> &primary, std::vector<font_entry> &fallbacks)
        {
            std::string const dir = get_windows_fonts_dir() + "\\";

            // Primary UI font (Latin, Greek, Cyrillic, Vietnamese, European diacritics)
            append_unique(primary, { dir + "segoeui.ttf", 0, 1.0f });
            append_unique(primary, { dir + "arial.ttf", 0, 1.0f });

            // Locale-prioritized CJK fallback fonts (UI faces inside TTC collections)
            // Ordering ensures Han Unification picks authentic glyphs for the active CJK locale,
            // while still allowing native language names & CJK filenames in any locale.
            font_entry const sc_candidates[] = { { dir + "msyh.ttc", 1, 1.0f }, { dir + "msyh.ttc", 0, 1.0f }, { dir + "simsun.ttc", 0, 1.0f } };
            font_entry const jp_candidates[] = { { dir + "YuGothM.ttc", 1, 1.0f }, { dir + "YuGothR.ttc", 1, 1.0f }, { dir + "meiryo.ttc", 0, 1.0f } };
            font_entry const kr_candidates[] = { { dir + "malgun.ttf", 0, 1.0f } };

            auto add_first_existing = [&](auto const &candidates) {
                for(auto const &c : candidates) {
                    if(file_exists_utf8(c.path)) {
                        append_unique(fallbacks, c);
                        return;
                    }
                }
            };

            if(locale_tag.starts_with("ja")) {
                add_first_existing(jp_candidates);
                add_first_existing(sc_candidates);
                add_first_existing(kr_candidates);
            } else if(locale_tag.starts_with("ko")) {
                add_first_existing(kr_candidates);
                add_first_existing(sc_candidates);
                add_first_existing(jp_candidates);
            } else {
                // zh-CN and Latin/Cyrillic locales: SC -> JP -> KR
                add_first_existing(sc_candidates);
                add_first_existing(jp_candidates);
                add_first_existing(kr_candidates);
            }
        }
#elif defined(__APPLE__)
        void collect_platform_fonts(std::string_view locale_tag, std::vector<font_entry> &primary, std::vector<font_entry> &fallbacks)
        {
            collect_macos_fonts(locale_tag, primary, fallbacks);
        }
#else
        // Dynamically query libfontconfig if installed on the system (zero link-time dependency)
        bool query_fontconfig(char const *pattern_str, font_entry &out)
        {
            struct fc_api
            {
                void *handle{ nullptr };
                void *(*FcNameParse)(unsigned char const *){ nullptr };
                int (*FcConfigSubstitute)(void *, void *, int){ nullptr };
                void (*FcDefaultSubstitute)(void *){ nullptr };
                void *(*FcFontMatch)(void *, void *, int *){ nullptr };
                int (*FcPatternGetString)(void const *, char const *, int, unsigned char **){ nullptr };
                int (*FcPatternGetInteger)(void const *, char const *, int, int *){ nullptr };
                void (*FcPatternDestroy)(void *){ nullptr };
                bool tried{ false };

                bool load()
                {
                    if(tried) {
                        return handle != nullptr;
                    }
                    tried = true;
                    handle = dlopen("libfontconfig.so.1", RTLD_LAZY);
                    if(!handle) {
                        handle = dlopen("libfontconfig.so", RTLD_LAZY);
                    }
                    if(!handle) {
                        return false;
                    }
                    auto load_sym = [&](auto &fn, char const *name) {
                        fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(dlsym(handle, name));
                        return fn != nullptr;
                    };
                    if(!load_sym(FcNameParse, "FcNameParse") || !load_sym(FcConfigSubstitute, "FcConfigSubstitute") ||
                       !load_sym(FcDefaultSubstitute, "FcDefaultSubstitute") || !load_sym(FcFontMatch, "FcFontMatch") ||
                       !load_sym(FcPatternGetString, "FcPatternGetString") || !load_sym(FcPatternGetInteger, "FcPatternGetInteger") ||
                       !load_sym(FcPatternDestroy, "FcPatternDestroy")) {
                        dlclose(handle);
                        handle = nullptr;
                        return false;
                    }
                    return true;
                }
            };

            static fc_api fc;
            if(!fc.load()) {
                return false;
            }

            void *pat = fc.FcNameParse(reinterpret_cast<unsigned char const *>(pattern_str));
            if(!pat) {
                return false;
            }
            fc.FcConfigSubstitute(nullptr, pat, 0 /* FcMatchPattern */);
            fc.FcDefaultSubstitute(pat);
            int result = 0;
            void *match = fc.FcFontMatch(nullptr, pat, &result);
            fc.FcPatternDestroy(pat);
            if(!match) {
                return false;
            }

            unsigned char *file = nullptr;
            int index = 0;
            bool ok = false;
            if(fc.FcPatternGetString(match, "file", 0, &file) == 0 && file != nullptr) {
                fc.FcPatternGetInteger(match, "index", 0, &index);
                out.path = reinterpret_cast<char const *>(file);
                out.font_no = index;
                out.size_scale = 1.0f;
                ok = file_exists_utf8(out.path);
            }
            fc.FcPatternDestroy(match);
            return ok;
        }

        void collect_platform_fonts(std::string_view locale_tag, std::vector<font_entry> &primary, std::vector<font_entry> &fallbacks)
        {
            font_entry fc_entry{};
            if(query_fontconfig("sans-serif", fc_entry)) {
                append_unique(primary, fc_entry);
            }

            // Static primary fallbacks across major Linux distros
            char const *const primary_paths[] = {
                "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf",
                "/usr/share/fonts/noto/NotoSans-Regular.ttf",
                "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
                "/usr/share/fonts/TTF/DejaVuSans.ttf",
                "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans.ttf",
                "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
                "/usr/share/fonts/liberation-sans/LiberationSans-Regular.ttf",
                "/usr/share/fonts/truetype/ubuntu/Ubuntu-R.ttf",
            };
            for(char const *p : primary_paths) {
                if(primary.empty() && file_exists_utf8(p)) {
                    append_unique(primary, { p, 0, 1.0f });
                }
            }

            auto try_cjk_lang = [&](char const *fc_pat, std::initializer_list<char const *> static_paths) {
                font_entry e{};
                if(query_fontconfig(fc_pat, e)) {
                    append_unique(fallbacks, e);
                    return;
                }
                for(char const *p : static_paths) {
                    if(file_exists_utf8(p)) {
                        append_unique(fallbacks, { p, 0, 1.0f });
                        return;
                    }
                }
            };

            auto add_sc = [&] {
                try_cjk_lang("sans-serif:lang=zh-cn", {
                    "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
                    "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc",
                    "/usr/share/fonts/google-noto-cjk/NotoSansCJK-Regular.ttc",
                    "/usr/share/fonts/truetype/wqy/wqy-zenhei.ttc",
                });
            };
            auto add_jp = [&] {
                try_cjk_lang("sans-serif:lang=ja", {
                    "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
                    "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc",
                    "/usr/share/fonts/google-noto-cjk/NotoSansCJK-Regular.ttc",
                    "/usr/share/fonts/opentype/ipafont-gothic/ipag.ttf",
                });
            };
            auto add_kr = [&] {
                try_cjk_lang("sans-serif:lang=ko", {
                    "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
                    "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc",
                    "/usr/share/fonts/google-noto-cjk/NotoSansCJK-Regular.ttc",
                    "/usr/share/fonts/truetype/nanum/NanumGothic.ttf",
                });
            };

            if(locale_tag.starts_with("ja")) {
                add_jp();
                add_sc();
                add_kr();
            } else if(locale_tag.starts_with("ko")) {
                add_kr();
                add_sc();
                add_jp();
            } else {
                add_sc();
                add_jp();
                add_kr();
            }
        }
#endif
    }    // namespace

    //////////////////////////////////////////////////////////////////////

    void load_fonts(std::string_view locale_tag, bool dark_mode)
    {
        ImGuiIO &io = ImGui::GetIO();
        io.Fonts->Clear();
        io.FontDefault = nullptr;

        std::vector<font_entry> primary;
        std::vector<font_entry> fallbacks;
        collect_platform_fonts(locale_tag, primary, fallbacks);

        float constexpr font_size = 16.0f;
        // Compensate for gamma-space alpha blending of linear FreeType coverage on dark backgrounds
        float const contrast_mult = dark_mode ? 1.2f : 1.0f;

        ImFont *base_font = nullptr;
        for(auto const &p : primary) {
            ImFontConfig cfg{};
            cfg.OversampleH = 1;
            cfg.OversampleV = 1;
            cfg.PixelSnapH = true;
            cfg.FontNo = p.font_no;
            cfg.FontLoaderFlags = 0;    // Normal TrueType bytecode hinting (crisp vertical + horizontal stems)
            cfg.RasterizerMultiply = contrast_mult;
            base_font = io.Fonts->AddFontFromFileTTF(p.path.c_str(), font_size * p.size_scale, &cfg);
            if(base_font != nullptr) {
                LOG_INFO("Loaded UI font: {} (face {})", p.path, p.font_no);
                break;
            }
        }

        if(base_font == nullptr) {
            LOG_WARNING("No system UI font found; falling back to ImGui default font");
            base_font = io.Fonts->AddFontDefault();
        }

        // Merge embedded Material Symbols icon subset (~3 KB)
        {
            auto fs = cmrc::my_assets::get_filesystem();
            auto matsym_file = fs.open("MaterialSymbolsSubset.ttf");
            float const icon_size = font_size * 1.15f;
            ImFontConfig icon_cfg{};
            icon_cfg.FontDataOwnedByAtlas = false;
            icon_cfg.MergeMode = true;
            icon_cfg.PixelSnapH = true;
            icon_cfg.OversampleH = 1;
            icon_cfg.OversampleV = 1;
            icon_cfg.GlyphMinAdvanceX = icon_size;
            icon_cfg.GlyphOffset.y = (icon_size - font_size) * 0.5f + 1.0f;
            icon_cfg.FontLoaderFlags = ImGuiFreeTypeLoaderFlags_LightHinting;
            icon_cfg.RasterizerMultiply = contrast_mult;
            io.Fonts->AddFontFromMemoryTTF(const_cast<void *>(static_cast<void const *>(matsym_file.begin())),
                                           static_cast<int>(matsym_file.size()),
                                           icon_size,
                                           &icon_cfg);
        }

        // Merge locale-ordered CJK/script fallbacks
        for(auto const &fb : fallbacks) {
            ImFontConfig cfg{};
            cfg.MergeMode = true;
            cfg.OversampleH = 1;
            cfg.OversampleV = 1;
            cfg.PixelSnapH = true;
            cfg.FontNo = fb.font_no;
            cfg.FontLoaderFlags = 0;
            cfg.RasterizerMultiply = contrast_mult;
            if(io.Fonts->AddFontFromFileTTF(fb.path.c_str(), font_size * fb.size_scale, &cfg) != nullptr) {
                LOG_INFO("Merged fallback font: {} (face {})", fb.path, fb.font_no);
            }
        }

        io.FontDefault = base_font;
    }

}    // namespace ui_fonts
