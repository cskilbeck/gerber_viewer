#ifdef __APPLE__

#include <CoreText/CoreText.h>
#include <Foundation/Foundation.h>

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace ui_fonts
{
    struct font_entry
    {
        std::string path;
        int font_no{ 0 };
        float size_scale{ 1.0f };
    };

    namespace
    {
        bool file_exists(std::string const &p)
        {
            if(p.empty()) {
                return false;
            }
            std::error_code ec;
            return std::filesystem::is_regular_file(std::filesystem::path(reinterpret_cast<char8_t const *>(p.c_str())), ec);
        }

        void append_unique(std::vector<font_entry> &dst, font_entry const &e)
        {
            if(!file_exists(e.path)) {
                return;
            }
            for(auto const &existing : dst) {
                if(existing.path == e.path && existing.font_no == e.font_no) {
                    return;
                }
            }
            dst.push_back(e);
        }

        std::string font_file_path_from_ctfont(CTFontRef font)
        {
            if(!font) {
                return {};
            }
            std::string result;
            CFURLRef url = static_cast<CFURLRef>(CTFontCopyAttribute(font, kCTFontURLAttribute));
            if(url) {
                NSString *ns_path = [(__bridge NSURL *)url path];
                if(ns_path) {
                    result = [ns_path UTF8String];
                }
                CFRelease(url);
            }
            return result;
        }

        std::string resolve_ctfont_by_name(char const *ps_name)
        {
            @autoreleasepool {
                CFStringRef name = CFStringCreateWithCString(kCFAllocatorDefault, ps_name, kCFStringEncodingUTF8);
                if(!name) {
                    return {};
                }
                CTFontRef font = CTFontCreateWithName(name, 16.0, nullptr);
                CFRelease(name);
                if(!font) {
                    return {};
                }
                std::string p = font_file_path_from_ctfont(font);
                CFRelease(font);
                return p;
            }
        }

        std::string resolve_ctfont_for_sample(char const *utf8_sample)
        {
            @autoreleasepool {
                CTFontRef base = CTFontCreateUIFontForLanguage(kCTFontUIFontSystem, 16.0, nullptr);
                if(!base) {
                    return {};
                }
                CFStringRef sample = CFStringCreateWithCString(kCFAllocatorDefault, utf8_sample, kCFStringEncodingUTF8);
                std::string path;
                if(sample) {
                    CTFontRef fallback = CTFontCreateForString(base, sample, CFRangeMake(0, CFStringGetLength(sample)));
                    if(fallback) {
                        path = font_file_path_from_ctfont(fallback);
                        CFRelease(fallback);
                    }
                    CFRelease(sample);
                }
                CFRelease(base);
                return path;
            }
        }
    }    // namespace

    void collect_macos_fonts(std::string_view locale_tag, std::vector<font_entry> &primary, std::vector<font_entry> &fallbacks)
    {
        @autoreleasepool {
            // Primary system UI font
            CTFontRef sys_font = CTFontCreateUIFontForLanguage(kCTFontUIFontSystem, 16.0, nullptr);
            if(sys_font) {
                append_unique(primary, { font_file_path_from_ctfont(sys_font), 0, 1.0f });
                CFRelease(sys_font);
            }
            append_unique(primary, { "/System/Library/Fonts/SFNS.ttf", 0, 1.0f });
            append_unique(primary, { "/System/Library/Fonts/HelveticaNeue.ttc", 0, 1.0f });
            append_unique(primary, { "/System/Library/Fonts/Helvetica.ttc", 0, 1.0f });

            auto add_sc = [&] {
                append_unique(fallbacks, { resolve_ctfont_by_name("PingFangSC-Regular"), 0, 1.0f });
                append_unique(fallbacks, { resolve_ctfont_for_sample("\xe7\xae\x80\xe4\xbd\x93\xe4\xb8\xad\xe6\x96\x87"), 0, 1.0f });
                append_unique(fallbacks, { "/System/Library/Fonts/PingFang.ttc", 0, 1.0f });
                append_unique(fallbacks, { "/System/Library/Fonts/Hiragino Sans GB.ttc", 0, 1.0f });
            };
            auto add_jp = [&] {
                append_unique(fallbacks, { resolve_ctfont_by_name("HiraginoSans-W3"), 0, 1.0f });
                append_unique(fallbacks, { resolve_ctfont_for_sample("\xe6\x97\xa5\xe6\x9c\xac\xe8\xaa\x9e"), 0, 1.0f });
                append_unique(fallbacks, { "/System/Library/Fonts/\xe3\x83\x92\xe3\x83\xa9\xe3\x82\xae\xe3\x83\x8e\xe8\xa7\x92\xe3\x82\xb4\xe3\x82\xb7\xe3\x83\x83\xe3\x82\xaf W3.ttc", 0, 1.0f });
            };
            auto add_kr = [&] {
                append_unique(fallbacks, { resolve_ctfont_by_name("AppleSDGothicNeo-Regular"), 0, 1.0f });
                append_unique(fallbacks, { resolve_ctfont_for_sample("\xed\x95\x9c\xea\xb5\xad\xec\x96\xb4"), 0, 1.0f });
                append_unique(fallbacks, { "/System/Library/Fonts/AppleSDGothicNeo.ttc", 0, 1.0f });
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
    }

}    // namespace ui_fonts

#endif
