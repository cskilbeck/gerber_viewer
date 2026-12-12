#if defined(_WIN32)
#include <windows.h>
#endif

#include <filesystem>
#include <expected>

#define IMGUI_DEFINE_MATH_OPERATORS

#include "imgui.h"
#include "imgui_internal.h"
#include "imgui_impl_sdl3.h"
#include "imgui_impl_sdlgpu3.h"

#include <nfd.h>

#include "gerber_viewer.h"
#include "gerber_util.h"

#include "gerber_aperture.h"
#include "gerber_net.h"
#include "gpu_3d_drawer.h"
#include "gpu_matrix.h"
#include "gpu_colors.h"
#include "i18n.h"
#include "ui_theme.h"
#include "util.h"

#include "assets/matsym_codepoints_utf8.h"

using namespace sdl_compat;

LOG_CONTEXT("gerber_viewer", info);

namespace
{
    using namespace gerber;



    char const *const board_view_keys[board_view_num_views] = { "toolbar.side.all", "toolbar.side.front", "toolbar.side.back" };
    char const *const unit_keys[2] = { "toolbar.units.mm", "toolbar.units.inches" };
    char const *const theme_keys[3] = { "menu.view.theme.system", "menu.view.theme.dark", "menu.view.theme.light" };
    char const *const stl_quality_keys[tesselation_quality::num_qualities] = {
        "prefs.stl_quality.low",
        "prefs.stl_quality.medium",
        "prefs.stl_quality.high",
    };

    char const *localized_stl_quality_name(tesselation_quality_t q)
    {
        if(q >= 0 && q < tesselation_quality::num_qualities) {
            return i18n::tr(stl_quality_keys[q]);
        }
        return i18n::tr("layer_type.unknown");
    }

    char const *localized_layer_type_name(gerber_lib::layer::type_t t)
    {
        char const *id = gerber_lib::layer_type_name(t);
        if(id == nullptr || id[0] == '?') {
            return i18n::tr("layer_type.unclassified");
        }
        std::string key = std::format("layer_type.{}", id);
        return i18n::tr(key);
    }

    std::string localized_aperture_description(gerber_lib::gerber_aperture const &ap, double scale, char const *units)
    {
        using namespace gerber_lib;
        switch(ap.aperture_type) {
        case aperture_type_none:
            return i18n::tr("info.aperture.none");
        case aperture_type_circle:
            if(ap.parameters.empty()) {
                return i18n::tr("info.aperture.circle");
            }
            return i18n::tr_fmt("info.aperture.circle_diameter", ap.parameters[0] * scale, units);
        case aperture_type_rectangle:
            if(ap.parameters.size() < 2) {
                return i18n::tr("info.aperture.rect");
            }
            return i18n::tr_fmt("info.aperture.rect_size", ap.parameters[0] * scale, ap.parameters[1] * scale, units);
        case aperture_type_oval:
            if(ap.parameters.size() < 2) {
                return i18n::tr("info.aperture.oval");
            }
            return i18n::tr_fmt("info.aperture.oval_size", ap.parameters[0] * scale, ap.parameters[1] * scale, units);
        case aperture_type_polygon:
            return i18n::tr("info.aperture.polygon");
        case aperture_type_macro:
            return i18n::tr("info.aperture.macro_short");
        case aperture_type_block:
            return i18n::tr("info.aperture.block");
        default:
            return i18n::tr_fmt("info.aperture.invalid", static_cast<int>(ap.aperture_type));
        }
    }

    enum menu_cmd_id : int
    {
        cmd_open = 1001,
        cmd_save_settings,
        cmd_load_settings,
        cmd_close_all,
        cmd_preferences,
        cmd_exit,
        cmd_fit,
        cmd_flip_x,
        cmd_flip_y,
        cmd_toolbar,
        cmd_wireframe,
        cmd_show_axes,
        cmd_show_extent,
        cmd_view_all,
        cmd_view_front,
        cmd_view_back,
        cmd_units_mm,
        cmd_units_inch,
        cmd_msaa_1,
        cmd_msaa_2,
        cmd_msaa_4,
        cmd_msaa_8,
        cmd_theme_system,
        cmd_theme_dark,
        cmd_theme_light,
        cmd_lang_system = 1100,
        cmd_lang_base = 1101,    // cmd_lang_base + index into i18n::supported_locales()
    };

    void toolbar_separator()
    {
        float const s = ImGui::GetStyle().FontScaleDpi;
        ImGui::SameLine(0.0f, 8.0f * s);
        ImVec2 pos = ImGui::GetCursorScreenPos();
        float h = ImGui::GetFrameHeight();
        ImDrawList *dl = ImGui::GetWindowDrawList();
        ImU32 col = ImGui::GetColorU32(ImGuiCol_Border);
        dl->AddLine(ImVec2(pos.x, pos.y + 3.0f * s), ImVec2(pos.x, pos.y + h - 3.0f * s), col, 1.0f);
        ImGui::Dummy(ImVec2(1.0f, h));
        ImGui::SameLine(0.0f, 8.0f * s);
    }

    bool toolbar_toggle_button(char const *label, bool active, char const *tooltip = nullptr)
    {
        auto const &pal = ui_theme::current_palette();
        if(active) {
            ImGui::PushStyleColor(ImGuiCol_Button, pal.accent);
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, pal.accent_hover);
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, pal.accent_active);
            ImGui::PushStyleColor(ImGuiCol_Text, pal.accent_text);
            ImGui::PushStyleColor(ImGuiCol_Border, pal.accent);
        }
        bool clicked = ImGui::Button(label);
        if(active) {
            ImGui::PopStyleColor(5);
        }
        if(tooltip && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
            ImGui::SetItemTooltip("%s", tooltip);
        }
        return clicked;
    }

    bool handle_dock_tab_bar_right_click(ImGuiDockNode *node)
    {
        if(!node) {
            return false;
        }
        if(node->IsSplitNode()) {
            return handle_dock_tab_bar_right_click(node->ChildNodes[0]) || handle_dock_tab_bar_right_click(node->ChildNodes[1]);
        }
        if(!node->IsVisible || node->Windows.Size != 1 || node->IsHiddenTabBar() || node->IsNoTabBar() || node->TabBar == nullptr) {
            return false;
        }
        ImGuiWindow *hovered = GImGui->HoveredWindow;
        if(hovered == nullptr || (hovered != node->HostWindow && hovered != node->VisibleWindow)) {
            return false;
        }
        ImVec2 title_min = node->Pos;
        ImVec2 title_max(node->Pos.x + node->Size.x, node->Pos.y + ImGui::GetFrameHeight());
        if(ImGui::IsMouseHoveringRect(title_min, title_max, false)) {
            node->WantHiddenTabBarToggle = true;
            return true;
        }
        return false;
    }

    using gerber_lib::rect;
    using gerber_lib::vec2d;
    using gerber_lib::vec2f;

    long long const zoom_lerp_time_ms = 700;

    double const drag_select_offset_start_distance = 16;

    gpu::color layer_colors[] = { (gpu::color)gpu::colors::dark_green, (gpu::color)gpu::colors::dark_cyan,     (gpu::color)gpu::colors::green,
                                 (gpu::color)gpu::colors::lime_green, (gpu::color)gpu::colors::antique_white, (gpu::color)gpu::colors::corn_flower_blue,
                                 (gpu::color)gpu::colors::gold };

    size_t next_layer_color{ 0 };

    std::atomic<int> next_index{ 1 };

    //////////////////////////////////////////////////////////////////////
    // RAII token that increments layer->job_count before enqueueing a job
    // and decrements it when the job finishes, throws, or is cancelled.

    struct layer_job_guard
    {
        gerber_layer *layer{ nullptr };

        explicit layer_job_guard(gerber_layer *l) : layer(l)
        {
            if(layer != nullptr) {
                layer->job_count.fetch_add(1, std::memory_order_relaxed);
            }
        }

        layer_job_guard(layer_job_guard &&other) noexcept : layer(std::exchange(other.layer, nullptr))
        {
        }

        layer_job_guard &operator=(layer_job_guard &&other) noexcept
        {
            if(this != &other) {
                if(layer != nullptr) {
                    layer->job_count.fetch_sub(1, std::memory_order_release);
                }
                layer = std::exchange(other.layer, nullptr);
            }
            return *this;
        }

        layer_job_guard(layer_job_guard const &) = delete;
        layer_job_guard &operator=(layer_job_guard const &) = delete;

        ~layer_job_guard()
        {
            if(layer != nullptr) {
                layer->job_count.fetch_sub(1, std::memory_order_release);
            }
        }
    };

    //////////////////////////////////////////////////////////////////////
    // make a rectangle have a certain aspect ratio by shrinking or expanding it

    enum aspect_ratio_correction
    {
        aspect_shrink,
        aspect_expand,
    };

    //////////////////////////////////////////////////////////////////////

    rect correct_aspect_ratio(double new_aspect_ratio, rect const &r, aspect_ratio_correction correction)
    {
        if(new_aspect_ratio <= 0.0 || !std::isfinite(new_aspect_ratio)) {
            return r;
        }
        vec2d n = r.size().scale(0.5);
        if(n.x <= 0.0 && n.y <= 0.0) {
            return r;
        }
        bool dir = (n.y > 0.0) ? (r.aspect_ratio() > new_aspect_ratio) : true;
        if(correction == aspect_expand) {
            dir = !dir;
        }
        if(dir) {
            n.x = n.y * new_aspect_ratio;
        } else {
            n.y = n.x / new_aspect_ratio;
        }
        vec2d center = r.mid_point();
        return rect{ center.subtract(n), center.add(n) };
    }

    //////////////////////////////////////////////////////////////////////

    struct layer_defaults_t
    {
        gerber_lib::layer::type_t layer_type;
        bool is_inverted;
        layer_order_t layer_order;
        gpu::color color;
    };

    //////////////////////////////////////////////////////////////////////

    bool constexpr layer_normal = false;
    bool constexpr layer_inverted = true;

    layer_defaults_t layer_defaults[] = {
        { gerber_lib::layer::unknown, layer_normal, layer_order_t::other, gpu::colors::yellow },
        { gerber_lib::layer::vcut, layer_normal, layer_order_t::other, gpu::colors::magenta },
        { gerber_lib::layer::board, layer_normal, layer_order_t::other, gpu::colors::black },
        { gerber_lib::layer::outline, layer_normal, layer_order_t::other, gpu::colors::black },
        { gerber_lib::layer::mechanical, layer_normal, layer_order_t::other, gpu::colors::cyan },
        { gerber_lib::layer::info, layer_normal, layer_order_t::other, gpu::colors::white },
        { gerber_lib::layer::keepout, layer_normal, layer_order_t::other, gpu::colors::magenta },
        { gerber_lib::layer::drill, layer_normal, layer_order_t::drill, gpu::colors::black },
        { gerber_lib::layer::paste_top, layer_normal, layer_order_t::top_outer, gpu::colors::silver },
        { gerber_lib::layer::pads_top, layer_normal, layer_order_t::top_pads, gpu::colors::silver },
        { gerber_lib::layer::overlay_top, layer_normal, layer_order_t::top_outer, gpu::colors::white },
        { gerber_lib::layer::soldermask_top, layer_inverted, layer_order_t::top_outer, gpu::set_alpha(gpu::colors::dark_green, 0.75f) },
        { gerber_lib::layer::copper_top, layer_normal, layer_order_t::top_copper, 0xFF34AAAC },
        { gerber_lib::layer::copper_inner, layer_normal, layer_order_t::inner_copper, 0xFF34AAAC },
        { gerber_lib::layer::copper_bottom, layer_normal, layer_order_t::bottom_copper, 0xFF34AAAC },
        { gerber_lib::layer::soldermask_bottom, layer_inverted, layer_order_t::bottom_outer, gpu::set_alpha(gpu::colors::dark_green, 0.75f) },
        { gerber_lib::layer::overlay_bottom, layer_normal, layer_order_t::bottom_outer, gpu::colors::white },
        { gerber_lib::layer::pads_bottom, layer_normal, layer_order_t::bottom_pads, gpu::colors::silver },
        { gerber_lib::layer::paste_bottom, layer_normal, layer_order_t::bottom_outer, gpu::colors::silver },
    };

    //////////////////////////////////////////////////////////////////////

    bool is_bottom_layer(layer_order_t o)
    {
        return o == layer_order_t::bottom_outer || o == layer_order_t::bottom_copper || o == layer_order_t::drill || o == layer_order_t::bottom_pads;
    }

    //////////////////////////////////////////////////////////////////////

    bool is_top_layer(layer_order_t o)
    {
        return o == layer_order_t::top_outer || o == layer_order_t::top_copper || o == layer_order_t::drill || o == layer_order_t::top_pads;
    }

    //////////////////////////////////////////////////////////////////////

    layer_defaults_t get_defaults_for_layer_type(gerber_lib::layer::type_t layer_type)
    {
        layer_defaults_t const *p = &layer_defaults[0];
        for(auto const &d : layer_defaults) {
            if(layer_type >= d.layer_type) {
                p = &d;
            }
        }
        return *p;
    }

}    // namespace

// GL program statics removed - GPU path only

//////////////////////////////////////////////////////////////////////
// If zoom_anim or any jobs in the pool, or user interacting, it's not idle
// But also... suppress idleness for a short while

void gerber_viewer::set_active()
{
    idle_timestamp = get_time();
}

bool gerber_viewer::is_idle()
{
    // poll events for this much time after last call to set_active()
    double constexpr idle_timer = 0.1f;
    return get_time() - idle_timestamp > idle_timer;
}

//////////////////////////////////////////////////////////////////////

std::string gerber_viewer::window_name() const
{
    return app_friendly_name;
}

//////////////////////////////////////////////////////////////////////

vec2d gerber_viewer::world_pos_from_viewport_pos(vec2d const &p) const
{
    return vec2d{ p.x, p.y }.divide(view_scale()).add(view_rect.min_pos);
}

//////////////////////////////////////////////////////////////////////

rect gerber_viewer::world_rect_from_viewport_rect(rect const &r) const
{
    vec2d min = world_pos_from_viewport_pos(r.min_pos);
    vec2d max = world_pos_from_viewport_pos(r.max_pos);
    return rect(min, max).normalize();
}

//////////////////////////////////////////////////////////////////////

vec2d gerber_viewer::viewport_pos_from_world_pos(vec2d const &p) const
{
    return p.subtract(view_rect.min_pos).multiply(view_scale());
}

//////////////////////////////////////////////////////////////////////

vec2d gerber_viewer::viewport_pos_from_board_pos(vec2d const &p) const
{
    vec2d b = board_pos_from_world_pos(p);
    return b.subtract(view_rect.min_pos).multiply(view_scale());
}

//////////////////////////////////////////////////////////////////////

rect gerber_viewer::viewport_rect_from_world_rect(rect const &r) const
{
    vec2d min = viewport_pos_from_world_pos(r.min_pos);
    vec2d max = viewport_pos_from_world_pos(r.max_pos);
    return rect(min, max).normalize();
}

//////////////////////////////////////////////////////////////////////

rect gerber_viewer::viewport_rect_from_board_rect(rect const &r) const
{
    vec2d min = viewport_pos_from_board_pos(r.min_pos);
    vec2d max = viewport_pos_from_board_pos(r.max_pos);
    return rect(min, max).normalize();
}

//////////////////////////////////////////////////////////////////////

vec2d gerber_viewer::board_pos_from_viewport_pos(vec2d const &p) const
{
    vec2d pos = world_pos_from_viewport_pos(p);
    return pos.subtract(board_center).multiply(flip_xy).add(board_center);
}

//////////////////////////////////////////////////////////////////////

rect gerber_viewer::board_rect_from_viewport_rect(rect const &r) const
{
    vec2d min = world_pos_from_viewport_pos(r.min_pos);
    vec2d max = world_pos_from_viewport_pos(r.max_pos);
    min = min.subtract(board_center).multiply(flip_xy).add(board_center);
    max = max.subtract(board_center).multiply(flip_xy).add(board_center);
    return rect(min, max).normalize();
}

//////////////////////////////////////////////////////////////////////

vec2d gerber_viewer::board_pos_from_world_pos(vec2d const &p) const
{
    return p.subtract(board_center).multiply(flip_xy).add(board_center);
}

//////////////////////////////////////////////////////////////////////

rect gerber_viewer::board_rect_from_world_rect(rect const &r) const
{
    vec2d min = board_pos_from_world_pos(r.min_pos);
    vec2d max = board_pos_from_world_pos(r.max_pos);
    return rect(min, max).normalize();
}

//////////////////////////////////////////////////////////////////////

void gerber_viewer::fit_to_viewport()
{
    if(active_entity != nullptr) {
        zoom_to_rect(board_rect_from_world_rect(active_entity->bounds));
    } else if(selected_layer != nullptr && selected_layer->is_valid() && selected_layer->extent().is_normalized()) {
        // zoom to selected entities or the whole layer
        rect extent{ { FLT_MAX, FLT_MAX }, { -FLT_MAX, -FLT_MAX } };
        int num_selected = 0;
        for(auto const &e : selected_layer->drawer->entities) {
            if((e.flags & entity_flags_t::selected) != 0) {
                extent = extent.union_with(e.bounds);
                num_selected += 1;
            }
        }
        if(num_selected == 0) {
            extent = selected_layer->extent();
        }
        zoom_to_rect(board_rect_from_world_rect(extent));
    } else if(!layers.empty()) {
        should_fit_to_viewport = true;
        update_board_extent();
        zoom_to_rect(visible_board_extent);
    }
}

//////////////////////////////////////////////////////////////////////

void gerber_viewer::zoom_to_rect(rect const &zoom_rect, double border_ratio)
{
    if(viewport_width == 0 || viewport_height == 0) {
        return;
    }
    double aspect_ratio = (double)viewport_width / viewport_height;
    rect new_rect = correct_aspect_ratio(aspect_ratio, zoom_rect, aspect_expand);
    vec2d mid = new_rect.mid_point();
    vec2d siz = new_rect.size().scale(border_ratio / 2);
    target_view_rect = { mid.subtract(siz), mid.add(siz) };
    source_view_rect = view_rect;
    target_view_time = std::chrono::high_resolution_clock::now() + std::chrono::milliseconds(zoom_lerp_time_ms);
    zoom_anim = true;
}

//////////////////////////////////////////////////////////////////////

void gerber_viewer::zoom_at_point(vec2d const &zoom_pos, double zoom_scale)
{
    if(view_rect.width() <= 0.0 || view_rect.height() <= 0.0) {
        return;
    }
    double const min_dimension = 0.00254;    // min view w/h is 2.54 microns (= 0.0001 inches = 0.1 thousandths)
    double const max_dimension = 10000.0;    // max view w/h is 10 meters

    vec2d bl = view_rect.min_pos.subtract(zoom_pos).multiply(zoom_scale).add(zoom_pos);
    vec2d tr = view_rect.max_pos.subtract(zoom_pos).multiply(zoom_scale).add(zoom_pos);

    vec2d size = tr.subtract(bl);

    double aspect_ratio = view_rect.width() / view_rect.height();

    if(size.x < min_dimension) {
        size.y = min_dimension / aspect_ratio;
    } else if(size.x > max_dimension) {
        size.y = max_dimension / aspect_ratio;
    } else if(size.y < min_dimension) {
        size.y = min_dimension;
    } else if(size.y > max_dimension) {
        size.y = max_dimension;
    }
    size.x = size.y * aspect_ratio;

    vec2d ratio = zoom_pos.subtract(view_rect.min_pos).divide(view_rect.size());
    bl = zoom_pos.subtract(size.multiply(ratio));
    tr = bl.add(size);
    view_rect = { bl, tr };
}

//////////////////////////////////////////////////////////////////////

void gerber_viewer::update_view_rect()
{
    if(zoom_anim) {

        set_active();

        auto lerp = [](double d) {
            double p = 10;
            double x = d;
            double x2 = pow(x, p - 1);
            double x1 = x2 * x;    // pow(x, p)
            return 1 - (p * x2 - (p - 1) * x1);
        };

        auto now = std::chrono::high_resolution_clock::now();
        auto remaining_ms = std::chrono::duration_cast<std::chrono::milliseconds>(target_view_time - now).count();
        if(remaining_ms < 1) {
            remaining_ms = 0;
        }
        double t = (double)remaining_ms / (double)zoom_lerp_time_ms;
        double d = lerp(t);
        vec2d dmin = target_view_rect.min_pos.subtract(source_view_rect.min_pos).scale(d);
        vec2d dmax = target_view_rect.max_pos.subtract(source_view_rect.max_pos).scale(d);
        view_rect = { source_view_rect.min_pos.add(dmin), source_view_rect.max_pos.add(dmax) };
        vec2d wv = viewport_pos_from_world_pos(view_rect.min_pos);
        vec2d tv = viewport_pos_from_world_pos(target_view_rect.min_pos);
        if(wv.subtract(tv).length() <= 1) {
            view_rect = target_view_rect;
            zoom_anim = false;
        }
    }
}

//////////////////////////////////////////////////////////////////////

void gerber_viewer::on_drop(int count, const char **paths)
{
    for(int i = 0; i < count; ++i) {
        add_gerber(settings::layer_t{ paths[i], "#ff00ff00", true, false, -1 });
    }
}

//////////////////////////////////////////////////////////////////////

void gerber_viewer::next_view()
{
    settings.board_view += 1;
    if(settings.board_view >= board_view_num_views) {
        settings.board_view = board_view_all;
    }
}

//////////////////////////////////////////////////////////////////////

void gerber_viewer::on_key(int key, int scancode, int action, int mods)
{
    set_active();
    if(action == ACTION_PRESS) {
        if(mods == 0) {
            switch(key) {
            case KEY_ESCAPE:
                set_should_close();
                break;
            case KEY_V:
                next_view();
                break;
            case KEY_F:
                fit_to_viewport();
                break;
            case KEY_X:
                settings.flip_x = !settings.flip_x;
                break;
            case KEY_Y:
                settings.flip_y = !settings.flip_y;
                break;
            case KEY_W:
                settings.wireframe = !settings.wireframe;
                break;
            case KEY_A:
                settings.show_axes = !settings.show_axes;
                break;
            case KEY_E:
                settings.show_extent = !settings.show_extent;
                break;
            default:
                break;
            }
        } else if(mods & KMOD_CTRL_FLAG) {
            switch(key) {
            case KEY_O:
                file_open();
                break;
            case KEY_S: {
                auto save_path = save_file_dialog("settings.json");
                if(save_path.has_value()) {
                    save_settings(save_path.value(), true);
                }
            } break;
            case KEY_L: {
                auto load_path = load_file_dialog();
                if(load_path.has_value()) {
                    load_settings(load_path.value());
                }
            } break;
            case KEY_COMMA:
                show_preferences = !show_preferences;
                break;
            default:
                break;
            }
        } else if(mods & KMOD_ALT_FLAG) {
            switch(key) {
            case KEY_LEFT_ALT:
            case KEY_RIGHT_ALT:
                measure_mode = true;
                set_cursor(crosshair_cursor);
                if(selected_layer != nullptr) {
                    selected_layer->drawer->clear_entity_flags(entity_flags_t::hovered);
                }
                set_mouse_mode(mouse_drag_none);
                break;
            default:
                break;
            }
        }
    } else if(action == ACTION_RELEASE) {
        switch(key) {
        case KEY_LEFT_ALT:
        case KEY_RIGHT_ALT:
            measure_mode = false;
            set_cursor(nullptr);
            break;
        default:
            break;
        }
    }
}

//////////////////////////////////////////////////////////////////////

void gerber_viewer::on_scroll(double xoffset, double yoffset)
{
    set_active();
    double scale_factor = (yoffset > 0) ? 0.9 : 1.1;
    zoom_at_point(world_pos_from_viewport_pos(mouse_pos), scale_factor);
}

//////////////////////////////////////////////////////////////////////

void gerber_viewer::on_mouse_button(int button, int action, int mods)
{
    set_active();

    switch(action) {
    case ACTION_PRESS:
        switch(button) {
        case MOUSE_BUTTON_LEFT:
            if(measure_mode) {
                // Start measuring (orthogonal to mouse_mode)
                measure_start_world = world_pos_from_viewport_pos(mouse_pos);
                measure_end_world = measure_start_world;
                measure_dragging = true;
                measure_line_visible = false;
            } else if((mods & KMOD_CTRL_FLAG) != 0) {
                set_mouse_mode(mouse_drag_zoom_select);
            } else {
                set_mouse_mode(mouse_drag_maybe_select);
            }
            break;
        case MOUSE_BUTTON_RIGHT:
            set_mouse_mode(mouse_drag_pan);
            break;
        case MOUSE_BUTTON_MIDDLE:
            set_mouse_mode(mouse_drag_zoom);
            break;
        default:
            break;
        }
        break;
    case ACTION_RELEASE:
        switch(button) {
        case MOUSE_BUTTON_LEFT:
            if(measure_dragging) {
                // Finalize measurement
                measure_end_world = world_pos_from_viewport_pos(mouse_pos);
                measure_line_visible = true;
                measure_dragging = false;
            } else if(mouse_mode == mouse_drag_zoom_select) {
                rect drag_rect_corrected = correct_aspect_ratio(viewport_rect.aspect_ratio(), drag_rect, aspect_expand);
                vec2d mn = drag_rect_corrected.min_pos;
                vec2d mx = drag_rect_corrected.max_pos;
                rect d = rect{ mn, mx }.normalize();
                if(d.width() > 2 && d.height() > 2) {
                    zoom_to_rect(world_rect_from_viewport_rect({ mn, mx }));
                    should_fit_to_viewport = false;
                }
                set_mouse_mode(mouse_drag_none);
            } else if(mouse_mode == mouse_drag_select && selected_layer != nullptr) {
                selected_layer->drawer->select_hovered_entities();
                set_mouse_mode(mouse_drag_none);
            } else {
                set_mouse_mode(mouse_drag_none);
            }
            break;
        case MOUSE_BUTTON_RIGHT:
            set_mouse_mode(mouse_drag_none);
            break;
        case MOUSE_BUTTON_MIDDLE:
            set_mouse_mode(mouse_drag_none);
            break;
        default:
            break;
        }
        break;
    default:
        break;
    }
}

//////////////////////////////////////////////////////////////////////

void gerber_viewer::on_mouse_move(double xpos, double ypos)
{
    // Wrap cursor to opposite edge when panning for infinite pan
    if(mouse_mode == mouse_drag_pan) {
        bool warped = false;
        double new_x = xpos;
        double new_y = ypos;

        if(xpos <= 0) {
            new_x = window_width - 2;
            warped = true;
        } else if(xpos >= window_width - 1) {
            new_x = 1;
            warped = true;
        }

        if(ypos <= 0) {
            new_y = window_height - 2;
            warped = true;
        } else if(ypos >= window_height - 1) {
            new_y = 1;
            warped = true;
        }

        if(warped) {
            set_cursor_pos(new_x, new_y);
            mouse_pos = { new_x - viewport_xpos, viewport_height - (new_y - viewport_ypos) };
            drag_mouse_start_pos = mouse_pos;
            prev_mouse_pos = mouse_pos;
            set_active();
            return;
        }
    }

    mouse_pos = { xpos - viewport_xpos, viewport_height - (ypos - viewport_ypos) };
    set_active();
}

//////////////////////////////////////////////////////////////////////

void gerber_viewer::handle_mouse()
{
    if(!prev_mouse_pos.equal(mouse_pos)) {

        world_mouse_pos = world_pos_from_viewport_pos(mouse_pos);

        prev_mouse_pos = mouse_pos;

        switch(mouse_mode) {

        case mouse_drag_pan: {
            vec2d new_mouse_pos = world_pos_from_viewport_pos(mouse_pos);
            vec2d old_mouse_pos = world_pos_from_viewport_pos(drag_mouse_start_pos);
            vec2d diff = new_mouse_pos.subtract(old_mouse_pos).negate();
            view_rect = view_rect.offset(diff);
            drag_mouse_start_pos = mouse_pos;
            should_fit_to_viewport = false;
        } break;

        case mouse_drag_zoom: {
            if(ignore_mouse_moves <= 0) {
                vec2d d = mouse_pos.subtract(drag_mouse_cur_pos);
                double factor = d.y * 0.01;
                factor = std::max(-0.25, std::min(factor, 0.25));
                zoom_at_point(mouse_world_pos, 1.0 - factor);
                should_fit_to_viewport = false;
            } else {
                ignore_mouse_moves -= 1;
            }
            drag_mouse_cur_pos = mouse_pos;
        } break;

        case mouse_drag_zoom_select: {
            drag_mouse_cur_pos = mouse_pos;
            if(drag_mouse_cur_pos.subtract(drag_mouse_start_pos).length() > 4) {
                drag_rect = rect{ drag_mouse_start_pos, drag_mouse_cur_pos }.normalize();
            }
        } break;

        case mouse_drag_maybe_select: {
            if(mouse_pos.subtract(drag_mouse_start_pos).length() > drag_select_offset_start_distance) {
                set_active_entity(nullptr);
                set_mouse_mode(mouse_drag_select);
                mouse_world_pos = world_pos_from_viewport_pos(mouse_pos);
            }
        } break;

        case mouse_drag_select: {
            drag_mouse_cur_pos = mouse_pos;
            drag_rect = rect{ drag_mouse_start_pos, drag_mouse_cur_pos };
            if(selected_layer != nullptr) {
                if(drag_rect.min_pos.x > drag_rect.max_pos.x) {
                    selected_layer->drawer->flag_touching_entities(
                        board_rect_from_viewport_rect(drag_rect), entity_flags_t::hovered | entity_flags_t::selected, entity_flags_t::hovered);
                } else {
                    selected_layer->drawer->flag_enclosed_entities(
                        board_rect_from_viewport_rect(drag_rect), entity_flags_t::hovered | entity_flags_t::selected, entity_flags_t::hovered);
                }
            }
        } break;

        default:
        case mouse_drag_none: {
            // Update measurement end point while dragging (not during zoom/pan)
            if(measure_dragging) {
                measure_end_world = world_pos_from_viewport_pos(mouse_pos);
            }
            // Just hovering, highlight entities under the mouse if selected_layer != nullptr
            if(selected_layer != nullptr && !measure_mode) {
                vec2d pos = board_pos_from_viewport_pos(mouse_pos);
                selected_layer->drawer->flag_entities_at_point(pos, entity_flags_t::hovered, entity_flags_t::hovered);
            }
        } break;
        }
    }
}


//////////////////////////////////////////////////////////////////////

void gerber_viewer::destroy_layer(gerber_layer *l)
{
    if(l != nullptr) {
        if(gpu_dev.gpu != nullptr) {
            l->gpu_resources.release(gpu_dev);
        }
        delete l;
    }
}

//////////////////////////////////////////////////////////////////////

void gerber_viewer::on_closed()
{
    if(init_complete) {
        bool should_save_files = pool.get_active_job_count(job_type_load_gerber) == 0;
        save_settings(config_path(app_name, settings_filename), should_save_files);
    }
    pool.shut_down();
    if(gpu_dev.gpu != nullptr) {
        SDL_WaitForGPUIdle(gpu_dev.gpu);
    }
    // after shut_down, all jobs are done, safe to release GPU resources and delete all layers
    for(auto *l : layers) {
        destroy_layer(l);
    }
    layers.clear();
    {
        std::lock_guard loaded_lock(loaded_mutex);
        for(auto *l : loaded_layers) {
            destroy_layer(l);
        }
        loaded_layers.clear();
    }
    NFD_Quit();
    if(crosshair_cursor != nullptr) {
        SDL_DestroyCursor(crosshair_cursor);
        crosshair_cursor = nullptr;
    }
    menu_bar.shutdown();
    gpu_window::on_closed();
    gpu_dev.release_buffer(gpu_quad_vbo);
    gpu_quad_vbo = nullptr;
    gpu_dev.release_buffer(gpu_overlay_vbo);
    gpu_overlay_vbo = nullptr;
    if(gpu_overlay_transfer != nullptr && gpu_dev.gpu != nullptr) {
        SDL_ReleaseGPUTransferBuffer(gpu_dev.gpu, gpu_overlay_transfer);
        gpu_overlay_transfer = nullptr;
    }
    gpu_render_target.cleanup(gpu_dev);
    gpu_pipelines.cleanup(gpu_dev);
    gpu_dev.shutdown();
}

//////////////////////////////////////////////////////////////////////

void gerber_viewer::load_settings(std::filesystem::path const &path)
{
    if(settings.load(path)) {
        LOG_DEBUG("Settings loaded...");
        settings.board_view = std::clamp(settings.board_view, 0, board_view_num_views - 1);
        settings.tesselation_quality = std::clamp(settings.tesselation_quality, 0, static_cast<int>(tesselation_quality::num_qualities) - 1);
        settings.units = (settings.units == settings::units_inch) ? settings::units_inch : settings::units_mm;
        settings.theme = std::clamp(settings.theme, static_cast<int>(settings::theme_system), static_cast<int>(settings::theme_light));
        settings.multisamples = std::clamp(settings.multisamples, 1, 8);
        apply_language();
        apply_theme();
        window_state.width = settings.window_width;
        window_state.height = settings.window_height;
        window_state.x = settings.window_xpos;
        window_state.y = settings.window_ypos;
        window_state.isMaximized = settings.window_maximized;
        for(auto const &layer : settings.files) {
            add_gerber(layer);
        }
    }
}

//////////////////////////////////////////////////////////////////////

void gerber_viewer::on_window_size(int w, int h)
{
    gpu_window::on_window_size(w, h);
    window_width = w;
    window_height = h;
}

//////////////////////////////////////////////////////////////////////

void gerber_viewer::on_window_refresh()
{
    gpu_window::on_window_refresh();
    if(frames == 0) {
        return;    // needs a proper first frame before refresh renders
    }
    on_frame();
    if(should_fit_to_viewport) {
        view_rect = target_view_rect;
    }
}

//////////////////////////////////////////////////////////////////////

void gerber_viewer::on_window_focus(int focused)
{
    gpu_window::on_window_focus(focused);
    if(focused == 0) {
        measure_mode = false;
        measure_dragging = false;
        set_cursor(nullptr);
        set_mouse_mode(mouse_drag_none);
    }
}

//////////////////////////////////////////////////////////////////////

void gerber_viewer::close_all_layers()
{
    LOG_INFO("CLOSE ALL");
    set_active_entity(nullptr);
    select_layer(nullptr);
    layers.remove_if([this](gerber_layer *l) {
        if(l->job_count.load(std::memory_order_acquire) == 0) {
            destroy_layer(l);
            return true;
        }
        l->marked_for_deletion = true;
        return false;
    });
}

//////////////////////////////////////////////////////////////////////

gerber_layer *gerber_viewer::get_outline_layer() const
{
    for(auto *l : layers) {
        if(l->is_outline_layer) {
            return l;
        }
    }
    return nullptr;
}

//////////////////////////////////////////////////////////////////////

bool gerber_viewer::layer_is_visible(gerber_layer const *layer) const
{
    if(layer->marked_for_deletion) {
        return false;
    }
    if(selected_layer != nullptr && isolate_selected_layer) {
        return layer == selected_layer;
    }
    if(!layer->visible) {
        return false;
    }
    if(settings.board_view == board_view_bottom && !is_bottom_layer(layer->layer_order)) {
        return false;
    }
    if(settings.board_view == board_view_top && !is_top_layer(layer->layer_order)) {
        return false;
    }
    return true;
}

//////////////////////////////////////////////////////////////////////

void gerber_viewer::save_settings(std::filesystem::path const &path, bool save_files)
{
    LOG_INFO("save settings");
    window_state = get_window_state();
    settings.window_width = window_state.width;
    settings.window_height = window_state.height;
    settings.window_xpos = window_state.x;
    settings.window_ypos = window_state.y;
    settings.window_maximized = window_state.isMaximized;

    if(save_files) {
        LOG_INFO("saving files:");
        settings.files.clear();
        int index = 1;
        for(auto it = layers.crbegin(); it != layers.crend(); ++it) {
            gerber_layer *layer = *it;
            if(layer->is_valid()) {
                settings.files.emplace_back(layer->filename(), gpu::color_to_string(layer->fill_color), layer->visible, layer->invert, index);
                LOG_INFO("> {}", layer->filename());
                index += 1;
            }
        }
    }
    settings.save(path);
}

//////////////////////////////////////////////////////////////////////

void gerber_viewer::set_mouse_mode(mouse_drag_action action)
{
    switch(action) {

    case mouse_drag_none:
        set_input_mode_cursor_normal();
        set_cursor(measure_mode ? crosshair_cursor : nullptr);
        break;

    case mouse_drag_pan:
        drag_mouse_start_pos = mouse_pos;
        zoom_anim = false;
        break;

    case mouse_drag_zoom:
        zoom_anim = false;
        set_input_mode_cursor_disabled();
        mouse_world_pos = world_pos_from_viewport_pos(mouse_pos);
        drag_mouse_cur_pos = mouse_pos;
        drag_mouse_start_pos = mouse_pos;
        // ignore the next 2 mouse moves because sometimes they are kind of
        // random, something to do with cursor mode switching
        ignore_mouse_moves = 2;
        break;

    case mouse_drag_zoom_select:
        zoom_anim = false;
        drag_mouse_start_pos = mouse_pos;
        drag_rect = {};
        break;

    case mouse_drag_maybe_select: {
        zoom_anim = false;
        drag_mouse_start_pos = mouse_pos;
        if(selected_layer != nullptr) {
            std::vector<int> entity_indices;
            mouse_world_pos = board_pos_from_viewport_pos(mouse_pos);
            selected_layer->drawer->find_entities_at_point(mouse_world_pos, entity_indices);
            if(entity_indices != active_entities) {
                active_entity_index = 0;
            }
            active_entities = entity_indices;
            active_entity = nullptr;
            selected_layer->drawer->clear_entity_flags(entity_flags_t::all_select);
            if(!active_entities.empty()) {
                if(active_entity_index < (int)active_entities.size()) {
                    tesselator_entity &e = selected_layer->drawer->entities[active_entities[active_entity_index]];
                    set_active_entity(&e);
                } else {
                    active_entity = nullptr;
                }
                active_entity_index = (active_entity_index + 1) % (active_entities.size() + 1);
                for(int i : entity_indices) {
                    selected_layer->drawer->entities[i].flags |= entity_flags_t::hovered;
                }
            }
        }
    } break;

    case mouse_drag_select:
        zoom_anim = false;
        drag_mouse_cur_pos = mouse_pos;
        drag_rect = rect{ drag_mouse_start_pos, drag_mouse_cur_pos };
        break;
    }

    mouse_mode = action;
}

//////////////////////////////////////////////////////////////////////

bool gerber_viewer::on_init()
{

#ifdef WIN32
    HICON hIcon = LoadIcon(GetModuleHandle(nullptr), MAKEINTRESOURCE(1));
    if(hIcon) {
        HWND hwnd = (HWND)get_native_window_handle();
        if(hwnd) {
            SendMessage(hwnd, WM_SETICON, ICON_SMALL2, (LPARAM)hIcon);
            SendMessage(hwnd, WM_SETICON, ICON_SMALL, (LPARAM)hIcon);
            SendMessage(hwnd, WM_SETICON, ICON_BIG, (LPARAM)hIcon);
        }
    }
#endif

    pool.start_workers();

    NFD_Init();

    get_window_size(&window_width, &window_height);
    window_size.x = window_width;
    window_size.y = window_height;
    viewport_rect = { { 0, 0 }, { (double)window_width, (double)window_height } };
    view_rect = viewport_rect;
    viewport_size = viewport_rect.size();

    if(!gpu_dev.init(window)) {
        LOG_ERROR("GPU device init failed");
        return false;
    }

    SDL_GPUTextureFormat swapchain_format = SDL_GetGPUSwapchainTextureFormat(gpu_dev.gpu, window);

    if(!gpu_pipelines.init(gpu_dev, swapchain_format, SDL_GPU_SAMPLECOUNT_1)) {
        LOG_ERROR("GPU pipeline init failed");
        gpu_dev.shutdown();
        return false;
    }

    // Initialize ImGui backends
    ImGui_ImplSDL3_InitForOther(window);

    ImGui_ImplSDLGPU3_InitInfo imgui_gpu_info{};
    imgui_gpu_info.Device = gpu_dev.gpu;
    imgui_gpu_info.ColorTargetFormat = swapchain_format;
    imgui_gpu_info.MSAASamples = SDL_GPU_SAMPLECOUNT_1;
    ImGui_ImplSDLGPU3_Init(&imgui_gpu_info);
    imgui_backends_initialized = true;

    crosshair_cursor = create_system_cursor(SDL_SYSTEM_CURSOR_CROSSHAIR);

    {
        // Query max supported MSAA for our RT format
        max_multisamples = 1;
        SDL_GPUSampleCount test_counts[] = { SDL_GPU_SAMPLECOUNT_2, SDL_GPU_SAMPLECOUNT_4, SDL_GPU_SAMPLECOUNT_8 };
        int test_values[] = { 2, 4, 8 };
        for(int i = 0; i < 3; ++i) {
            if(SDL_GPUTextureSupportsSampleCount(gpu_dev.gpu, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, test_counts[i])) {
                max_multisamples = test_values[i];
            }
        }
    }

    LOG_INFO("MAX Multisamples: {}", max_multisamples);

    load_settings(config_path(app_name, settings_filename));

    if(settings.multisamples > max_multisamples) {
        settings.multisamples = max_multisamples;
    }

    i18n::init(settings.language);
    apply_theme();
    request_font_reload(std::string(i18n::current_locale()), current_dark_mode);
    menu_bar.init(window, build_menu_spec(), current_dark_mode, settings.theme);

    return true;
}

//////////////////////////////////////////////////////////////////////

void gerber_viewer::file_open()
{
    const nfdpathset_t *paths;
    nfdopendialogu8args_t args{};
    nfdresult_t result = NFD_OpenDialogMultipleU8_With(&paths, &args);
    switch(result) {
    case NFD_OKAY: {
        nfdpathsetsize_t path_count;
        if(NFD_PathSet_GetCount(paths, &path_count) == NFD_OKAY) {
            for(nfdpathsetsize_t i = 0; i < path_count; ++i) {
                nfdu8char_t *outPath;
                if(NFD_PathSet_GetPath(paths, i, &outPath) == NFD_OKAY) {
                    next_layer_color += 1;
                    next_layer_color %= std::size(layer_colors);
                    // index -1 means try to determine from layer classification
                    add_gerber(settings::layer_t{ outPath, gpu::colorf4(layer_colors[next_layer_color]).to_string(), true, false, -1 });
                    NFD_PathSet_FreePathU8(outPath);
                }
            }
        }
        NFD_PathSet_Free(paths);
    } break;
    case NFD_CANCEL:
        LOG_DEBUG("Cancelled");
        break;
    default:
        LOG_ERROR("Error: {}", NFD_GetError());
        break;
    }
}

//////////////////////////////////////////////////////////////////////

std::expected<std::filesystem::path, std::error_code> gerber_viewer::save_file_dialog(char const *filename)
{
    nfdu8char_t *path{ nullptr };
    nfdresult_t result = NFD_SaveDialogU8(&path, nullptr, 0, nullptr, filename);
    switch(result) {
    case NFD_OKAY: {
        std::filesystem::path result_path = path_from_utf8(path);
        NFD_FreePathU8(path);
        return result_path;
    }
    case NFD_CANCEL:
        LOG_DEBUG("Cancelled");
        return std::unexpected(std::make_error_code(std::errc::operation_canceled));
    default:
        LOG_ERROR("Error: {}", NFD_GetError());
        break;
    }
    return std::unexpected(std::make_error_code(std::errc::io_error));
}

//////////////////////////////////////////////////////////////////////

std::expected<std::filesystem::path, std::error_code> gerber_viewer::load_file_dialog()
{
    nfdu8char_t *path{ nullptr };
    nfdresult_t result = NFD_OpenDialogU8(&path, nullptr, 0, nullptr);
    switch(result) {
    case NFD_OKAY: {
        std::filesystem::path result_path = path_from_utf8(path);
        NFD_FreePathU8(path);
        return result_path;
    }
    case NFD_CANCEL:
        LOG_DEBUG("Cancelled");
        return std::unexpected(std::make_error_code(std::errc::operation_canceled));
    default:
        LOG_ERROR("Error: {}", NFD_GetError());
        break;
    }
    return std::unexpected(std::make_error_code(std::errc::io_error));
}

//////////////////////////////////////////////////////////////////////

void gerber_viewer::select_layer(gerber_layer *layer)
{
    if(selected_layer != nullptr) {
        selected_layer->drawer->clear_entity_flags(entity_flags_t::all_select);
    }
    if(layer != selected_layer) {
        active_entity = nullptr;
    }
    selected_layer = layer;
    if(selected_layer == nullptr) {
        isolate_selected_layer = false;
    }
}

//////////////////////////////////////////////////////////////////////
// It's annoying that we retesselate the layer when all we want is
// to generate the mask...

void gerber_viewer::tesselate_layer(gerber_layer *layer, tesselation_options_t options)
{
    if(layer == nullptr) {
        return;
    }
    bool force_outline = (options & tesselation_options_force_outline) != 0;
    bool is_outline = force_outline || layer->is_outline_layer;

    // Snapshot selection flags on the main thread so the worker never races with gpu_render()
    std::vector<uint8_t> saved_select_flags;
    if(layer->drawer != nullptr) {
        size_t max_id = layer->drawer->entity_flags.size();
        for(auto const &e : layer->drawer->entities) {
            int id = e.entity_id();
            if(id >= 0 && static_cast<size_t>(id) + 1 > max_id) {
                max_id = static_cast<size_t>(id) + 1;
            }
        }
        saved_select_flags.assign(max_id, 0);
        for(auto const &e : layer->drawer->entities) {
            int id = e.entity_id();
            if(id >= 0 && static_cast<size_t>(id) < saved_select_flags.size()) {
                saved_select_flags[id] = static_cast<uint8_t>(e.flags & entity_flags_t::all_select);
            }
        }
    }

    layer_job_guard guard(layer);

    pool.add_job(job_type_tesselate, [this, layer, is_outline, saved_select_flags = std::move(saved_select_flags), guard = std::move(guard)](std::stop_token st) {
        if(st.stop_requested()) {
            return;
        }

        int d;
        {
            std::lock_guard l(layer_drawer_mutex);
            if(layer->retesselating) {
                return;
            }
            d = 1 - layer->current_drawer;
            layer->retesselating = true;
        }
        auto clear_retesselating = gerber_util::deferrer << [this, layer] {
            std::lock_guard l(layer_drawer_mutex);
            layer->retesselating = false;
        };

        gerber_drawer *other_drawer = &layer->drawers[d];
        other_drawer->set_gerber(&layer->file);
        if(st.stop_requested()) {
            return;
        }
        if(is_outline) {
            other_drawer->create_mask();
        }
        for(auto &e : other_drawer->entities) {
            int id = e.entity_id();
            if(id >= 0 && static_cast<size_t>(id) < saved_select_flags.size()) {
                e.flags = (e.flags & ~entity_flags_t::all_select) | (saved_select_flags[id] & entity_flags_t::all_select);
            }
        }
        {
            std::lock_guard l(layer_drawer_mutex);
            layer->current_drawer = d;
        }
    });
}

//////////////////////////////////////////////////////////////////////

void gerber_viewer::load_gerber(settings::layer_t const &layer_to_load, std::stop_token st)
{
    if(st.stop_requested()) {
        return;
    }

    auto layer = std::make_unique<gerber_layer>();
    layer->init();
    gerber_lib::gerber_error_code err = layer->file.parse_file(layer_to_load.filename.c_str());
    if(err != gerber_lib::ok) {
        LOG_ERROR("Error loading {} ({})", layer_to_load.filename, gerber_lib::get_error_text(err));
        return;
    }

    if(st.stop_requested()) {
        return;
    }

    gerber_lib::gerber_file &g = layer->file;
    layer->index = layer_to_load.index;
    layer->name = utf8_from_path(path_from_utf8(g.filename).filename());
    layer->visible = layer_to_load.visible;
    layer->clear_color = gpu::colors::black;
    layer->drawer = &layer->drawers[0];

    layer_defaults_t d = get_defaults_for_layer_type(g.layer_type);
    if(layer->index == -1) {
        layer->index = g.layer_type;
        LOG_DEBUG("{}:{} ({})", layer->name, g.image.info.polarity, d.is_inverted);
        if(g.image.info.polarity == gerber_lib::polarity_unspecified) {
            layer->invert = d.is_inverted;
        } else {
            layer->invert = g.image.info.polarity == gerber_lib::polarity_negative;
        }
        layer->fill_color = d.color;
    } else {
        layer->invert = layer_to_load.inverted;
        layer->fill_color = gpu::color_from_string(layer_to_load.color);
    }
    int prev = next_index.load(std::memory_order_relaxed);
    while(layer->index + 1 > prev && !next_index.compare_exchange_weak(prev, layer->index + 1, std::memory_order_relaxed)) {
    }
    layer->layer_order = d.layer_order;

    LOG_DEBUG("Finished loading {}, \"{}\"", layer->index, layer_to_load.filename);

    using namespace gerber_lib;
    auto layer_type = layer->layer_type();
    bool const is_outline_candidate = is_layer_type(layer_type, layer::type_t::board) || is_layer_type(layer_type, layer::type_t::outline);
    layer->drawer->set_gerber(&layer->file);
    LOG_DEBUG("Built GPU geometry ({}:{}) {}", layer_type_name(layer_type), is_outline_candidate, layer->filename());

    if(st.stop_requested()) {
        return;
    }

    if(is_outline_candidate) {
        layer->drawer->create_mask();
    }

    if(st.stop_requested()) {
        return;
    }

    // Hand off the completed layer to the main thread and wake the event loop
    {
        std::lock_guard loaded_lock(loaded_mutex);
        loaded_layers.push_back(layer.release());
    }
    SDL_Event e{};
    e.type = SDL_EVENT_USER;
    SDL_PushEvent(&e);
}

//////////////////////////////////////////////////////////////////////

void gerber_viewer::add_gerber(settings::layer_t const &layer)
{
    settings::layer_t l = layer;
    pool.add_job(job_type_load_gerber, [l, this](std::stop_token st) { load_gerber(l, st); });
}

//////////////////////////////////////////////////////////////////////

void gerber_viewer::set_active_entity(tesselator_entity *entity)
{
    if(active_entity != nullptr) {
        active_entity->flags &= ~entity_flags_t::active;
    }
    active_entity = entity;
    if(active_entity == nullptr) {
        active_entity_info.clear();
        return;
    }
    active_entity->flags |= entity_flags_t::active;
    using namespace gerber_lib;

    auto &info = active_entity_info;
    info.clear();

    gerber_net *net = active_entity->net;
    if(net == nullptr) {
        return;
    }
    gerber_level *level = net->level;
    gerber_aperture *aperture = nullptr;

    double scale = 1.0;
    char const *units = "mm";
    if(settings.units == settings::units_inch) {
        scale = 1.0 / 25.4;
        units = "in";
    }

    auto coord = [&](double v) { return v * scale; };

    // Look up aperture
    if(net->aperture != 0 && selected_layer != nullptr) {
        auto it = selected_layer->file.image.apertures.find(net->aperture);
        if(it != selected_layer->file.image.apertures.end()) {
            aperture = it->second;
        }
    }

    // Find source line number from the entity list
    int entity_index = active_entity->entity_id();
    int source_line = 0;
    if(selected_layer != nullptr && entity_index >= 0 && entity_index < (int)selected_layer->file.entities.size()) {
        source_line = selected_layer->file.entities[entity_index].line_number_begin;
    }

    // Entity ID + source line
    if(source_line > 0) {
        info.emplace_back(i18n::tr("info.entity.entity"), i18n::tr_fmt("info.entity.id_with_line", net->entity_id, source_line));
    } else {
        info.emplace_back(i18n::tr("info.entity.entity"), std::format("{}", net->entity_id));
    }

    // Type
    {
        std::string type_str;
        switch(net->aperture_state) {
        case aperture_state_flash:
            type_str = i18n::tr("info.entity.type.flash");
            break;
        case aperture_state_on:
            switch(net->interpolation_method) {
            case interpolation_linear: type_str = i18n::tr("info.entity.type.linear"); break;
            case interpolation_clockwise_circular: type_str = i18n::tr("info.entity.type.arc_cw"); break;
            case interpolation_counterclockwise_circular: type_str = i18n::tr("info.entity.type.arc_ccw"); break;
            case interpolation_region_start:
                type_str = i18n::tr_fmt("info.entity.type.region", net->num_region_points, active_entity->num_contours);
                break;
            default: type_str = i18n::tr("info.entity.type.draw"); break;
            }
            break;
        case aperture_state_off: type_str = i18n::tr("info.entity.type.move"); break;
        }
        info.emplace_back(i18n::tr("info.entity.type"), std::move(type_str));
    }

    // Aperture
    if(aperture != nullptr) {
        if(aperture->aperture_type >= aperture_type_macro && aperture->aperture_macro != nullptr) {
            info.emplace_back(i18n::tr("info.entity.aperture"),
                              i18n::tr_fmt("info.aperture.macro", net->aperture, aperture->aperture_macro->name));
        } else {
            std::string ap_desc = localized_aperture_description(*aperture, scale, units);
            info.emplace_back(i18n::tr("info.entity.aperture"), std::format("D{} {}", net->aperture, ap_desc));
        }
    }

    // Position/geometry details
    switch(net->aperture_state) {
    case aperture_state_flash:
        info.emplace_back(i18n::tr("info.entity.position"), std::format("({:.4f}, {:.4f}) {}", coord(net->end.x), coord(net->end.y), units));
        break;

    case aperture_state_on:
        if(net->interpolation_method == interpolation_linear) {
            double dx = net->end.x - net->start.x;
            double dy = net->end.y - net->start.y;
            double len = std::sqrt(dx * dx + dy * dy);
            info.emplace_back(i18n::tr("info.entity.from"), std::format("({:.4f}, {:.4f}) {}", coord(net->start.x), coord(net->start.y), units));
            info.emplace_back(i18n::tr("info.entity.to"), std::format("({:.4f}, {:.4f}) {}", coord(net->end.x), coord(net->end.y), units));
            info.emplace_back(i18n::tr("info.entity.length"), std::format("{:.4f} {}", coord(len), units));
        } else if(net->interpolation_method == interpolation_clockwise_circular ||
                  net->interpolation_method == interpolation_counterclockwise_circular) {
            auto const &arc = net->circle_segment;
            double radius = arc.size.x / 2.0;
            info.emplace_back(i18n::tr("info.entity.center"), std::format("({:.4f}, {:.4f}) {}", coord(arc.pos.x), coord(arc.pos.y), units));
            info.emplace_back(i18n::tr("info.entity.radius"), std::format("{:.4f} {}", coord(radius), units));
            info.emplace_back(i18n::tr("info.entity.angles"),
                              i18n::tr_fmt("info.entity.angles_fmt", arc.start_angle, arc.end_angle, arc.sweep_angle()));
        }
        break;

    default:
        break;
    }

    // Polarity
    char const *polarity_str = i18n::tr("info.entity.polarity.dark");
    if(level != nullptr && (level->polarity == polarity_clear || level->polarity == polarity_negative)) {
        polarity_str = i18n::tr("info.entity.polarity.clear");
    }
    info.emplace_back(i18n::tr("info.entity.polarity"), polarity_str);

    // Bounding box (from parsed gerber data, not tesselation)
    rect const &bb = net->bounding_box;
    if(!bb.is_empty_rect()) {
        info.emplace_back(i18n::tr("info.entity.bounds"), std::format("{:.4f} x {:.4f} {}", coord(bb.width()), coord(bb.height()), units));
    }
}

//////////////////////////////////////////////////////////////////////

void gerber_viewer::export_stl(std::filesystem::path filepath, gerber_layer *l, rect board_ext)
{
    gerber_layer *outline_layer{ nullptr };
    if(l->invert) {
        for(auto const layer : layers) {
            if(outline_layer == nullptr && layer->is_outline_layer && layer->got_mask) {
                outline_layer = layer;
                break;
            }
        }
    }
    bool const invert = l->invert;
    tesselation_quality_t const quality = settings.tesselation_quality;
    layer_job_guard layer_guard(l);
    layer_job_guard outline_guard(outline_layer);

    pool.add_job(job_type_export, [filepath, l, outline_layer, board_ext, invert, quality, layer_guard = std::move(layer_guard),
                                   outline_guard = std::move(outline_guard)](std::stop_token st) {
        if(st.stop_requested()) {
            return;
        }
        LOG_CONTEXT("export", debug);
        LOG_INFO("Export {} as {}", l->name, utf8_from_path(filepath));
        gerber_3d::gpu_3d_drawer drawer;
        drawer.init();
        drawer.tesselation_quality = quality;
        drawer.set_gerber(&l->file);
        if(invert) {
            using namespace Clipper2Lib;
            Paths64 openings = PolyTreeToPaths64(drawer.resolved_tree);
            Paths64 outline;
            if(outline_layer != nullptr) {
                // resolve outline layer with fine arc tessellation to get clean board shape
                gerber_3d::gpu_3d_drawer outline_drawer;
                outline_drawer.init();
                outline_drawer.tesselation_quality = quality;
                outline_drawer.set_gerber(&outline_layer->file);
                // take only outer contours (top-level children), not holes
                for(auto const &child : outline_drawer.resolved_tree) {
                    outline.push_back(child->Polygon());
                }
            } else {
                int64_t S = gerber_3d::gpu_3d_drawer::CLIPPER_SCALE;
                outline.push_back({
                    {static_cast<int64_t>(board_ext.min_pos.x * S), static_cast<int64_t>(board_ext.min_pos.y * S)},
                    {static_cast<int64_t>(board_ext.max_pos.x * S), static_cast<int64_t>(board_ext.min_pos.y * S)},
                    {static_cast<int64_t>(board_ext.max_pos.x * S), static_cast<int64_t>(board_ext.max_pos.y * S)},
                    {static_cast<int64_t>(board_ext.min_pos.x * S), static_cast<int64_t>(board_ext.max_pos.y * S)}
                });
            }
            Clipper64 clipper;
            clipper.AddSubject(outline);
            clipper.AddClip(openings);
            drawer.resolved_tree.Clear();
            clipper.Execute(ClipType::Difference, FillRule::NonZero, drawer.resolved_tree);
        }
        drawer.extrude(0.035);
        drawer.export_stl(filepath);
        LOG_INFO("Completed export to {}", utf8_from_path(filepath));
    });
}

//////////////////////////////////////////////////////////////////////

void gerber_viewer::on_system_theme_changed()
{
    if(settings.theme == settings::theme_system) {
        apply_theme();
        set_active();
    }
}

//////////////////////////////////////////////////////////////////////

void gerber_viewer::on_display_scale_changed()
{
    apply_theme();
    set_active();
}

//////////////////////////////////////////////////////////////////////

void gerber_viewer::apply_theme()
{
    bool prev_dark_mode = current_dark_mode;
    current_dark_mode = ui_theme::resolve_is_dark(settings.theme);
    ui_theme::apply_imgui_theme(current_dark_mode, get_ui_scale());
    menu_bar.set_theme(current_dark_mode, settings.theme);
    if(init_complete && current_dark_mode != prev_dark_mode) {
        request_font_reload(std::string(i18n::current_locale()), current_dark_mode);
    }
}

//////////////////////////////////////////////////////////////////////

void gerber_viewer::apply_language()
{
    bool changed = i18n::set_locale(settings.language);
    if(changed) {
        request_font_reload(std::string(i18n::current_locale()), current_dark_mode);
    }
    set_active_entity(active_entity);
    if(menu_bar.is_native()) {
        menu_bar.sync(build_menu_spec());
    }
    set_active();
}

//////////////////////////////////////////////////////////////////////

ui_menu::menu_bar_spec gerber_viewer::build_menu_spec() const
{
    using ui_menu::item;
    ui_menu::menu_bar_spec spec{};
    spec.app_name = app_friendly_name;
    spec.preferences_cmd_id = cmd_preferences;
    spec.quit_cmd_id = cmd_exit;
    spec.macos.about = i18n::tr_fmt("macos.about", app_friendly_name);
    spec.macos.settings = i18n::tr("macos.settings");
    spec.macos.hide = i18n::tr_fmt("macos.hide", app_friendly_name);
    spec.macos.hide_others = i18n::tr("macos.hide_others");
    spec.macos.show_all = i18n::tr("macos.show_all");
    spec.macos.quit = i18n::tr_fmt("macos.quit", app_friendly_name);
    spec.macos.window = i18n::tr("macos.window");
    spec.macos.minimize = i18n::tr("macos.minimize");
    spec.macos.zoom = i18n::tr("macos.zoom");
    spec.macos.bring_all_to_front = i18n::tr("macos.bring_all_to_front");

    bool const has_layers = !layers.empty();

    std::vector<item> file_items;
    file_items.push_back(item::make_action(cmd_open, i18n::tr("menu.file.open"), "Ctrl+O"));
    file_items.push_back(item::make_separator());
    file_items.push_back(item::make_action(cmd_save_settings, i18n::tr("menu.file.save_settings"), "Ctrl+S"));
    file_items.push_back(item::make_action(cmd_load_settings, i18n::tr("menu.file.load_settings"), "Ctrl+L"));
    file_items.push_back(item::make_separator());
    file_items.push_back(item::make_action(cmd_close_all, i18n::tr("menu.file.close_all"), "", has_layers));
    file_items.push_back(item::make_separator());
    file_items.push_back(item::make_action(cmd_preferences, i18n::tr("menu.file.preferences"), "Ctrl+,", true, true));
    file_items.push_back(item::make_separator());
    file_items.push_back(item::make_action(cmd_exit, i18n::tr("menu.file.exit"), "Esc", true, true));

    std::vector<item> msaa_items;
    int const msaa_options[] = { 1, 2, 4, 8 };
    int const msaa_cmds[] = { cmd_msaa_1, cmd_msaa_2, cmd_msaa_4, cmd_msaa_8 };
    for(int i = 0; i < 4; ++i) {
        if(msaa_options[i] <= max_multisamples) {
            msaa_items.push_back(item::make_radio(msaa_cmds[i], std::format("{}x", msaa_options[i]), settings.multisamples == msaa_options[i]));
        }
    }

    std::vector<item> lang_items;
    bool const is_system_lang = settings.language.empty() || settings.language == "system";
    lang_items.push_back(item::make_radio(cmd_lang_system, i18n::tr("menu.view.language.system"), is_system_lang));
    lang_items.push_back(item::make_separator());
    auto locales = i18n::supported_locales();
    for(size_t i = 0; i < locales.size(); ++i) {
        bool selected = !is_system_lang && settings.language == locales[i].code;
        lang_items.push_back(item::make_radio(cmd_lang_base + static_cast<int>(i), locales[i].native_name, selected));
    }

    std::vector<item> view_items;
    view_items.push_back(item::make_action(cmd_fit, i18n::tr("menu.view.fit"), "F", has_layers));
    view_items.push_back(item::make_separator());
    view_items.push_back(item::make_submenu(i18n::tr("menu.view.board_side"), {
        item::make_radio(cmd_view_all, i18n::tr("menu.view.board_side.all"), settings.board_view == board_view_all),
        item::make_radio(cmd_view_front, i18n::tr("menu.view.board_side.front"), settings.board_view == board_view_top),
        item::make_radio(cmd_view_back, i18n::tr("menu.view.board_side.back"), settings.board_view == board_view_bottom),
    }));
    view_items.push_back(item::make_checkbox(cmd_flip_x, i18n::tr("menu.view.flip_x"), settings.flip_x, "X"));
    view_items.push_back(item::make_checkbox(cmd_flip_y, i18n::tr("menu.view.flip_y"), settings.flip_y, "Y"));
    view_items.push_back(item::make_separator());
    view_items.push_back(item::make_checkbox(cmd_wireframe, i18n::tr("menu.view.wireframe"), settings.wireframe, "W"));
    view_items.push_back(item::make_checkbox(cmd_show_axes, i18n::tr("menu.view.show_axes"), settings.show_axes, "A"));
    view_items.push_back(item::make_checkbox(cmd_show_extent, i18n::tr("menu.view.show_extent"), settings.show_extent, "E"));
    view_items.push_back(item::make_checkbox(cmd_toolbar, i18n::tr("menu.view.toolbar"), settings.view_toolbar));
    view_items.push_back(item::make_separator());
    view_items.push_back(item::make_submenu(i18n::tr("menu.view.units"), {
        item::make_radio(cmd_units_mm, i18n::tr("menu.view.units.mm"), settings.units == settings::units_mm),
        item::make_radio(cmd_units_inch, i18n::tr("menu.view.units.inch"), settings.units == settings::units_inch),
    }));
    view_items.push_back(item::make_submenu(i18n::tr("menu.view.anti_aliasing"), std::move(msaa_items)));
    view_items.push_back(item::make_submenu(i18n::tr("menu.view.theme"), {
        item::make_radio(cmd_theme_system, i18n::tr("menu.view.theme.system"), settings.theme == settings::theme_system),
        item::make_radio(cmd_theme_dark, i18n::tr("menu.view.theme.dark"), settings.theme == settings::theme_dark),
        item::make_radio(cmd_theme_light, i18n::tr("menu.view.theme.light"), settings.theme == settings::theme_light),
    }));
    view_items.push_back(item::make_submenu(i18n::tr("menu.view.language"), std::move(lang_items)));

    spec.menus.push_back(item::make_submenu(i18n::tr("menu.file"), std::move(file_items)));
    spec.menus.push_back(item::make_submenu(i18n::tr("menu.view"), std::move(view_items)));
    return spec;
}

//////////////////////////////////////////////////////////////////////

void gerber_viewer::handle_menu_command(int cmd_id)
{
    set_active();
    switch(cmd_id) {
    case cmd_open:
        file_open();
        break;
    case cmd_save_settings: {
        auto save_path = save_file_dialog("settings.json");
        if(save_path.has_value()) {
            save_settings(save_path.value(), true);
        }
    } break;
    case cmd_load_settings: {
        auto load_path = load_file_dialog();
        if(load_path.has_value()) {
            load_settings(load_path.value());
        }
    } break;
    case cmd_close_all:
        if(!layers.empty()) {
            open_close_all_popup = true;
        }
        break;
    case cmd_preferences:
        show_preferences = !show_preferences;
        break;
    case cmd_exit:
        set_should_close();
        break;
    case cmd_fit:
        if(!layers.empty()) {
            fit_to_viewport();
        }
        break;
    case cmd_flip_x:
        settings.flip_x = !settings.flip_x;
        break;
    case cmd_flip_y:
        settings.flip_y = !settings.flip_y;
        break;
    case cmd_toolbar:
        settings.view_toolbar = !settings.view_toolbar;
        break;
    case cmd_wireframe:
        settings.wireframe = !settings.wireframe;
        break;
    case cmd_show_axes:
        settings.show_axes = !settings.show_axes;
        break;
    case cmd_show_extent:
        settings.show_extent = !settings.show_extent;
        break;
    case cmd_view_all:
        settings.board_view = board_view_all;
        isolate_selected_layer = false;
        break;
    case cmd_view_front:
        settings.board_view = board_view_top;
        isolate_selected_layer = false;
        break;
    case cmd_view_back:
        settings.board_view = board_view_bottom;
        isolate_selected_layer = false;
        break;
    case cmd_units_mm:
        settings.units = settings::units_mm;
        set_active_entity(active_entity);
        break;
    case cmd_units_inch:
        settings.units = settings::units_inch;
        set_active_entity(active_entity);
        break;
    case cmd_msaa_1:
        settings.multisamples = 1;
        break;
    case cmd_msaa_2:
        if(2 <= max_multisamples) {
            settings.multisamples = 2;
        }
        break;
    case cmd_msaa_4:
        if(4 <= max_multisamples) {
            settings.multisamples = 4;
        }
        break;
    case cmd_msaa_8:
        if(8 <= max_multisamples) {
            settings.multisamples = 8;
        }
        break;
    case cmd_theme_system:
        settings.theme = settings::theme_system;
        apply_theme();
        break;
    case cmd_theme_dark:
        settings.theme = settings::theme_dark;
        apply_theme();
        break;
    case cmd_theme_light:
        settings.theme = settings::theme_light;
        apply_theme();
        break;
    case cmd_lang_system:
        settings.language = "system";
        apply_language();
        break;
    default: {
        auto locales = i18n::supported_locales();
        if(cmd_id >= cmd_lang_base && cmd_id < cmd_lang_base + static_cast<int>(locales.size())) {
            settings.language = locales[static_cast<size_t>(cmd_id - cmd_lang_base)].code;
            apply_language();
        }
    } break;
    }
}

//////////////////////////////////////////////////////////////////////

void gerber_viewer::ui_preferences()
{
    if(!show_preferences) {
        return;
    }

    float const s = ImGui::GetStyle().FontScaleDpi;
    ImGuiViewport const *vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(440.0f * s, 0.0f), ImGuiCond_FirstUseEver);

    ImGuiWindowFlags flags = ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_AlwaysAutoResize;
    std::string prefs_title = i18n::tr_id("prefs.title", "Preferences");
    if(ImGui::Begin(prefs_title.c_str(), &show_preferences, flags)) {
        auto const &pal = ui_theme::current_palette();

        char const *const all_row_keys[] = {
            "prefs.language", "prefs.theme", "prefs.canvas_background", "prefs.selection_outline", "prefs.outline_width",
            "prefs.units",    "prefs.anti_aliasing", "prefs.overlays",  "prefs.stl_quality",
        };
        float label_col_w = 140.0f * s;
        for(char const *k : all_row_keys) {
            label_col_w = std::max(label_col_w, ImGui::CalcTextSize(i18n::tr(k)).x + 18.0f * s);
        }
        label_col_w = std::min(label_col_w, 260.0f * s);

        auto row_label = [&](char const *lbl) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::AlignTextToFramePadding();
            ImGui::TextColored(pal.text_muted, "%s", lbl);
            ImGui::TableSetColumnIndex(1);
            ImGui::SetNextItemWidth(-FLT_MIN);
        };

        ImGui::SeparatorText(i18n::tr("prefs.section.appearance"));
        if(ImGui::BeginTable("##prefs_appearance", 2, ImGuiTableFlags_SizingStretchProp)) {
            ImGui::TableSetupColumn("Label", ImGuiTableColumnFlags_WidthFixed, label_col_w);
            ImGui::TableSetupColumn("Control", ImGuiTableColumnFlags_WidthStretch);

            row_label(i18n::tr("prefs.language"));
            auto locales = i18n::supported_locales();
            bool const is_system_lang = settings.language.empty() || settings.language == "system";
            char const *lang_preview = i18n::tr("menu.view.language.system");
            if(!is_system_lang) {
                for(auto const &loc : locales) {
                    if(settings.language == loc.code) {
                        lang_preview = loc.native_name;
                        break;
                    }
                }
            }
            if(ImGui::BeginCombo("##lang_combo", lang_preview)) {
                if(ImGui::Selectable(i18n::tr("menu.view.language.system"), is_system_lang)) {
                    settings.language = "system";
                    apply_language();
                }
                if(is_system_lang) {
                    ImGui::SetItemDefaultFocus();
                }
                ImGui::Separator();
                for(auto const &loc : locales) {
                    bool sel = !is_system_lang && settings.language == loc.code;
                    if(ImGui::Selectable(loc.native_name, sel)) {
                        settings.language = loc.code;
                        apply_language();
                    }
                    if(sel) {
                        ImGui::SetItemDefaultFocus();
                    }
                }
                ImGui::EndCombo();
            }

            row_label(i18n::tr("prefs.theme"));
            if(ImGui::BeginCombo("##theme_combo", i18n::tr(theme_keys[settings.theme]))) {
                for(int i = 0; i < 3; ++i) {
                    bool sel = (settings.theme == i);
                    if(ImGui::Selectable(i18n::tr(theme_keys[i]), sel)) {
                        settings.theme = i;
                        apply_theme();
                    }
                    if(sel) {
                        ImGui::SetItemDefaultFocus();
                    }
                }
                ImGui::EndCombo();
            }

            row_label(i18n::tr("prefs.canvas_background"));
            ImGui::ColorEdit3("##pref_bgcolor", (float *)settings.background_color, ImGuiColorEditFlags_NoInputs);

            row_label(i18n::tr("prefs.selection_outline"));
            ImGui::ColorEdit4("##pref_outline_color",
                              (float *)&settings.outline_color,
                              ImGuiColorEditFlags_AlphaPreview | ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_AlphaBar);

            row_label(i18n::tr("prefs.outline_width"));
            ImGui::SliderFloat("##pref_outline_w", &settings.outline_width, 0.0f, 8.0f, "%.1f px");

            ImGui::EndTable();
        }

        ImGui::Spacing();
        ImGui::SeparatorText(i18n::tr("prefs.section.display"));
        if(ImGui::BeginTable("##prefs_display", 2, ImGuiTableFlags_SizingStretchProp)) {
            ImGui::TableSetupColumn("Label", ImGuiTableColumnFlags_WidthFixed, label_col_w);
            ImGui::TableSetupColumn("Control", ImGuiTableColumnFlags_WidthStretch);

            row_label(i18n::tr("prefs.units"));
            int u = settings.units;
            if(ImGui::RadioButton(i18n::tr("toolbar.units.mm"), &u, settings::units_mm)) {
                settings.units = settings::units_mm;
                set_active_entity(active_entity);
            }
            ImGui::SameLine();
            if(ImGui::RadioButton(i18n::tr("toolbar.units.inches"), &u, settings::units_inch)) {
                settings.units = settings::units_inch;
                set_active_entity(active_entity);
            }

            row_label(i18n::tr("prefs.anti_aliasing"));
            std::string msaa_preview = i18n::tr_fmt("prefs.msaa_fmt", settings.multisamples);
            if(ImGui::BeginCombo("##pref_msaa", msaa_preview.c_str())) {
                int const msaa_options[] = { 1, 2, 4, 8 };
                for(int m : msaa_options) {
                    if(m > max_multisamples) {
                        break;
                    }
                    std::string item_lbl = i18n::tr_fmt("prefs.msaa_fmt", m);
                    bool sel = (settings.multisamples == m);
                    if(ImGui::Selectable(item_lbl.c_str(), sel)) {
                        settings.multisamples = m;
                    }
                    if(sel) {
                        ImGui::SetItemDefaultFocus();
                    }
                }
                ImGui::EndCombo();
            }

            row_label(i18n::tr("prefs.overlays"));
            ImGui::Checkbox(i18n::tr("prefs.overlay.axes"), &settings.show_axes);
            ImGui::SameLine();
            ImGui::Checkbox(i18n::tr("prefs.overlay.extent"), &settings.show_extent);
            ImGui::SameLine();
            ImGui::Checkbox(i18n::tr("prefs.overlay.toolbar"), &settings.view_toolbar);

            ImGui::EndTable();
        }

        ImGui::Spacing();
        ImGui::SeparatorText(i18n::tr("prefs.section.export"));
        if(ImGui::BeginTable("##prefs_export", 2, ImGuiTableFlags_SizingStretchProp)) {
            ImGui::TableSetupColumn("Label", ImGuiTableColumnFlags_WidthFixed, label_col_w);
            ImGui::TableSetupColumn("Control", ImGuiTableColumnFlags_WidthStretch);

            row_label(i18n::tr("prefs.stl_quality"));
            ImGui::SliderInt("##pref_stl_quality",
                             &settings.tesselation_quality,
                             tesselation_quality::low,
                             tesselation_quality::high,
                             localized_stl_quality_name(settings.tesselation_quality));

            ImGui::EndTable();
        }

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();
        char const *close_lbl = i18n::tr("prefs.close");
        float btn_w = std::max(88.0f * s, ImGui::CalcTextSize(close_lbl).x + ImGui::GetStyle().FramePadding.x * 2.0f + 16.0f * s);
        ImGui::SetCursorPosX(ImGui::GetContentRegionAvail().x - btn_w + ImGui::GetStyle().WindowPadding.x);
        if(ImGui::Button(close_lbl, ImVec2(btn_w, 0.0f))) {
            show_preferences = false;
        }
    }
    ImGui::End();
}

//////////////////////////////////////////////////////////////////////

void gerber_viewer::ui()
{
    auto is_active = [] {
        ImGuiIO &io = ImGui::GetIO();
        if(io.Ctx->DimBgRatio != 0.0f && io.Ctx->DimBgRatio != 1.0f) {
            return true;
        }
        if(io.MouseDelta.x != 0 || io.MouseDelta.y != 0) {
            return true;
        }
        for(int i = 0; i < 5; ++i) {
            if(io.MouseClicked[i] || io.MouseReleased[i]) {
                return true;
            }
        }
        return false;
    };

    if(is_active()) {
        set_active();
    }

    auto const &pal = ui_theme::current_palette();

    // Render styled ImGui menu bar only on platforms without a native OS menu bar (e.g. Linux)
    if(!menu_bar.is_native()) {
        ui_menu::render_imgui_menu_bar(build_menu_spec(), [this](int cmd_id) { handle_menu_command(cmd_id); });
    }

    if(open_close_all_popup) {
        ImGui::OpenPopup("###CloseAll");
        open_close_all_popup = false;
    }
    if(MsgBox(i18n::tr_id("dialog.close_all.title", "CloseAll").c_str(),
              i18n::tr("dialog.close_all.message"),
              i18n::tr("dialog.yes"),
              i18n::tr("dialog.no")) == 1) {
        close_all_layers();
    }

    if(settings.view_toolbar) {
        float const s = ImGui::GetStyle().FontScaleDpi;
        float const pad_y = std::round(6.0f * s);
        float const toolbar_height = ImGui::GetFrameHeight() + pad_y * 2.0f + 1.0f;
        ImGuiWindowFlags constexpr toolbar_flags =
            ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoSavedSettings;

        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(std::round(10.0f * s), pad_y));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
        if(ImGui::BeginViewportSideBar("##Toolbar", ImGui::GetMainViewport(), ImGuiDir_Up, toolbar_height, toolbar_flags)) {
            if(ImGui::Button(i18n::tr_icon_id(MATSYM_folder_open, "toolbar.open", "tb_open").c_str())) {
                file_open();
            }
            if(ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
                ImGui::SetItemTooltip("%s", i18n::tr("toolbar.open.tooltip"));
            }

            ImGui::SameLine();
            ImGui::BeginDisabled(layers.empty());
            if(ImGui::Button(i18n::tr_icon_id(MATSYM_delete_sweep, "toolbar.clear", "tb_clear").c_str())) {
                open_close_all_popup = true;
            }
            ImGui::EndDisabled();
            if(ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
                ImGui::SetItemTooltip("%s", i18n::tr("toolbar.clear.tooltip"));
            }

            toolbar_separator();

            ImGui::BeginDisabled(layers.empty());
            if(ImGui::Button(i18n::tr_icon_id(MATSYM_fit_screen, "toolbar.fit", "tb_fit").c_str())) {
                fit_to_viewport();
            }
            ImGui::EndDisabled();
            if(ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
                ImGui::SetItemTooltip("%s", i18n::tr("toolbar.fit.tooltip"));
            }

            ImGui::SameLine();
            if(toolbar_toggle_button(i18n::tr_icon_id(MATSYM_swap_horiz, "toolbar.flip_x", "tb_flip_x").c_str(),
                                     settings.flip_x,
                                     i18n::tr("toolbar.flip_x.tooltip"))) {
                settings.flip_x = !settings.flip_x;
            }

            ImGui::SameLine();
            if(toolbar_toggle_button(i18n::tr_icon_id(MATSYM_swap_vert, "toolbar.flip_y", "tb_flip_y").c_str(),
                                     settings.flip_y,
                                     i18n::tr("toolbar.flip_y.tooltip"))) {
                settings.flip_y = !settings.flip_y;
            }

            toolbar_separator();

            ImGui::AlignTextToFramePadding();
            ImGui::TextColored(pal.text_muted, "%s", i18n::tr("toolbar.side"));
            ImGui::SameLine();
            float max_width = 0.0f;
            for(int n = 0; n < board_view_num_views; ++n) {
                max_width = std::max(ImGui::CalcTextSize(i18n::tr(board_view_keys[n])).x, max_width);
            }
            float combo_width = max_width + ImGui::GetStyle().FramePadding.x * 2.0f + ImGui::GetFrameHeight() + 6.0f;
            ImGui::SetNextItemWidth(combo_width);
            if(ImGui::BeginCombo("##view_combo", i18n::tr(board_view_keys[settings.board_view]), ImGuiComboFlags_PopupAlignLeft)) {
                for(int n = 0; n < board_view_num_views; ++n) {
                    bool is_selected = settings.board_view == n;
                    if(ImGui::Selectable(i18n::tr(board_view_keys[n]), is_selected)) {
                        settings.board_view = n;
                        isolate_selected_layer = false;
                    }
                    if(is_selected) {
                        ImGui::SetItemDefaultFocus();
                    }
                }
                ImGui::EndCombo();
            }

            ImGui::SameLine(0.0f, 12.0f * s);
            ImGui::AlignTextToFramePadding();
            ImGui::TextColored(pal.text_muted, "%s", i18n::tr("toolbar.units"));
            ImGui::SameLine();
            float units_max_width = 0.0f;
            for(int n = 0; n < 2; ++n) {
                units_max_width = std::max(ImGui::CalcTextSize(i18n::tr(unit_keys[n])).x, units_max_width);
            }
            float units_combo_width = units_max_width + ImGui::GetStyle().FramePadding.x * 2.0f + ImGui::GetFrameHeight() + 6.0f * s;
            ImGui::SetNextItemWidth(units_combo_width);
            int cur_units = (settings.units == settings::units_inch) ? 1 : 0;
            if(ImGui::BeginCombo("##units_combo", i18n::tr(unit_keys[cur_units]), ImGuiComboFlags_PopupAlignLeft)) {
                for(int n = 0; n < 2; ++n) {
                    bool is_selected = (cur_units == n);
                    if(ImGui::Selectable(i18n::tr(unit_keys[n]), is_selected)) {
                        settings.units = (n == 1) ? settings::units_inch : settings::units_mm;
                        set_active_entity(active_entity);
                    }
                    if(is_selected) {
                        ImGui::SetItemDefaultFocus();
                    }
                }
                ImGui::EndCombo();
            }

            // Right-aligned preferences button (+ debug timing readout)
            ImGui::SameLine();
            float right_x = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
            float prefs_w = ImGui::CalcTextSize(MATSYM_settings).x + ImGui::GetStyle().FramePadding.x * 2.0f;

#if defined(_DEBUG)
            std::string perf_text = std::format("{:.1f} ms (CPU {:.2f} ms)", last_frame_elapsed_time * 1000.0, last_frame_cpu_time * 1000.0);
            float perf_w = ImGui::CalcTextSize(perf_text.c_str()).x;
            float total_right_w = perf_w + ImGui::GetStyle().ItemSpacing.x * 2.0f + prefs_w;
            if(ImGui::GetCursorPosX() + total_right_w < right_x) {
                ImGui::SetCursorPosX(right_x - total_right_w);
                ImGui::AlignTextToFramePadding();
                ImGui::TextColored(pal.text_muted, "%s", perf_text.c_str());
                ImGui::SameLine(right_x - prefs_w);
            }
#else
            if(ImGui::GetCursorPosX() + prefs_w + 8.0f < right_x) {
                ImGui::SetCursorPosX(right_x - prefs_w);
            }
#endif
            if(toolbar_toggle_button(MATSYM_settings "##prefs", show_preferences, i18n::tr("toolbar.preferences.tooltip"))) {
                show_preferences = !show_preferences;
            }

            ImVec2 win_pos = ImGui::GetWindowPos();
            ImVec2 win_size = ImGui::GetWindowSize();
            ImGui::GetWindowDrawList()->AddRectFilled(
                ImVec2(win_pos.x, win_pos.y + win_size.y - 1.0f),
                ImVec2(win_pos.x + win_size.x, win_pos.y + win_size.y),
                ImGui::GetColorU32(ImGuiCol_Border));
        }
        ImGui::End();
        ImGui::PopStyleVar(2);
    }

    gerber_layer *item_to_move = nullptr;
    gerber_layer *item_target = nullptr;
    gerber_layer *item_to_delete = nullptr;
    bool move_before = false;

    ImGui::Begin(i18n::tr_id("panel.layers", "Layers").c_str());
    {
        bool any_item_hovered = false;

        // Compact header strip showing layer count + quick Add button
        {
            size_t active_count = 0;
            for(auto const *l : layers) {
                if(!l->marked_for_deletion) {
                    ++active_count;
                }
            }
            ImGui::AlignTextToFramePadding();
            std::string count_text = i18n::tr_plural("layers.count", active_count);
            ImGui::TextColored(pal.text_muted, "%s", count_text.c_str());
            if(isolate_selected_layer && selected_layer != nullptr) {
                ImGui::SameLine();
                ImGui::TextColored(pal.accent, "%s", i18n::tr("layers.isolated"));
            }
            float add_w = ImGui::CalcTextSize(MATSYM_add).x + ImGui::GetStyle().FramePadding.x * 2.0f;
            ImGui::SameLine();
            float right_x = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
            if(right_x - add_w > ImGui::GetCursorPosX()) {
                ImGui::SetCursorPosX(right_x - add_w);
            }
            if(ImGui::Button(MATSYM_add "##add_layer")) {
                file_open();
            }
            if(ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
                ImGui::SetItemTooltip("%s", i18n::tr("layers.add.tooltip"));
            }
            ImGui::Separator();
        }

        if(layers.empty()) {
            ImGui::Spacing();
            ImGui::TextWrapped("%s", i18n::tr("layers.empty_hint"));
        } else {
            int constexpr num_controls = 3;
            float controls_width = ImGui::GetFrameHeight() * num_controls + ImGui::GetStyle().ItemSpacing.x * num_controls;

            ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(ImGui::GetStyle().CellPadding.x, 3.0f));

            if(ImGui::BeginTable("LayersTable", 2, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg, ImVec2(0.0f, 0.0f))) {
                ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableSetupColumn("Controls", ImGuiTableColumnFlags_WidthFixed, controls_width);

                for(auto it = layers.rbegin(); it != layers.rend(); ++it) {
                    gerber_layer *l = *it;
                    if(l->marked_for_deletion) {
                        continue;
                    }
                    ImGui::PushID(l);
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(0);
                    ImVec2 row_min = ImGui::GetCursorScreenPos();
                    float row_height = ImGui::GetFrameHeight();
                    ImVec2 row_size = ImVec2(ImGui::GetContentRegionAvail().x + controls_width, row_height);
                    ImVec2 row_max = ImVec2(row_min.x + row_size.x, row_min.y + row_size.y);
                    float mid_y = row_min.y + (row_height / 2.0f);
                    bool is_selected = (selected_layer == l);

                    auto flags = ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap;

                    ImVec4 color = pal.text_primary;
                    if(!layer_is_visible(*it)) {
                        color = pal.text_muted;
                    }
                    ImGui::PushStyleColor(ImGuiCol_Text, color);

                    std::string text = std::format("{} {}", l->name, l->is_outline_layer ? MATSYM_check_box_outline_blank : "");

                    if(ImGui::Selectable(text.c_str(), is_selected, flags, ImVec2(0, row_height))) {
                        select_layer(l);
                    }
                    ImGui::PopStyleColor();

                    if(ImGui::BeginPopupContextItem("##popup")) {
                        select_layer(l);
                        ImGui::MenuItem(i18n::tr(isolate_selected_layer ? "layers.ctx.unisolate" : "layers.ctx.isolate"), nullptr, &isolate_selected_layer);
                        ImGui::MenuItem(i18n::tr("layers.ctx.invert"), nullptr, &l->invert);
                        bool is_outline = l->is_outline_layer;
                        if(ImGui::MenuItem(i18n::tr("layers.ctx.board_outline"), nullptr, &is_outline)) {
                            if(is_outline) {
                                set_outline_layer(l);
                            } else {
                                set_outline_layer(nullptr);
                            }
                        }
                        ImGui::Separator();
                        if(ImGui::MenuItem(i18n::tr("layers.ctx.export_stl"))) {
                            std::filesystem::path p(l->name);
                            p.replace_extension(".stl");
                            auto save_path = save_file_dialog(p.string().c_str());
                            if(save_path.has_value()) {
                                export_stl(save_path.value(), l, board_extent);
                            }
                        }
                        ImGui::EndPopup();
                    }

                    if(ImGui::IsItemHovered()) {
                        any_item_hovered = true;
                    }

                    if(ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceNoDisableHover | ImGuiDragDropFlags_AcceptNoDrawDefaultRect)) {
                        ImGui::SetDragDropPayload("GERBER_LAYER", &l, sizeof(gerber_layer *));
                        ImGui::Text("%s", l->name.c_str());
                        ImGui::EndDragDropSource();
                    }

                    ImRect top_half(row_min, ImVec2(row_max.x, mid_y));
                    ImRect bot_half(ImVec2(row_min.x, mid_y), row_max);

                    auto DoDropTarget = [&](ImRect rect, bool is_before, ImGuiID id) {
                        if(ImGui::BeginDragDropTargetCustom(rect, id)) {
                            if(ImGui::IsDragDropActive()) {
                                float line_y = is_before ? row_min.y : row_max.y;
                                ImU32 col = ImGui::GetColorU32(ImGuiCol_DragDropTarget);
                                ImGui::GetForegroundDrawList()->AddLine(ImVec2(row_min.x, line_y), ImVec2(row_max.x, line_y), col, 2.5f);
                            }

                            if(const ImGuiPayload *payload = ImGui::AcceptDragDropPayload("GERBER_LAYER")) {
                                item_to_move = *(gerber_layer **)payload->Data;
                                item_target = l;
                                move_before = is_before;
                            }
                            ImGui::EndDragDropTarget();
                        }
                    };

                    DoDropTarget(top_half, true, ImGui::GetID("##top"));
                    DoDropTarget(bot_half, false, ImGui::GetID("##bot"));

                    ImGui::TableSetColumnIndex(1);
                    IconCheckbox("##vis", &l->visible, MATSYM_visibility, MATSYM_visibility_off);
                    if(ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
                        ImGui::SetItemTooltip("%s", i18n::tr("layers.tooltip.toggle_visibility"));
                    }
                    ImGui::SameLine();
                    gpu::colorf4 e(l->fill_color);
                    auto color_flags = ImGuiColorEditFlags_NoInputs |
                                       ImGuiColorEditFlags_NoLabel |
                                       ImGuiColorEditFlags_AlphaBar |
                                       ImGuiColorEditFlags_AlphaPreview;
                    if(ImGui::ColorEdit4("##clr", e.f, color_flags)) {
                        l->fill_color = (gpu::color)e;
                    }
                    ImGui::SameLine();
                    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, pal.danger_hover);
                    if(IconButton("##del", MATSYM_close)) {
                        item_to_delete = l;
                    }
                    ImGui::PopStyleColor();
                    if(ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
                        ImGui::SetItemTooltip("%s", i18n::tr("layers.tooltip.remove"));
                    }
                    ImGui::PopID();
                }
                ImGui::EndTable();
            }

            ImGui::PopStyleVar();
        }

        if(item_to_delete) {
            set_active_entity(nullptr);
            select_layer(nullptr);
            if(item_to_delete->job_count.load(std::memory_order_acquire) == 0) {
                layers.erase(std::remove(layers.begin(), layers.end(), item_to_delete), layers.end());
                destroy_layer(item_to_delete);
            } else {
                item_to_delete->marked_for_deletion = true;
            }
        } else if(item_to_move && item_target && item_to_move != item_target) {
            auto dragged_it = std::find(layers.begin(), layers.end(), item_to_move);
            auto target_it = std::find(layers.begin(), layers.end(), item_target);
            if(dragged_it != layers.end() && target_it != layers.end()) {
                if(move_before) {
                    target_it = std::next(target_it);
                }
                layers.splice(target_it, layers, dragged_it);
            }
        }

        if(ImGui::IsWindowHovered() && ImGui::IsMouseClicked(0) && !any_item_hovered) {
            select_layer(nullptr);
        }
    }
    ImGui::End();

    ImGui::Begin(i18n::tr_id("panel.info", "Info").c_str());
    {
        double scale = 1.0;
        char const *units_str = "mm";
        if(settings.units == settings::units_inch) {
            scale = 1.0 / 25.4;
            units_str = "in";
        }

        // Recessed coordinate & measurement readout card
        ImGui::PushStyleColor(ImGuiCol_ChildBg, pal.surface_elevated);
        if(ImGui::BeginChild("##coords_card", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY)) {
            vec2d pos = world_mouse_pos.scale(scale);
            ImGui::TextColored(pal.text_muted, "%s", i18n::tr("info.cursor"));
            std::string mouse_text = std::format("{:8.4f}, {:8.4f} {}", pos.x, pos.y, units_str);
            float text_width = ImGui::CalcTextSize(mouse_text.c_str()).x;
            ImGui::SameLine();
            float right_x = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
            if(right_x - text_width > ImGui::GetCursorPosX()) {
                ImGui::SetCursorPosX(right_x - text_width);
            }
            ImGui::Text("%s", mouse_text.c_str());

            if(measure_dragging || measure_line_visible) {
                double dx = (measure_end_world.x - measure_start_world.x) * scale;
                double dy = (measure_end_world.y - measure_start_world.y) * scale;
                double distance = std::sqrt(dx * dx + dy * dy);
                ImGui::Separator();
                std::string dist_text = i18n::tr_fmt("info.dist", distance, units_str);
                ImGui::TextColored(pal.accent, "%s", dist_text.c_str());
                ImGui::TextColored(pal.text_muted, "dx %.4f   dy %.4f %s", dx, dy, units_str);
            }
        }
        ImGui::EndChild();
        ImGui::PopStyleColor();

        ImGui::Spacing();

        if(active_entity != nullptr && !active_entity_info.empty()) {
            ImGui::SeparatorText(i18n::tr("info.selected_entity"));
            if(ImGui::BeginTable("##entity_info", 2, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_BordersInnerH)) {
                ImGui::TableSetupColumn("Label", ImGuiTableColumnFlags_WidthFixed);
                ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch);
                for(auto const &[label, value] : active_entity_info) {
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::PushStyleColor(ImGuiCol_Text, pal.text_muted);
                    ImGui::TextUnformatted(label.c_str());
                    ImGui::PopStyleColor();
                    ImGui::TableNextColumn();
                    ImGui::TextWrapped("%s", value.c_str());
                }
                ImGui::EndTable();
            }
        } else if(selected_layer != nullptr) {
            ImGui::SeparatorText(i18n::tr("info.selected_layer"));
            char const *layer_type_name = localized_layer_type_name(selected_layer->layer_type());
            if(ImGui::BeginTable("##layer_info", 2, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_BordersInnerH)) {
                ImGui::TableSetupColumn("Label", ImGuiTableColumnFlags_WidthFixed);
                ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch);

                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextColored(pal.text_muted, "%s", i18n::tr("info.layer.file"));
                ImGui::TableNextColumn();
                ImGui::TextWrapped("%s", selected_layer->name.c_str());

                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextColored(pal.text_muted, "%s", i18n::tr("info.layer.type"));
                ImGui::TableNextColumn();
                ImGui::Text("%s", layer_type_name);

                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextColored(pal.text_muted, "%s", i18n::tr("info.layer.entities"));
                ImGui::TableNextColumn();
                ImGui::Text("%zu", selected_layer->drawer->entities.size());

                rect ext = selected_layer->extent();
                if(ext.is_normalized()) {
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::TextColored(pal.text_muted, "%s", i18n::tr("info.layer.size"));
                    ImGui::TableNextColumn();
                    ImGui::Text("%.3f x %.3f %s", ext.width() * scale, ext.height() * scale, units_str);
                }

                ImGui::EndTable();
            }
        } else {
            ImGui::PushStyleColor(ImGuiCol_Text, pal.text_muted);
            ImGui::TextWrapped("%s", i18n::tr("info.empty_hint_select"));
            ImGui::Spacing();
            ImGui::TextWrapped("%s", i18n::tr("info.empty_hint_measure"));
            ImGui::PopStyleColor();
        }
    }
    ImGui::End();

    ui_preferences();

#ifdef _DEBUG
    job_pool::pool_info info = pool.get_info();
    ImGui::Begin(i18n::tr_id("panel.job_pool", "Job Pool").c_str());
    {
        std::string status = i18n::tr_fmt("job_pool.status", info.active, info.queued);
        ImGui::Text("%s", status.c_str());
    }
    ImGui::End();
#endif
}

//////////////////////////////////////////////////////////////////////

void gerber_viewer::update_board_extent()
{
    board_extent = view_rect;
    visible_board_extent = view_rect;

    rect all{ { FLT_MAX, FLT_MAX }, { -FLT_MAX, -FLT_MAX } };
    rect visible_all{ { FLT_MAX, FLT_MAX }, { -FLT_MAX, -FLT_MAX } };

    bool all_valid{false};
    bool visible_valid{false};
    for(auto layer : layers) {
        rect const &r = layer->extent();
        if(r.is_normalized()) {
            all_valid = true;
            all = all.union_with(layer->extent());
            if(layer_is_visible(layer)) {
                visible_all = visible_all.union_with(layer->extent());
                visible_valid = true;
            }
        }
    }

    if(all_valid) {
        board_extent = all;
        board_center = board_extent.center();
    }

    if(visible_valid) {
        visible_board_extent = visible_all;
        visible_board_center = visible_board_extent.center();
    }
}

//////////////////////////////////////////////////////////////////////

//////////////////////////////////////////////////////////////////////

void gerber_viewer::set_outline_layer(gerber_layer *new_outline_layer)
{
    for(auto *l : layers) {
        if(l->is_outline_layer && l != new_outline_layer) {
            l->is_outline_layer = false;
            l->got_mask = false;
            if(l->drawer != nullptr) {
                l->drawer->got_mask = false;
                l->drawer->mask.release();
            }
            l->gpu_resources.ready = false;
        }
    }
    if(new_outline_layer != nullptr) {
        new_outline_layer->is_outline_layer = true;
        // Build the mask safely in the idle drawer and swap on the main thread
        tesselate_layer(new_outline_layer, tesselation_options_force_outline);
    }
}

//////////////////////////////////////////////////////////////////////

void gerber_viewer::on_render()
{
    // Dispatch any queued native OS menu commands
    int menu_cmd = 0;
    while(menu_bar.poll_command(menu_cmd)) {
        handle_menu_command(menu_cmd);
    }
    if(menu_bar.is_native()) {
        menu_bar.sync(build_menu_spec());
    }

    // Tell ImGui not to manage cursor when we're in measure mode
    ImGuiIO &io = ImGui::GetIO();
    if(measure_mode) {
        io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
        set_cursor(crosshair_cursor);
    } else {
        io.ConfigFlags &= ~ImGuiConfigFlags_NoMouseCursorChange;
    }

    // gather up any layers which finished loading
    // if we just got the last one loaded, fit to viewport
    {
        std::lock_guard _(loaded_mutex);
        if(!loaded_layers.empty()) {
            gerber_layer *loaded_layer = loaded_layers.front();
            loaded_layers.pop_front();

            // Auto-detect outline layer (only if none exists yet)
            auto layer_type = loaded_layer->layer_type();
            bool const is_outline_candidate = gerber_lib::is_layer_type(layer_type, gerber_lib::layer::type_t::board) ||
                                              gerber_lib::is_layer_type(layer_type, gerber_lib::layer::type_t::outline);
            bool const adopt_as_outline = is_outline_candidate && get_outline_layer() == nullptr;

            layers.push_front(loaded_layer);
            if(adopt_as_outline) {
                loaded_layer->is_outline_layer = true;
                loaded_layer->got_mask = loaded_layer->drawer != nullptr && loaded_layer->drawer->got_mask;
            } else if(loaded_layer->drawer != nullptr && loaded_layer->drawer->got_mask) {
                loaded_layer->drawer->got_mask = false;
                loaded_layer->drawer->mask.release();
            }

            layers.sort([](gerber_layer const *a, gerber_layer const *b) { return a->index > b->index; });
            LOG_VERBOSE("Loaded layer \"{}\"", loaded_layer->filename());
            if(loaded_layers.empty()) {
                select_layer(nullptr);
                fit_to_viewport();
            }
        }
    }

    // delete layers whose jobs have finished
    layers.remove_if([this](gerber_layer *l) {
        if(l->marked_for_deletion && l->job_count.load(std::memory_order_acquire) == 0) {
            destroy_layer(l);
            return true;
        }
        return false;
    });

    ImGuiID dockspace_id = ImGui::DockSpaceOverViewport(0, ImGui::GetMainViewport(), ImGuiDockNodeFlags_PassthruCentralNode);

    // On first run (no imgui.ini, or upgrading from pre-### window IDs), set up the default docking layout
    bool const needs_default_layout =
        frames == 0 && (!std::filesystem::exists(ImGui::GetIO().IniFilename) ||
                        (ImGui::FindWindowSettingsByID(ImHashStr("###Layers")) == nullptr &&
                         ImGui::FindWindowSettingsByID(ImHashStr("###Info")) == nullptr));

    if(needs_default_layout) {
        ImGui::DockBuilderRemoveNodeChildNodes(dockspace_id);
        ImGui::DockBuilderSetNodeSize(dockspace_id, ImGui::GetMainViewport()->WorkSize);

        // Right info panel (~15% width)
        ImGuiID dock_right_id;
        ImGuiID dock_middle_id;
        ImGui::DockBuilderSplitNode(dockspace_id, ImGuiDir_Right, 0.15f, &dock_right_id, &dock_middle_id);

        // Left layers panel (~17% total width = 20% of remaining)
        ImGuiID dock_left_id;
        ImGuiID dock_center_id;
        ImGui::DockBuilderSplitNode(dock_middle_id, ImGuiDir_Left, 0.20f, &dock_left_id, &dock_center_id);

        ImGui::DockBuilderDockWindow("###Info", dock_right_id);
        ImGui::DockBuilderDockWindow("###Layers", dock_left_id);
#ifdef _DEBUG
        ImGui::DockBuilderDockWindow("###Job Pool", dock_left_id);
#endif
        ImGui::DockBuilderFinish(dockspace_id);
    }

    if(ImGui::IsMouseClicked(ImGuiMouseButton_Right) && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) {
        if(handle_dock_tab_bar_right_click(ImGui::DockBuilderGetNode(dockspace_id))) {
            set_active();
        }
    }

    ImGuiDockNode *central_node = ImGui::DockBuilderGetCentralNode(dockspace_id);

    rect old_viewport_rect = viewport_rect;

    if(central_node) {
        ImGuiViewport *main_viewport = ImGui::GetMainViewport();
        ImVec2 pos = ImVec2(central_node->Pos.x - main_viewport->Pos.x, central_node->Pos.y - main_viewport->Pos.y);
        ImVec2 size = central_node->Size;
        viewport_xpos = (int)pos.x;
        viewport_ypos = (int)pos.y;
        viewport_width = (int)size.x;
        viewport_height = (int)size.y;
    } else {
        // this should never happen
        viewport_xpos = 0;
        viewport_ypos = 0;
        viewport_width = window_width;
        viewport_height = window_height;
    }
    viewport_rect = rect(vec2d(viewport_xpos, viewport_ypos), vec2d(viewport_xpos + viewport_width, viewport_ypos + viewport_height));
    viewport_size = viewport_rect.size();

    bool viewport_changed = viewport_rect.min_pos.x != old_viewport_rect.min_pos.x || viewport_rect.min_pos.y != old_viewport_rect.min_pos.y ||
                            viewport_rect.max_pos.x != old_viewport_rect.max_pos.x || viewport_rect.max_pos.y != old_viewport_rect.max_pos.y;

    if(viewport_changed && viewport_width > 0 && viewport_height > 0) {
        if(should_fit_to_viewport) {
            fit_to_viewport();
            view_rect = target_view_rect;
            zoom_anim = false;
        } else if(old_viewport_rect.width() > 0 && old_viewport_rect.height() > 0) {
            // viewport dimensions changed, update view_rect accordingly
            vec2d scale = old_viewport_rect.size().divide(viewport_rect.size());
            view_rect.max_pos = view_rect.min_pos.add(view_rect.size().divide(scale));
            zoom_anim = false;
        }
    }

    int framebuffer_width;
    int framebuffer_height;
    get_framebuffer_size(&framebuffer_width, &framebuffer_height);

    handle_mouse();

    // if there are outstanding jobs running, it's active (so we see the result when they complete)
    if(pool.get_info().active != 0) {
        set_active();
    }

    update_view_rect();

    if(window_width <= 0 || window_height <= 0 || viewport_width <= 0 || viewport_height <= 0) {
        return;
    }

    vec2d const scale = view_scale();

    // get bounding rect/center of all layers (for flip)
    update_board_extent();

    flip_xy = { settings.flip_x ? -1.0 : 1.0, settings.flip_y ? -1.0 : 1.0 };

    ortho_screen_matrix = gpu::make_ortho(viewport_width, viewport_height);

    // world matrix has optional x/y flip around board center
    gpu::matrix flip_m = gpu::make_identity();
    flip_m.m[0] = (float)flip_xy.x;
    flip_m.m[5] = (float)flip_xy.y;
    flip_m.m[12] = (float)(board_center.x - flip_xy.x * board_center.x);
    flip_m.m[13] = (float)(board_center.y - flip_xy.y * board_center.y);

    gpu::matrix view_m = gpu::make_identity();
    view_m.m[0] = (float)scale.x;
    view_m.m[5] = (float)scale.y;
    view_m.m[12] = (float)(-(view_rect.min_pos.x * scale.x));
    view_m.m[13] = (float)(-(view_rect.min_pos.y * scale.y));
    gpu::matrix temp = matrix_multiply(view_m, flip_m);
    world_matrix = matrix_multiply(ortho_screen_matrix, temp);

    // Flip Y in clip space: gerber world coords are Y-up, GPU clip space is Y-down
    gpu::matrix clip_y_flip = gpu::make_identity();
    clip_y_flip.m[5] = -1.0f;
    world_matrix = matrix_multiply(clip_y_flip, world_matrix);

    //////////////////////////////////////////////////////////////////////
    // Draw stuff

    // render target resize is handled in gpu_render()

    // update which drawer being used (in case retesselation happened)
    {
        std::lock_guard l(layer_drawer_mutex);
        for(auto &layer : layers) {
            gerber_drawer *old_drawer = layer->drawer;
            layer->drawer = &layer->drawers[layer->current_drawer];
            layer->got_mask = layer->drawer->got_mask;
            if(layer->drawer != old_drawer) {
                if(layer == selected_layer && active_entity != nullptr) {
                    int active_id = active_entity->entity_id();
                    active_entity = nullptr;
                    for(auto &e : layer->drawer->entities) {
                        if(e.entity_id() == active_id) {
                            active_entity = &e;
                            break;
                        }
                    }
                    if(active_entity == nullptr) {
                        active_entity_info.clear();
                    }
                }
                layer->gpu_resources.ready = false;
            }
        }
    }

    double t = get_time();

    gpu_render();
    ui();
    last_frame_cpu_time = get_time() - t;
    if(zoom_anim) {
        SDL_Event e{}; e.type = SDL_EVENT_USER; SDL_PushEvent(&e);
    }
}

