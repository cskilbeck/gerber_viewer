#include "native_menu.h"

#ifdef _WIN32

#include <windows.h>
#include <dwmapi.h>

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif

namespace ui_menu
{
    namespace
    {
        void apply_titlebar_dark_mode(HWND hwnd, bool dark)
        {
            if(!hwnd) {
                return;
            }
            BOOL use_dark = dark ? TRUE : FALSE;
            // Windows 10 2004+ / Windows 11 documented attribute 20
            if(FAILED(DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &use_dark, sizeof(use_dark)))) {
                // Fallback for earlier Windows 10 builds (1903/1909)
                DWORD constexpr attr_legacy = 19;
                DwmSetWindowAttribute(hwnd, attr_legacy, &use_dark, sizeof(use_dark));
            }
        }
    }    // namespace

    //////////////////////////////////////////////////////////////////////

    struct native_menu::impl
    {
        HWND hwnd{ nullptr };
    };

    native_menu::native_menu() : pimpl(std::make_unique<impl>())
    {
    }

    native_menu::~native_menu() = default;

    bool native_menu::init(SDL_Window *window, menu_bar_spec const &, bool dark_mode, int)
    {
        if(window) {
            pimpl->hwnd = static_cast<HWND>(SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr));
            apply_titlebar_dark_mode(pimpl->hwnd, dark_mode);
        }
        // Windows uses the themed ImGui menu bar (matching dark/light mode seamlessly),
        // while keeping the native DWM dark/light window title bar.
        return false;
    }

    void native_menu::shutdown()
    {
        if(pimpl) {
            pimpl->hwnd = nullptr;
        }
    }

    bool native_menu::is_native() const
    {
        return false;
    }

    void native_menu::sync(menu_bar_spec const &)
    {
    }

    void native_menu::set_theme(bool dark_mode, int)
    {
        if(pimpl && pimpl->hwnd) {
            apply_titlebar_dark_mode(pimpl->hwnd, dark_mode);
        }
    }

    bool native_menu::poll_command(int &)
    {
        return false;
    }

}    // namespace ui_menu

#endif    // _WIN32
