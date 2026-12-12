#pragma once

#include <SDL3/SDL.h>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace ui_menu
{
    enum class item_kind
    {
        action,
        checkbox,
        radio,
        submenu,
        separator
    };

    struct item
    {
        item_kind kind{ item_kind::action };
        int id{ 0 };
        std::string label;
        std::string shortcut;
        bool enabled{ true };
        bool checked{ false };
        bool macos_app_menu_only{ false };    // Item belongs in the macOS App menu (e.g. Preferences, Quit)
        std::vector<item> children;

        static item make_action(int cmd_id, std::string lbl, std::string accel = {}, bool is_enabled = true, bool app_only = false)
        {
            item it{};
            it.kind = item_kind::action;
            it.id = cmd_id;
            it.label = std::move(lbl);
            it.shortcut = std::move(accel);
            it.enabled = is_enabled;
            it.macos_app_menu_only = app_only;
            return it;
        }

        static item make_checkbox(int cmd_id, std::string lbl, bool is_checked, std::string accel = {}, bool is_enabled = true)
        {
            item it{};
            it.kind = item_kind::checkbox;
            it.id = cmd_id;
            it.label = std::move(lbl);
            it.shortcut = std::move(accel);
            it.enabled = is_enabled;
            it.checked = is_checked;
            return it;
        }

        static item make_radio(int cmd_id, std::string lbl, bool is_checked, std::string accel = {}, bool is_enabled = true)
        {
            item it{};
            it.kind = item_kind::radio;
            it.id = cmd_id;
            it.label = std::move(lbl);
            it.shortcut = std::move(accel);
            it.enabled = is_enabled;
            it.checked = is_checked;
            return it;
        }

        static item make_separator()
        {
            item it{};
            it.kind = item_kind::separator;
            return it;
        }

        static item make_submenu(std::string lbl, std::vector<item> kids = {})
        {
            item it{};
            it.kind = item_kind::submenu;
            it.label = std::move(lbl);
            it.children = std::move(kids);
            return it;
        }
    };

    struct macos_menu_labels
    {
        std::string about{ "About Gerber Viewer" };
        std::string settings{ "Settings\xe2\x80\xa6" };
        std::string hide{ "Hide Gerber Viewer" };
        std::string hide_others{ "Hide Others" };
        std::string show_all{ "Show All" };
        std::string quit{ "Quit Gerber Viewer" };
        std::string window{ "Window" };
        std::string minimize{ "Minimize" };
        std::string zoom{ "Zoom" };
        std::string bring_all_to_front{ "Bring All to Front" };

        bool operator==(macos_menu_labels const &) const = default;
    };

    struct menu_bar_spec
    {
        std::string app_name;
        int preferences_cmd_id{ 0 };
        int quit_cmd_id{ 0 };
        macos_menu_labels macos{};
        std::vector<item> menus;
    };

    //////////////////////////////////////////////////////////////////////

    class native_menu
    {
    public:
        native_menu();
        ~native_menu();

        native_menu(native_menu const &) = delete;
        native_menu &operator=(native_menu const &) = delete;

        // Returns true if a real native OS menu bar is active (Windows / macOS).
        // Returns false on platforms that fall back to the styled ImGui menu bar (Linux).
        bool init(SDL_Window *window, menu_bar_spec const &spec, bool dark_mode, int theme_setting);
        void shutdown();

        bool is_native() const;

        // Sync enabled/checked state of items without rebuilding unless structure changed
        void sync(menu_bar_spec const &spec);

        // Update OS titlebar and native menu dark/light appearance
        void set_theme(bool dark_mode, int theme_setting);

        // Pop the next queued menu command ID (returns false when empty)
        bool poll_command(int &out_cmd_id);

    private:
        struct impl;
        std::unique_ptr<impl> pimpl;
    };

    // Fallback renderer for platforms without a native menu bar (e.g. Linux),
    // driven by the exact same menu_bar_spec.
    void render_imgui_menu_bar(menu_bar_spec const &spec, std::function<void(int)> const &on_command);

}    // namespace ui_menu
