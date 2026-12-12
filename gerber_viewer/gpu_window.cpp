#include <SDL3/SDL.h>

#ifdef _WIN32
#include <windows.h>
#endif

#include <cmrc/cmrc.hpp>

#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

#include "imgui.h"
#include "imgui_impl_sdl3.h"
#include "imgui_impl_sdlgpu3.h"

#include "gerber_log.h"
#include "util.h"
#include "ui_fonts.h"
#include "ui_theme.h"
#include "gpu_window.h"

LOG_CONTEXT("gpu_window", info);

CMRC_DECLARE(my_assets);

namespace
{
    std::string imgui_ini_filename;
}    // namespace

//////////////////////////////////////////////////////////////////////

void gpu_window::set_icon(uint8_t const *png_data, size_t png_size) const
{
    int w, h;
    uint8_t *pixels = stbi_load_from_memory(png_data, (int)png_size, &w, &h, nullptr, 4);
    if(pixels) {
        SDL_Surface *surface = SDL_CreateSurfaceFrom(w, h, SDL_PIXELFORMAT_RGBA32, pixels, w * 4);
        if(surface) {
            SDL_SetWindowIcon(window, surface);
            SDL_DestroySurface(surface);
        }
        stbi_image_free(pixels);
    }
}

//////////////////////////////////////////////////////////////////////

void gpu_window::on_window_size(int w, int h)
{
    if(!(SDL_GetWindowFlags(window) & (SDL_WINDOW_MAXIMIZED | SDL_WINDOW_MINIMIZED))) {
        window_state.width = w;
        window_state.height = h;
    }
}

//////////////////////////////////////////////////////////////////////

void gpu_window::on_window_pos(int x, int y)
{
    if(!(SDL_GetWindowFlags(window) & (SDL_WINDOW_MAXIMIZED | SDL_WINDOW_MINIMIZED))) {
        window_state.x = x;
        window_state.y = y;
    }
}

//////////////////////////////////////////////////////////////////////

gpu_window::window_state_t gpu_window::get_window_state()
{
    window_state_t current_state;
    Uint32 flags = SDL_GetWindowFlags(window);
    current_state.isMaximized = (flags & SDL_WINDOW_MAXIMIZED) != 0;

    if(!current_state.isMaximized) {
        SDL_GetWindowPosition(window, &current_state.x, &current_state.y);
        SDL_GetWindowSize(window, &current_state.width, &current_state.height);
    } else {
        // Preserve the last non-maximized size
        current_state.width = window_state.width;
        current_state.height = window_state.height;

        // Check if the saved position is on the same monitor as the current window.
        // If not, the user dragged the maximized window to a different monitor —
        // move the saved position onto the current monitor so it restores there.
        SDL_DisplayID current_display = SDL_GetDisplayForWindow(window);
        SDL_Point pos{window_state.x, window_state.y };
        SDL_DisplayID saved_display = SDL_GetDisplayForPoint(&pos);

        if(current_display != saved_display && current_display != 0) {
            // Map the relative position on the old monitor to the same
            // relative position on the new monitor
            SDL_Rect old_bounds, new_bounds;
            if(saved_display != 0 &&
               SDL_GetDisplayUsableBounds(saved_display, &old_bounds) &&
               SDL_GetDisplayUsableBounds(current_display, &new_bounds)) {
                float rx = (float)(window_state.x - old_bounds.x) / (float)old_bounds.w;
                float ry = (float)(window_state.y - old_bounds.y) / (float)old_bounds.h;
                current_state.x = new_bounds.x + (int)(rx * new_bounds.w);
                current_state.y = new_bounds.y + (int)(ry * new_bounds.h);
            } else {
                current_state.x = window_state.x;
                current_state.y = window_state.y;
            }
        } else {
            // Same monitor — keep original non-maximized position
            current_state.x = window_state.x;
            current_state.y = window_state.y;
        }
    }
    return current_state;
}

//////////////////////////////////////////////////////////////////////
// Helper methods for subclasses

void gpu_window::get_window_size(int *w, int *h) const
{
    SDL_GetWindowSize(window, w, h);
}

void gpu_window::get_framebuffer_size(int *w, int *h) const
{
    SDL_GetWindowSizeInPixels(window, w, h);
}

void gpu_window::set_should_close()
{
    should_close = true;
}

void gpu_window::set_cursor_pos(double x, double y)
{
    SDL_WarpMouseInWindow(window, (float)x, (float)y);
}

void gpu_window::set_input_mode_cursor_normal()
{
    if(cursor_hidden) {
        // Warp BEFORE leaving relative mode: while relative mode is active,
        // SDL_WarpMouseInWindow updates SDL's logical position without moving
        // the OS cursor. SDL_SetWindowRelativeMouseMode(false) then performs
        // a single warp to that logical position. Doing it the other way
        // around races SDL's auto-warp on X11.
        SDL_WarpMouseInWindow(window, saved_cursor_x, saved_cursor_y);
        SDL_SetWindowRelativeMouseMode(window, false);
        SDL_ShowCursor();
        cursor_hidden = false;
    }
}

void gpu_window::set_input_mode_cursor_disabled()
{
    if(!cursor_hidden) {
        SDL_GetMouseState(&saved_cursor_x, &saved_cursor_y);
        relative_mouse_x = saved_cursor_x;
        relative_mouse_y = saved_cursor_y;
        SDL_SetWindowRelativeMouseMode(window, true);
        cursor_hidden = true;
    }
}

SDL_Cursor *gpu_window::create_system_cursor(SDL_SystemCursor id)
{
    return SDL_CreateSystemCursor(id);
}

void gpu_window::set_cursor(SDL_Cursor *cursor)
{
    SDL_SetCursor(cursor);
}

void *gpu_window::get_native_window_handle() const
{
#ifdef _WIN32
    return (void *)SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr);
#else
    return nullptr;
#endif
}

float gpu_window::get_ui_scale() const
{
    if(window == nullptr) {
        return 1.0f;
    }
    float display_scale = SDL_GetWindowDisplayScale(window);
    float pixel_density = SDL_GetWindowPixelDensity(window);
    if(display_scale <= 0.0f) {
        display_scale = 1.0f;
    }
    if(pixel_density <= 0.0f) {
        pixel_density = 1.0f;
    }
    // On macOS Retina / Wayland fractional scaling, display_scale == pixel_density (coords are in points,
    // ImGui scales font rasterization automatically via DisplayFramebufferScale).
    // On Windows / X11, pixel_density == 1 and display_scale == DPI scale (e.g. 1.5), so ImGui scales UI & fonts by ui_scale.
    float ui_scale = display_scale / pixel_density;
    if(ui_scale < 0.5f) {
        ui_scale = 0.5f;
    } else if(ui_scale > 4.0f) {
        ui_scale = 4.0f;
    }
    return ui_scale;
}

void gpu_window::request_font_reload(std::string locale_tag, bool dark_mode)
{
    pending_font_locale = std::move(locale_tag);
    pending_font_dark_mode = dark_mode;
    font_reload_pending = true;
}

//////////////////////////////////////////////////////////////////////

void gpu_window::init()
{
    SDL_Init(SDL_INIT_VIDEO);

    SDL_WindowFlags const window_flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIDDEN | SDL_WINDOW_HIGH_PIXEL_DENSITY;
    window = SDL_CreateWindow(window_name().c_str(), 1600, 900, window_flags);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();

    imgui_ini_filename = utf8_from_path(config_path(app_name, "imgui.ini"));
    io.IniFilename = imgui_ini_filename.c_str();
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    ui_theme::apply_imgui_theme(ui_theme::resolve_is_dark(settings::theme_system), get_ui_scale());

    // ImGui platform + renderer backends initialized in on_init() after GPU device is created

    if(!on_init()) {
        should_close = true;
        return;
    }

    // Load system UI fonts (+ locale-ordered CJK fallbacks + icon subset) once after settings/locale are known
    ui_fonts::load_fonts(font_reload_pending ? pending_font_locale : "en", pending_font_dark_mode);
    font_reload_pending = false;
    if(window_state.width == 0 || window_state.height == 0) {
        window_state.width = 1600;
        window_state.height = 900;
        window_state.x = 100;
        window_state.y = 100;
    }

    // If the saved position is not on any connected monitor, reset to a safe default
    int display_count = 0;
    SDL_DisplayID *displays = SDL_GetDisplays(&display_count);
    bool is_visible = false;

    if(displays) {
        for(int i = 0; i < display_count; ++i) {
            SDL_Rect usable;
            if(SDL_GetDisplayUsableBounds(displays[i], &usable)) {
                if(window_state.x >= usable.x && window_state.x < (usable.x + usable.w) && window_state.y >= usable.y &&
                   window_state.y < (usable.y + usable.h)) {
                    is_visible = true;
                    break;
                }
            }
        }
        SDL_free(displays);
    }

    if(!is_visible) {
        SDL_DisplayID primary = SDL_GetPrimaryDisplay();
        SDL_Rect usable;
        if(SDL_GetDisplayUsableBounds(primary, &usable)) {
            window_state.x = usable.x + 100;
            window_state.y = usable.y + 100;
            if(window_state.width > usable.w) {
                window_state.width = usable.w - 200;
            }
            if(window_state.height > usable.h) {
                window_state.height = usable.h - 200;
            }
        }
    }

    SDL_SetWindowPosition(window, window_state.x, window_state.y);
    SDL_SetWindowSize(window, window_state.width, window_state.height);
    if(window_state.isMaximized) {
        SDL_MaximizeWindow(window);
    }
    SDL_ShowWindow(window);
    on_display_scale_changed();
    init_complete = true;
}

//////////////////////////////////////////////////////////////////////

void gpu_window::on_frame()
{
    if(!init_complete) {
        return;
    }

    if(font_reload_pending) {
        ui_fonts::load_fonts(pending_font_locale, pending_font_dark_mode);
        font_reload_pending = false;
    }

    ImGui_ImplSDLGPU3_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();
    on_render();
    ImGui::Render();
    on_gpu_imgui();

    frames += 1;
}

//////////////////////////////////////////////////////////////////////

bool gpu_window::update()
{
    if(should_close) {
        on_closed();
        if(window != nullptr) {
            SDL_DestroyWindow(window);
            window = nullptr;
        }
        SDL_Quit();
        return false;
    }

    if(is_idle()) {
        SDL_WaitEvent(nullptr);
    }

    SDL_Event event;
    while(SDL_PollEvent(&event)) {
        if(imgui_backends_initialized) {
            ImGui_ImplSDL3_ProcessEvent(&event);
        }

        switch(event.type) {

        case SDL_EVENT_QUIT:
            should_close = true;
            break;

        case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
            if(event.window.windowID == SDL_GetWindowID(window)) {
                should_close = true;
            }
            break;

        case SDL_EVENT_WINDOW_RESIZED: {
            if(event.window.windowID == SDL_GetWindowID(window)) {
                on_window_size(event.window.data1, event.window.data2);
            }
        } break;

        case SDL_EVENT_WINDOW_MOVED: {
            if(event.window.windowID == SDL_GetWindowID(window)) {
                on_window_pos(event.window.data1, event.window.data2);
            }
        } break;

        case SDL_EVENT_WINDOW_EXPOSED: {
            if(event.window.windowID == SDL_GetWindowID(window)) {
                on_window_refresh();
            }
        } break;

        case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED: {
            if(event.window.windowID == SDL_GetWindowID(window)) {
                on_display_scale_changed();
            }
        } break;

        case SDL_EVENT_WINDOW_FOCUS_GAINED:
            if(event.window.windowID == SDL_GetWindowID(window)) {
                on_window_focus(1);
            }
            break;

        case SDL_EVENT_WINDOW_FOCUS_LOST:
            if(event.window.windowID == SDL_GetWindowID(window)) {
                on_window_focus(0);
            }
            break;

        case SDL_EVENT_KEY_DOWN:
        case SDL_EVENT_KEY_UP: {
            ImGuiIO &io = ImGui::GetIO();
            if(io.WantCaptureKeyboard) {
                break;
            }
            int action = (event.type == SDL_EVENT_KEY_DOWN) ? sdl_compat::ACTION_PRESS : sdl_compat::ACTION_RELEASE;
            int mods = 0;
            if(event.key.mod & SDL_KMOD_CTRL)
                mods |= sdl_compat::KMOD_CTRL_FLAG;
            if(event.key.mod & SDL_KMOD_ALT)
                mods |= sdl_compat::KMOD_ALT_FLAG;
            if(event.key.mod & SDL_KMOD_SHIFT)
                mods |= sdl_compat::KMOD_SHIFT_FLAG;
            on_key(event.key.key, event.key.scancode, action, mods);
        } break;

        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP: {
            ImGuiIO &io = ImGui::GetIO();
            // Always forward button-up events so active drags/zooms aren't stuck if released over an ImGui panel
            if(event.type == SDL_EVENT_MOUSE_BUTTON_DOWN && io.WantCaptureMouse) {
                break;
            }
            int action = (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN) ? sdl_compat::ACTION_PRESS : sdl_compat::ACTION_RELEASE;
            int mods = SDL_GetModState();
            on_mouse_button(event.button.button, action, mods);
        } break;

        case SDL_EVENT_MOUSE_MOTION: {
            ImGuiIO &io = ImGui::GetIO();
            if(io.WantCaptureMouse) {
                break;
            }
            if(cursor_hidden) {
                // In relative mouse mode (zoom), use accumulated position from deltas
                // so we don't get clamped to window edges
                relative_mouse_x += event.motion.xrel;
                relative_mouse_y += event.motion.yrel;
                on_mouse_move(relative_mouse_x, relative_mouse_y);
            } else {
                on_mouse_move(event.motion.x, event.motion.y);
            }
        } break;

        case SDL_EVENT_MOUSE_WHEEL: {
            ImGuiIO &io = ImGui::GetIO();
            if(io.WantCaptureMouse) {
                break;
            }
            on_scroll(event.wheel.x, event.wheel.y);
        } break;

        case SDL_EVENT_DROP_FILE: {
            char const *path = event.drop.data;
            if(path) {
                on_drop(1, &path);
            }
        } break;

        case SDL_EVENT_SYSTEM_THEME_CHANGED: {
            on_system_theme_changed();
        } break;
        }
    }

    if(should_close) {
        on_closed();
        if(window != nullptr) {
            SDL_DestroyWindow(window);
            window = nullptr;
        }
        SDL_Quit();
        return false;
    }

    frame_start_time = get_time();
    on_frame();
    last_frame_elapsed_time = get_time() - frame_start_time;
    return true;
}

//////////////////////////////////////////////////////////////////////

void gpu_window::on_closed()
{
    if(imgui_backends_initialized) {
        ImGui_ImplSDLGPU3_Shutdown();
        ImGui_ImplSDL3_Shutdown();
        imgui_backends_initialized = false;
    }
    if(ImGui::GetCurrentContext() != nullptr) {
        ImGui::DestroyContext();
    }
}
