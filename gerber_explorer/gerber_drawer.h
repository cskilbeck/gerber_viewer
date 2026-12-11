//////////////////////////////////////////////////////////////////////

#pragma once

#include <cstring>
#include <cstdint>
#include <vector>

#include "gerber_lib.h"
#include "gerber_draw.h"
#include "gerber_net.h"
#include "gerber_arena.h"
#include "gpu_matrix.h"
#include "gpu_base.h"

#include "clipper2/clipper.h"

#include "tesselator.h"

#include "gerber_log.h"

struct gerber_layer;

namespace gerber
{
    //////////////////////////////////////////////////////////////////////

    template <typename T> using typed_arena = gerber_lib::typed_arena<T>;

    namespace entity_flags_t
    {
        uint8_t constexpr none = 0;
        uint8_t constexpr clear = (1 << 0);       // remove material
        uint8_t constexpr fill = (1 << 1);        // add material
        uint8_t constexpr hovered = (1 << 2);     // mouse hovering over it
        uint8_t constexpr selected = (1 << 3);    // it's selected
        uint8_t constexpr active = (1 << 4);      // there can be only one active entity (click cycles through entities under the mouse position)

        uint8_t constexpr all_select = hovered | selected | active;
    }    // namespace entity_flags_t

    //////////////////////////////////////////////////////////////////////

    using tesselation_quality_t = unsigned int;

    namespace tesselation_quality
    {
        tesselation_quality_t constexpr low = 0;
        tesselation_quality_t constexpr medium = 1;
        tesselation_quality_t constexpr high = 2;
        tesselation_quality_t constexpr num_qualities = 3;
    }    // namespace tesselation_quality

    //////////////////////////////////////////////////////////////////////

    static char const *tesselation_quality_name(tesselation_quality_t q)
    {
        static constexpr char const *names[tesselation_quality::num_qualities] = { "Low", "Medium", "High" };
        if(q < std::size(names)) {
            return names[q];
        }
        return "?Unknown";
    }

    //////////////////////////////////////////////////////////////////////
    // Exact contour segment (line or <= 90-degree circular sub-arc) for CPU picking & mask generation

    struct contour_segment
    {
        gerber_lib::vec2d p0{};
        gerber_lib::vec2d p1{};
        gerber_lib::vec2d center{};
        double radius{ 0.0 };
        double start_rad{ 0.0 };
        double end_rad{ 0.0 };
        bool is_arc{ false };
    };

    struct pick_contour
    {
        uint32_t seg_first{};
        uint32_t seg_count{};
        gerber_lib::rect bounds{};
    };

    enum pick_item_kind : uint8_t
    {
        pick_sdf = 0,
        pick_contour_kind = 1,
    };

    struct pick_item
    {
        uint32_t index{};        // index into sdf_primitives or pick_contours
        uint8_t kind{};          // pick_item_kind
        uint8_t is_clear{};      // 0 = dark/fill, 1 = clear
        uint16_t _pad{};
    };

    //////////////////////////////////////////////////////////////////////
    // Painter's-order GPU draw batch

    enum draw_batch_kind : uint8_t
    {
        batch_direct_tris = 0,      // indexed triangles in fill_vertices / fill_indices
        batch_sdf_prims = 1,        // instanced SDF quads in sdf_primitives
        batch_stencil_region = 2,   // stencil_chord_verts + stencil_arc_verts -> stencil_cover_verts
    };

    struct draw_batch
    {
        draw_batch_kind kind{ batch_direct_tris };
        bool is_clear{ false };
        uint16_t contour_count{ 0 };    // caps stacked stencil contours per batch to avoid 8-bit wrap
        uint32_t first{ 0 };            // start index (direct_tris), instance (sdf_prims), or chord vert (stencil_region)
        uint32_t count{ 0 };            // count of indices, instances, or chord verts
        uint32_t arc_first{ 0 };        // stencil_region: start vertex in stencil_arc_verts
        uint32_t arc_count{ 0 };        // stencil_region: vertex count in stencil_arc_verts
        uint32_t cover_first{ 0 };      // stencil_region: start vertex in stencil_cover_verts
        uint32_t cover_count{ 0 };      // stencil_region: vertex count in stencil_cover_verts
    };

    //////////////////////////////////////////////////////////////////////

    struct tesselator_entity
    {
        gerber_lib::gerber_net *net{};
        uint32_t pick_first{};
        uint32_t pick_count{};
        int num_contours{};             // # of contours (used in Info panel for regions)
        int flags{};                    // see entity_flags_t
        gerber_lib::rect bounds{};      // exact bounding box for picking speedup

        int entity_id() const
        {
            return net->entity_id;
        }
    };

    //////////////////////////////////////////////////////////////////////

    struct solid_shape
    {
        typed_arena<gpu::vertex_solid> vertices;
        typed_arena<uint32_t> indices;

        void init()
        {
            vertices.init();
            indices.init();
        }

        void release()
        {
            vertices.release();
            indices.release();
        }
    };

    //////////////////////////////////////////////////////////////////////
    // Resolution-independent Gerber drawer:
    //   - Phase 2: Analytic SDF primitives (circles, capsules, arc strokes, rings)
    //   - Phase 3: Direct convex tris + Exact GPU Stencil-Then-Cover with circular-arc lenses
    // Zero zoom-dependent retessellation, zero pop-in at any zoom level.

    struct gerber_drawer : gerber_lib::gerber_draw_interface
    {
        using vec2f = gerber_lib::vec2f;
        using vec2d = gerber_lib::vec2d;

        gerber_drawer() = default;

        ~gerber_drawer()
        {
            release();
        }

        void init(gerber_layer const *for_layer)
        {
            layer = for_layer;
            entities.init();
            entity_flags.init();
            fill_vertices.init();
            fill_indices.init();
            sdf_primitives.init();
            stencil_chord_verts.init();
            stencil_arc_verts.init();
            stencil_cover_verts.init();
            outline_lines.init();
            outline_vertices.init();
            outline_arcs.init();
            pick_items.init();
            pick_contours.init();
            pick_segments.init();
        }

        // setup from a parsed gerber file
        void set_gerber(gerber_lib::gerber_file *g) override;

        // analytic fast-paths (Phase 2)
        bool draw_analytic_circle(vec2d const &center, double radius, gerber_lib::gerber_polarity polarity, gerber_lib::gerber_net *net,
                                  gerber_lib::gerber_error_code &err) override;
        bool draw_analytic_capsule(vec2d const &p0, vec2d const &p1, double radius, gerber_lib::gerber_polarity polarity, gerber_lib::gerber_net *net,
                                   gerber_lib::gerber_error_code &err) override;
        bool draw_analytic_arc(vec2d const &center, double radius, double start_degrees, double end_degrees, double half_width,
                               gerber_lib::gerber_polarity polarity, gerber_lib::gerber_net *net, gerber_lib::gerber_error_code &err) override;

        // general contours (Phase 3)
        gerber_lib::gerber_error_code fill_elements(gerber_lib::gerber_draw_element const *elements, size_t num_elements, gerber_lib::gerber_polarity polarity,
                                                    gerber_lib::gerber_net *gnet) override;

        void clear();
        void release();
        void create_mask();

        // exact analytic picking/selection
        void clear_entity_flags(int flags);
        int flag_entities_at_point(gerber_lib::vec2d point, int clear_flags, int set_flags);
        int flag_touching_entities(gerber_lib::rect const &world_rect, int clear_flags, int set_flags);
        int flag_enclosed_entities(gerber_lib::rect const &world_rect, int clear_flags, int set_flags);
        void find_entities_at_point(gerber_lib::vec2d point, std::vector<int> &indices);
        void select_hovered_entities();

        bool point_in_entity(tesselator_entity const &e, vec2d const &pt) const;
        bool rect_touches_entity(tesselator_entity const &e, gerber_lib::rect const &world_rect) const;

        bool has_geometry() const
        {
            return !batches.empty();
        }

        gerber_layer const *layer{};
        bool got_mask{ false };
        std::string const &name() const;
        solid_shape mask{};    // only used if it's an outline layer

        int current_entity_id{ -1 };

        // Painter's-order GPU draw batches
        std::vector<draw_batch> batches;
        bool has_stencil_regions{ false };

        // Entities & flags
        typed_arena<tesselator_entity> entities;
        typed_arena<uint8_t> entity_flags;    // one byte per entity

        // Direct convex fill triangles (rectangles, rotated macro lines, convex straight polygons)
        typed_arena<gpu::vertex_entity> fill_vertices;
        typed_arena<uint32_t> fill_indices;

        // Phase 2: Analytic SDF primitives (circles, capsules, arc strokes, rings)
        typed_arena<gpu::sdf_primitive> sdf_primitives;

        // Phase 3: Stencil-then-cover buffers for general/curved contours
        typed_arena<gpu::vertex_entity> stencil_chord_verts;
        typed_arena<gpu::vertex_arc_lens> stencil_arc_verts;
        typed_arena<gpu::vertex_solid> stencil_cover_verts;

        // Analytic outlines (straight edges via line2, curved region edges via sdf_outline)
        typed_arena<gpu::line_instance> outline_lines;
        typed_arena<vec2f> outline_vertices;
        typed_arena<gpu::sdf_primitive> outline_arcs;

        // Exact CPU picking geometry
        typed_arena<pick_item> pick_items;
        typed_arena<pick_contour> pick_contours;
        typed_arena<contour_segment> pick_segments;

    private:
        tesselator_entity &ensure_entity(gerber_lib::gerber_net *net, bool is_clear);
        void append_sdf_primitive(gpu::sdf_primitive const &prim, gerber_lib::rect const &prim_bounds, gerber_lib::gerber_net *net);
    };

}    // namespace gerber
