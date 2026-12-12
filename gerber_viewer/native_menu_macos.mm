#include "native_menu.h"

#ifdef __APPLE__

#import <Cocoa/Cocoa.h>

#include <cctype>
#include <deque>
#include <mutex>
#include <unordered_map>

#include "settings.h"

namespace ui_menu
{
    namespace
    {
        struct parsed_shortcut
        {
            NSString *key_equivalent{ @"" };
            NSEventModifierFlags mask{ 0 };
        };

        parsed_shortcut parse_macos_shortcut(std::string const &shortcut)
        {
            parsed_shortcut out{};
            if(shortcut.empty()) {
                return out;
            }
            // Single-letter unmodified shortcuts (like F, X, Y, W) are handled by SDL on_key
            // so we don't register them as bare NSMenu key equivalents (which would hijack text inputs).
            // Register modified shortcuts (Ctrl+ -> Cmd+) as native Cocoa key equivalents.
            bool has_ctrl = false;
            bool has_shift = false;
            bool has_alt = false;

            std::string rem = shortcut;
            auto consume_prefix = [&](std::string const &prefix) {
                if(rem.size() > prefix.size() && rem.compare(0, prefix.size(), prefix) == 0) {
                    rem.erase(0, prefix.size());
                    return true;
                }
                return false;
            };

            while(true) {
                if(consume_prefix("Ctrl+") || consume_prefix("Ctrl-")) {
                    has_ctrl = true;
                } else if(consume_prefix("Shift+") || consume_prefix("Shift-")) {
                    has_shift = true;
                } else if(consume_prefix("Alt+") || consume_prefix("Alt-")) {
                    has_alt = true;
                } else {
                    break;
                }
            }

            if(!has_ctrl && !has_alt) {
                return out;
            }

            if(has_ctrl) {
                out.mask |= NSEventModifierFlagCommand;
            }
            if(has_shift) {
                out.mask |= NSEventModifierFlagShift;
            }
            if(has_alt) {
                out.mask |= NSEventModifierFlagOption;
            }

            if(rem.size() == 1) {
                char ch = static_cast<char>(std::tolower(static_cast<unsigned char>(rem[0])));
                out.key_equivalent = [NSString stringWithFormat:@"%c", ch];
            }
            return out;
        }

        bool structure_matches(std::vector<item> const &a, std::vector<item> const &b)
        {
            if(a.size() != b.size()) {
                return false;
            }
            for(size_t i = 0; i < a.size(); ++i) {
                if(a[i].kind != b[i].kind || a[i].id != b[i].id || a[i].label != b[i].label || a[i].shortcut != b[i].shortcut) {
                    return false;
                }
                if(!structure_matches(a[i].children, b[i].children)) {
                    return false;
                }
            }
            return true;
        }

        void apply_macos_appearance(int theme_setting)
        {
            if(theme_setting == settings::theme_dark) {
                [NSApp setAppearance:[NSAppearance appearanceNamed:NSAppearanceNameDarkAqua]];
            } else if(theme_setting == settings::theme_light) {
                [NSApp setAppearance:[NSAppearance appearanceNamed:NSAppearanceNameAqua]];
            } else {
                [NSApp setAppearance:nil];
            }
        }
    }    // namespace
}    // namespace ui_menu

@interface GerberMenuTarget : NSObject
@property (nonatomic, assign) std::mutex *cmdMutex;
@property (nonatomic, assign) std::deque<int> *pendingCommands;
- (void)onMenuCommand:(NSMenuItem *)sender;
@end

@implementation GerberMenuTarget
- (void)onMenuCommand:(NSMenuItem *)sender
{
    int cmd_id = static_cast<int>([sender tag]);
    if(cmd_id > 0 && self.cmdMutex && self.pendingCommands) {
        {
            std::lock_guard lock(*self.cmdMutex);
            self.pendingCommands->push_back(cmd_id);
        }
        SDL_Event ev{};
        ev.type = SDL_EVENT_USER;
        SDL_PushEvent(&ev);
    }
}
@end

namespace ui_menu
{
    struct native_menu::impl
    {
        bool active{ false };
        menu_bar_spec current_spec{};
        GerberMenuTarget *target{ nil };
        std::unordered_map<int, NSMenuItem *> items_by_id;
        std::mutex cmd_mutex;
        std::deque<int> pending_commands;

        void populate_menu(NSMenu *nsmenu, std::vector<item> const &items)
        {
            bool last_was_separator = true;
            for(auto const &it : items) {
                if(it.macos_app_menu_only) {
                    continue;
                }
                if(it.kind == item_kind::separator) {
                    if(!last_was_separator) {
                        [nsmenu addItem:[NSMenuItem separatorItem]];
                        last_was_separator = true;
                    }
                    continue;
                }
                last_was_separator = false;

                NSString *title = [NSString stringWithUTF8String:it.label.c_str()];
                if(it.kind == item_kind::submenu) {
                    NSMenuItem *sub_item = [[NSMenuItem alloc] initWithTitle:title action:nil keyEquivalent:@""];
                    NSMenu *sub_menu = [[NSMenu alloc] initWithTitle:title];
                    [sub_menu setAutoenablesItems:NO];
                    populate_menu(sub_menu, it.children);
                    [sub_item setSubmenu:sub_menu];
                    [sub_item setEnabled:it.enabled ? YES : NO];
                    [nsmenu addItem:sub_item];
                    continue;
                }

                parsed_shortcut sc = parse_macos_shortcut(it.shortcut);
                NSMenuItem *mi = [[NSMenuItem alloc] initWithTitle:title
                                                            action:@selector(onMenuCommand:)
                                                     keyEquivalent:sc.key_equivalent];
                if(sc.mask != 0) {
                    [mi setKeyEquivalentModifierMask:sc.mask];
                }
                [mi setTarget:target];
                [mi setTag:it.id];
                [mi setEnabled:it.enabled ? YES : NO];
                [mi setState:it.checked ? NSControlStateValueOn : NSControlStateValueOff];
                [nsmenu addItem:mi];
                if(it.id > 0) {
                    items_by_id[it.id] = mi;
                }
            }
            // Trim trailing separator if macos_app_menu_only stripped items at the bottom
            while([nsmenu numberOfItems] > 0 && [[nsmenu itemAtIndex:([nsmenu numberOfItems] - 1)] isSeparatorItem]) {
                [nsmenu removeItemAtIndex:([nsmenu numberOfItems] - 1)];
            }
        }

        void rebuild_menu()
        {
            @autoreleasepool {
                items_by_id.clear();

                NSMenu *main_menu = [[NSMenu alloc] init];

                // 1. Standard macOS Application menu
                auto ns_str = [](std::string const &s, char const *fallback) -> NSString * {
                    return [NSString stringWithUTF8String:s.empty() ? fallback : s.c_str()];
                };
                auto const &ml = current_spec.macos;
                NSString *app_title = ns_str(current_spec.app_name, "Gerber Viewer");
                NSMenuItem *app_menu_item = [[NSMenuItem alloc] init];
                NSMenu *app_menu = [[NSMenu alloc] initWithTitle:app_title];
                [app_menu setAutoenablesItems:NO];

                NSMenuItem *about_item = [[NSMenuItem alloc] initWithTitle:ns_str(ml.about, "About Gerber Viewer")
                                                                    action:@selector(orderFrontStandardAboutPanel:)
                                                             keyEquivalent:@""];
                [about_item setTarget:NSApp];
                [app_menu addItem:about_item];
                [app_menu addItem:[NSMenuItem separatorItem]];

                if(current_spec.preferences_cmd_id > 0) {
                    NSMenuItem *prefs_item = [[NSMenuItem alloc] initWithTitle:ns_str(ml.settings, "Settings\xe2\x80\xa6")
                                                                        action:@selector(onMenuCommand:)
                                                                 keyEquivalent:@","];
                    [prefs_item setKeyEquivalentModifierMask:NSEventModifierFlagCommand];
                    [prefs_item setTarget:target];
                    [prefs_item setTag:current_spec.preferences_cmd_id];
                    [app_menu addItem:prefs_item];
                    items_by_id[current_spec.preferences_cmd_id] = prefs_item;
                    [app_menu addItem:[NSMenuItem separatorItem]];
                }

                NSMenuItem *hide_item = [[NSMenuItem alloc] initWithTitle:ns_str(ml.hide, "Hide Gerber Viewer")
                                                                   action:@selector(hide:)
                                                            keyEquivalent:@"h"];
                [hide_item setTarget:NSApp];
                [app_menu addItem:hide_item];

                NSMenuItem *hide_others = [[NSMenuItem alloc] initWithTitle:ns_str(ml.hide_others, "Hide Others")
                                                                     action:@selector(hideOtherApplications:)
                                                              keyEquivalent:@"h"];
                [hide_others setKeyEquivalentModifierMask:(NSEventModifierFlagCommand | NSEventModifierFlagOption)];
                [hide_others setTarget:NSApp];
                [app_menu addItem:hide_others];

                NSMenuItem *show_all = [[NSMenuItem alloc] initWithTitle:ns_str(ml.show_all, "Show All")
                                                                  action:@selector(unhideAllApplications:)
                                                           keyEquivalent:@""];
                [show_all setTarget:NSApp];
                [app_menu addItem:show_all];
                [app_menu addItem:[NSMenuItem separatorItem]];

                NSMenuItem *quit_item = [[NSMenuItem alloc] initWithTitle:ns_str(ml.quit, "Quit Gerber Viewer")
                                                                   action:@selector(onMenuCommand:)
                                                            keyEquivalent:@"q"];
                [quit_item setKeyEquivalentModifierMask:NSEventModifierFlagCommand];
                [quit_item setTarget:target];
                [quit_item setTag:current_spec.quit_cmd_id];
                [app_menu addItem:quit_item];
                if(current_spec.quit_cmd_id > 0) {
                    items_by_id[current_spec.quit_cmd_id] = quit_item;
                }

                [app_menu_item setSubmenu:app_menu];
                [main_menu addItem:app_menu_item];

                // 2. Application-defined menus (File, View, ...)
                for(auto const &m : current_spec.menus) {
                    if(m.kind != item_kind::submenu) {
                        continue;
                    }
                    NSString *title = [NSString stringWithUTF8String:m.label.c_str()];
                    NSMenuItem *top = [[NSMenuItem alloc] initWithTitle:title action:nil keyEquivalent:@""];
                    NSMenu *sub = [[NSMenu alloc] initWithTitle:title];
                    [sub setAutoenablesItems:NO];
                    populate_menu(sub, m.children);
                    [top setSubmenu:sub];
                    [main_menu addItem:top];
                }

                // 3. Standard macOS Window menu
                NSString *win_title = ns_str(ml.window, "Window");
                NSMenuItem *win_menu_item = [[NSMenuItem alloc] initWithTitle:win_title action:nil keyEquivalent:@""];
                NSMenu *win_menu = [[NSMenu alloc] initWithTitle:win_title];
                [win_menu addItemWithTitle:ns_str(ml.minimize, "Minimize") action:@selector(performMiniaturize:) keyEquivalent:@"m"];
                [win_menu addItemWithTitle:ns_str(ml.zoom, "Zoom") action:@selector(performZoom:) keyEquivalent:@""];
                [win_menu addItem:[NSMenuItem separatorItem]];
                [win_menu addItemWithTitle:ns_str(ml.bring_all_to_front, "Bring All to Front") action:@selector(arrangeInFront:) keyEquivalent:@""];
                [win_menu_item setSubmenu:win_menu];
                [main_menu addItem:win_menu_item];

                [NSApp setMainMenu:main_menu];
                [NSApp setWindowsMenu:win_menu];
                active = true;
            }
        }

        void sync_items_recursive(std::vector<item> const &items)
        {
            for(auto const &it : items) {
                if(it.kind == item_kind::submenu) {
                    sync_items_recursive(it.children);
                    continue;
                }
                if(it.id <= 0) {
                    continue;
                }
                auto found = items_by_id.find(it.id);
                if(found == items_by_id.end()) {
                    continue;
                }
                NSMenuItem *mi = found->second;
                [mi setEnabled:it.enabled ? YES : NO];
                [mi setState:it.checked ? NSControlStateValueOn : NSControlStateValueOff];
            }
        }
    };

    //////////////////////////////////////////////////////////////////////

    native_menu::native_menu() : pimpl(std::make_unique<impl>())
    {
    }

    native_menu::~native_menu()
    {
        shutdown();
    }

    bool native_menu::init(SDL_Window * /*window*/, menu_bar_spec const &spec, bool /*dark_mode*/, int theme_setting)
    {
        pimpl->target = [[GerberMenuTarget alloc] init];
        pimpl->target.cmdMutex = &pimpl->cmd_mutex;
        pimpl->target.pendingCommands = &pimpl->pending_commands;
        pimpl->current_spec = spec;
        apply_macos_appearance(theme_setting);
        pimpl->rebuild_menu();
        return pimpl->active;
    }

    void native_menu::shutdown()
    {
        if(!pimpl) {
            return;
        }
        pimpl->items_by_id.clear();
        pimpl->target = nil;
        pimpl->active = false;
    }

    bool native_menu::is_native() const
    {
        return pimpl && pimpl->active;
    }

    void native_menu::sync(menu_bar_spec const &spec)
    {
        if(!pimpl || !pimpl->active) {
            return;
        }
        if(pimpl->current_spec.app_name != spec.app_name || pimpl->current_spec.macos != spec.macos ||
           !structure_matches(pimpl->current_spec.menus, spec.menus)) {
            pimpl->current_spec = spec;
            pimpl->rebuild_menu();
            return;
        }
        pimpl->sync_items_recursive(spec.menus);
    }

    void native_menu::set_theme(bool /*dark_mode*/, int theme_setting)
    {
        apply_macos_appearance(theme_setting);
    }

    bool native_menu::poll_command(int &out_cmd_id)
    {
        if(!pimpl) {
            return false;
        }
        std::lock_guard lock(pimpl->cmd_mutex);
        if(pimpl->pending_commands.empty()) {
            return false;
        }
        out_cmd_id = pimpl->pending_commands.front();
        pimpl->pending_commands.pop_front();
        return true;
    }

}    // namespace ui_menu

#endif    // __APPLE__
