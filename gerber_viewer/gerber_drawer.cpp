//////////////////////////////////////////////////////////////////////

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <numbers>

#include "tesselator.h"

#include "gerber_lib.h"
#include "gerber_drawer.h"
#include "gerber_viewer.h"
#include "gerber_net.h"

LOG_CONTEXT("gerber_drawer", info);

//////////////////////////////////////////////////////////////////////

namespace gerber
{
    using namespace gerber_lib;

    namespace
    {
        constexpr uint16_t max_contours_per_stencil_batch = 64;

        //////////////////////////////////////////////////////////////////////
        // Exact CPU SDF evaluation matching sdf.frag.hlsl / sdf.frag.metal

        double eval_sdf_cpu(gpu::sdf_primitive const &prim, vec2d const &p)
        {
            double px = p.x;
            double py = p.y;
            double p0x = prim.p0[0];
            double p0y = prim.p0[1];

            switch(prim.type) {
            case gpu::sdf_circle: {
                double dx = px - p0x;
                double dy = py - p0y;
                return std::sqrt(dx * dx + dy * dy) - prim.param0;
            }
            case gpu::sdf_capsule: {
                double pax = px - p0x;
                double pay = py - p0y;
                double bax = static_cast<double>(prim.p1[0]) - p0x;
                double bay = static_cast<double>(prim.p1[1]) - p0y;
                double denom = bax * bax + bay * bay;
                double h = (denom > 0.0) ? std::clamp((pax * bax + pay * bay) / denom, 0.0, 1.0) : 0.0;
                double dx = pax - bax * h;
                double dy = pay - bay * h;
                return std::sqrt(dx * dx + dy * dy) - prim.param0;
            }
            case gpu::sdf_arc_stroke: {
                double rx = px - p0x;
                double ry = py - p0y;
                double mx = prim.p1[0];
                double my = prim.p1[1];
                double tx = -my;
                double ty = mx;
                double qx = rx * mx + ry * my;
                double qy = std::abs(rx * tx + ry * ty);
                double R = prim.param0;
                double scx = prim.param2;    // cos(half)
                double scy = prim.param3;    // sin(half)
                double d;
                if(qx * scy > qy * scx) {
                    d = std::abs(std::sqrt(qx * qx + qy * qy) - R);
                } else {
                    double ex = qx - R * scx;
                    double ey = qy - R * scy;
                    d = std::sqrt(ex * ex + ey * ey);
                }
                return d - prim.param1;
            }
            case gpu::sdf_ring: {
                double dx = px - p0x;
                double dy = py - p0y;
                double dist = std::sqrt(dx * dx + dy * dy);
                return std::max(dist - static_cast<double>(prim.param0), static_cast<double>(prim.param1) - dist);
            }
            default:
                return 1e30;
            }
        }

        //////////////////////////////////////////////////////////////////////
        // Point-in-triangle test (handles either winding order)

        bool point_in_triangle(vec2d const &p, vec2d const &a, vec2d const &b, vec2d const &c)
        {
            auto cross2 = [](vec2d const &u, vec2d const &v, vec2d const &w) {
                return (v.x - u.x) * (w.y - u.y) - (v.y - u.y) * (w.x - u.x);
            };
            double c1 = cross2(a, b, p);
            double c2 = cross2(b, c, p);
            double c3 = cross2(c, a, p);
            bool has_neg = (c1 < 0.0) || (c2 < 0.0) || (c3 < 0.0);
            bool has_pos = (c1 > 0.0) || (c2 > 0.0) || (c3 > 0.0);
            return !(has_neg && has_pos);
        }

        //////////////////////////////////////////////////////////////////////
        // Exact nonzero winding test for a closed contour of lines + <=90 deg sub-arcs
        // Uses the exact same chord-polygon + circular-lens decomposition as the GPU stencil pass.

        bool point_in_contour(contour_segment const *segs, uint32_t seg_count, vec2d const &pt)
        {
            if(seg_count == 0) {
                return false;
            }
            int winding = 0;

            // 1. Standard winding number across straight chords
            for(uint32_t i = 0; i < seg_count; ++i) {
                vec2d const &a = segs[i].p0;
                vec2d const &b = segs[i].p1;
                if(a.y <= pt.y) {
                    if(b.y > pt.y) {
                        double is_left = (b.x - a.x) * (pt.y - a.y) - (pt.x - a.x) * (b.y - a.y);
                        if(is_left > 0.0) {
                            winding += 1;
                        }
                    }
                } else {
                    if(b.y <= pt.y) {
                        double is_left = (b.x - a.x) * (pt.y - a.y) - (pt.x - a.x) * (b.y - a.y);
                        if(is_left < 0.0) {
                            winding -= 1;
                        }
                    }
                }

                // 2. Exact circular-arc lens contribution (matching GPU stencil_arc)
                if(segs[i].is_arc && segs[i].radius > 0.0) {
                    double sweep = segs[i].end_rad - segs[i].start_rad;
                    if(std::abs(sweep) > 1e-9) {
                        double mid_rad = 0.5 * (segs[i].start_rad + segs[i].end_rad);
                        double half_sweep = 0.5 * std::abs(sweep);
                        double apex_dist = segs[i].radius / std::cos(half_sweep);
                        vec2d apex{ segs[i].center.x + std::cos(mid_rad) * apex_dist,
                                    segs[i].center.y + std::sin(mid_rad) * apex_dist };
                        if(point_in_triangle(pt, a, apex, b)) {
                            double dx = pt.x - segs[i].center.x;
                            double dy = pt.y - segs[i].center.y;
                            if(dx * dx + dy * dy <= segs[i].radius * segs[i].radius) {
                                winding += (sweep > 0.0) ? 1 : -1;
                            }
                        }
                    }
                }
            }
            return winding != 0;
        }

        //////////////////////////////////////////////////////////////////////
        // Distance squared from point p to segment (a, b)

        double point_segment_dist_sq(vec2d const &p, vec2d const &a, vec2d const &b)
        {
            double bx = b.x - a.x;
            double by = b.y - a.y;
            double len2 = bx * bx + by * by;
            double t = (len2 > 0.0) ? std::clamp(((p.x - a.x) * bx + (p.y - a.y) * by) / len2, 0.0, 1.0) : 0.0;
            double dx = (a.x + bx * t) - p.x;
            double dy = (a.y + by * t) - p.y;
            return dx * dx + dy * dy;
        }

        //////////////////////////////////////////////////////////////////////
        // Closest point on AABB to p

        vec2d clamp_to_rect(vec2d const &p, rect const &r)
        {
            return { std::clamp(p.x, r.min_pos.x, r.max_pos.x), std::clamp(p.y, r.min_pos.y, r.max_pos.y) };
        }

        //////////////////////////////////////////////////////////////////////
        // Check whether a rectangle overlaps an SDF primitive

        bool rect_touches_sdf(gpu::sdf_primitive const &prim, rect const &r)
        {
            vec2d corners[4] = {
                { r.min_pos.x, r.min_pos.y },
                { r.max_pos.x, r.min_pos.y },
                { r.max_pos.x, r.max_pos.y },
                { r.min_pos.x, r.max_pos.y },
            };
            for(auto const &c : corners) {
                if(eval_sdf_cpu(prim, c) <= 0.0) {
                    return true;
                }
            }

            switch(prim.type) {
            case gpu::sdf_circle: {
                vec2d center{ prim.p0[0], prim.p0[1] };
                vec2d closest = clamp_to_rect(center, r);
                double dx = closest.x - center.x;
                double dy = closest.y - center.y;
                return dx * dx + dy * dy <= static_cast<double>(prim.param0) * static_cast<double>(prim.param0);
            }
            case gpu::sdf_capsule: {
                vec2d a{ prim.p0[0], prim.p0[1] };
                vec2d b{ prim.p1[0], prim.p1[1] };
                if(r.contains(a) || r.contains(b) || line_intersects_rect(r, vec2f(a), vec2f(b))) {
                    return true;
                }
                double r2 = static_cast<double>(prim.param0) * static_cast<double>(prim.param0);
                // Minimum distance between segment and non-intersecting AABB is achieved at an endpoint or a corner
                vec2d ca = clamp_to_rect(a, r);
                vec2d cb = clamp_to_rect(b, r);
                if(a.subtract(ca).length_squared() <= r2 || b.subtract(cb).length_squared() <= r2) {
                    return true;
                }
                for(auto const &c : corners) {
                    if(point_segment_dist_sq(c, a, b) <= r2) {
                        return true;
                    }
                }
                return false;
            }
            case gpu::sdf_ring: {
                vec2d center{ prim.p0[0], prim.p0[1] };
                vec2d closest = clamp_to_rect(center, r);
                double min_d = closest.subtract(center).length();
                double max_d = 0.0;
                for(auto const &c : corners) {
                    max_d = std::max(max_d, c.subtract(center).length());
                }
                return min_d <= prim.param0 && max_d >= prim.param1;
            }
            case gpu::sdf_arc_stroke: {
                // Check arc centerline points and closest points on the 4 rect edges
                vec2d center{ prim.p0[0], prim.p0[1] };
                double R = prim.param0;
                double hw = prim.param1;
                double mid_rad = std::atan2(static_cast<double>(prim.p1[1]), static_cast<double>(prim.p1[0]));
                double half_rad = std::atan2(static_cast<double>(prim.param3), static_cast<double>(prim.param2));
                int constexpr samples = 16;
                for(int i = 0; i <= samples; ++i) {
                    double a = (mid_rad - half_rad) + (2.0 * half_rad) * (static_cast<double>(i) / samples);
                    vec2d pt{ center.x + std::cos(a) * R, center.y + std::sin(a) * R };
                    vec2d closest = clamp_to_rect(pt, r);
                    if(closest.subtract(pt).length_squared() <= hw * hw) {
                        return true;
                    }
                }
                return false;
            }
            default:
                return false;
            }
        }

        //////////////////////////////////////////////////////////////////////
        // Check whether a rectangle touches a contour (any edge/arc intersects or is inside)

        bool rect_touches_contour(contour_segment const *segs, uint32_t seg_count, rect const &r)
        {
            for(uint32_t i = 0; i < seg_count; ++i) {
                contour_segment const &s = segs[i];
                if(r.contains(s.p0) || r.contains(s.p1)) {
                    return true;
                }
                if(!s.is_arc) {
                    if(line_intersects_rect(r, vec2f(s.p0), vec2f(s.p1))) {
                        return true;
                    }
                } else {
                    // Check 8 sub-chords along the <= 90-degree sub-arc
                    int constexpr n = 8;
                    vec2d prev = s.p0;
                    for(int k = 1; k <= n; ++k) {
                        double a = s.start_rad + (s.end_rad - s.start_rad) * (static_cast<double>(k) / n);
                        vec2d cur = (k == n) ? s.p1 : vec2d{ s.center.x + std::cos(a) * s.radius, s.center.y + std::sin(a) * s.radius };
                        if(r.contains(cur) || line_intersects_rect(r, vec2f(prev), vec2f(cur))) {
                            return true;
                        }
                        prev = cur;
                    }
                }
            }
            return false;
        }
    }    // namespace

    //////////////////////////////////////////////////////////////////////

    std::string const &gerber_drawer::name() const
    {
        return this->layer->name;
    }

    //////////////////////////////////////////////////////////////////////

    void gerber_drawer::clear()
    {
        batches.clear();
        has_stencil_regions = false;
        entities.clear();
        entity_flags.clear();
        fill_vertices.clear();
        fill_indices.clear();
        sdf_primitives.clear();
        stencil_chord_verts.clear();
        stencil_arc_verts.clear();
        stencil_cover_verts.clear();
        outline_lines.clear();
        outline_vertices.clear();
        outline_arcs.clear();
        pick_items.clear();
        pick_contours.clear();
        pick_segments.clear();
        current_entity_id = -1;
        got_mask = false;
    }

    //////////////////////////////////////////////////////////////////////

    void gerber_drawer::release()
    {
        batches.clear();
        batches.shrink_to_fit();
        has_stencil_regions = false;
        entities.release();
        entity_flags.release();
        fill_vertices.release();
        fill_indices.release();
        sdf_primitives.release();
        stencil_chord_verts.release();
        stencil_arc_verts.release();
        stencil_cover_verts.release();
        outline_lines.release();
        outline_vertices.release();
        outline_arcs.release();
        pick_items.release();
        pick_contours.release();
        pick_segments.release();
        mask.release();
        current_entity_id = -1;
        got_mask = false;
    }

    //////////////////////////////////////////////////////////////////////

    tesselator_entity &gerber_drawer::ensure_entity(gerber_net *net, bool is_clear)
    {
        if(net->entity_id != current_entity_id || entities.empty()) {
            int flag = is_clear ? entity_flags_t::clear : entity_flags_t::fill;
            tesselator_entity e{};
            e.net = net;
            e.pick_first = static_cast<uint32_t>(pick_items.size());
            e.pick_count = 0;
            e.num_contours = 0;
            e.flags = flag;
            e.bounds = rect{ DBL_MAX, DBL_MAX, -DBL_MAX, -DBL_MAX };
            entities.push_back(e);
            current_entity_id = net->entity_id;
        }
        return entities.back();
    }

    //////////////////////////////////////////////////////////////////////

    void gerber_drawer::append_sdf_primitive(gpu::sdf_primitive const &prim, rect const &prim_bounds, gerber_net *net)
    {
        bool const is_clear = prim.is_clear != 0;
        tesselator_entity &e = ensure_entity(net, is_clear);

        uint32_t prim_idx = static_cast<uint32_t>(sdf_primitives.size());
        sdf_primitives.push_back(prim);

        pick_item pi{};
        pi.index = prim_idx;
        pi.kind = pick_sdf;
        pi.is_clear = is_clear ? 1 : 0;
        pick_items.push_back(pi);
        e.pick_count += 1;

        e.bounds.expand_to_contain(prim_bounds.min_pos);
        e.bounds.expand_to_contain(prim_bounds.max_pos);

        if(!batches.empty() && batches.back().kind == batch_sdf_prims && batches.back().is_clear == is_clear &&
           batches.back().first + batches.back().count == prim_idx) {
            batches.back().count += 1;
        } else {
            draw_batch b{};
            b.kind = batch_sdf_prims;
            b.is_clear = is_clear;
            b.first = prim_idx;
            b.count = 1;
            batches.push_back(b);
        }
    }

    //////////////////////////////////////////////////////////////////////

    bool gerber_drawer::draw_analytic_circle(vec2d const &center, double radius, gerber_polarity polarity, gerber_net *net, gerber_error_code &err)
    {
        err = ok;
        if(net == nullptr || !std::isfinite(center.x) || !std::isfinite(center.y) || !std::isfinite(radius) || radius <= 0.0) {
            return true;
        }

        gpu::sdf_primitive prim{};
        prim.p0[0] = static_cast<float>(center.x);
        prim.p0[1] = static_cast<float>(center.y);
        prim.param0 = static_cast<float>(radius);
        prim.entity_id = static_cast<uint32_t>(net->entity_id);
        prim.type = gpu::sdf_circle;
        prim.is_clear = (polarity == polarity_clear) ? 1u : 0u;

        rect b{ center.x - radius, center.y - radius, center.x + radius, center.y + radius };
        append_sdf_primitive(prim, b, net);
        return true;
    }

    //////////////////////////////////////////////////////////////////////

    bool gerber_drawer::draw_analytic_capsule(vec2d const &p0, vec2d const &p1, double radius, gerber_polarity polarity, gerber_net *net,
                                              gerber_error_code &err)
    {
        err = ok;
        if(net == nullptr || !std::isfinite(p0.x) || !std::isfinite(p0.y) || !std::isfinite(p1.x) || !std::isfinite(p1.y) ||
           !std::isfinite(radius) || radius <= 0.0) {
            return true;
        }
        if(p0.subtract(p1).length_squared() < 1e-18) {
            return draw_analytic_circle(p0, radius, polarity, net, err);
        }

        gpu::sdf_primitive prim{};
        prim.p0[0] = static_cast<float>(p0.x);
        prim.p0[1] = static_cast<float>(p0.y);
        prim.p1[0] = static_cast<float>(p1.x);
        prim.p1[1] = static_cast<float>(p1.y);
        prim.param0 = static_cast<float>(radius);
        prim.entity_id = static_cast<uint32_t>(net->entity_id);
        prim.type = gpu::sdf_capsule;
        prim.is_clear = (polarity == polarity_clear) ? 1u : 0u;

        rect b{
            std::min(p0.x, p1.x) - radius,
            std::min(p0.y, p1.y) - radius,
            std::max(p0.x, p1.x) + radius,
            std::max(p0.y, p1.y) + radius,
        };
        append_sdf_primitive(prim, b, net);
        return true;
    }

    //////////////////////////////////////////////////////////////////////

    bool gerber_drawer::draw_analytic_arc(vec2d const &center, double radius, double start_degrees, double end_degrees, double half_width,
                                          gerber_polarity polarity, gerber_net *net, gerber_error_code &err)
    {
        err = ok;
        if(net == nullptr || !std::isfinite(center.x) || !std::isfinite(center.y) || !std::isfinite(radius) || !std::isfinite(half_width) ||
           !std::isfinite(start_degrees) || !std::isfinite(end_degrees) || radius < 0.0 || half_width <= 0.0) {
            return true;
        }

        double span = std::abs(end_degrees - start_degrees);
        if(span <= 1e-7) {
            double start_rad = deg_2_rad(start_degrees);
            vec2d pt{ center.x + std::cos(start_rad) * radius, center.y + std::sin(start_rad) * radius };
            return draw_analytic_circle(pt, half_width, polarity, net, err);
        }

        if(span >= 360.0 - 1e-5) {
            double outer_r = radius + half_width;
            double inner_r = radius - half_width;
            if(inner_r <= 0.0) {
                return draw_analytic_circle(center, outer_r, polarity, net, err);
            }
            gpu::sdf_primitive prim{};
            prim.p0[0] = static_cast<float>(center.x);
            prim.p0[1] = static_cast<float>(center.y);
            prim.param0 = static_cast<float>(outer_r);
            prim.param1 = static_cast<float>(inner_r);
            prim.entity_id = static_cast<uint32_t>(net->entity_id);
            prim.type = gpu::sdf_ring;
            prim.is_clear = (polarity == polarity_clear) ? 1u : 0u;
            rect b{ center.x - outer_r, center.y - outer_r, center.x + outer_r, center.y + outer_r };
            append_sdf_primitive(prim, b, net);
            return true;
        }

        double mid_rad = deg_2_rad(0.5 * (start_degrees + end_degrees));
        double half_rad = deg_2_rad(0.5 * span);

        gpu::sdf_primitive prim{};
        prim.p0[0] = static_cast<float>(center.x);
        prim.p0[1] = static_cast<float>(center.y);
        prim.p1[0] = static_cast<float>(std::cos(mid_rad));
        prim.p1[1] = static_cast<float>(std::sin(mid_rad));
        prim.param0 = static_cast<float>(radius);
        prim.param1 = static_cast<float>(half_width);
        prim.param2 = static_cast<float>(std::cos(half_rad));
        prim.param3 = static_cast<float>(std::sin(half_rad));
        prim.entity_id = static_cast<uint32_t>(net->entity_id);
        prim.type = gpu::sdf_arc_stroke;
        prim.is_clear = (polarity == polarity_clear) ? 1u : 0u;

        rect b = get_arc_extents(center, radius, start_degrees, end_degrees);
        b.min_pos.x -= half_width;
        b.min_pos.y -= half_width;
        b.max_pos.x += half_width;
        b.max_pos.y += half_width;
        append_sdf_primitive(prim, b, net);
        return true;
    }

    //////////////////////////////////////////////////////////////////////

    gerber_error_code gerber_drawer::fill_elements(gerber_draw_element const *elements, size_t num_elements, gerber_polarity polarity, gerber_net *gnet)
    {
        if(elements == nullptr || num_elements == 0 || gnet == nullptr) {
            return ok;
        }

        // Fast-path single 360-degree circle emitted directly via fill_elements
        if(num_elements == 1 && elements[0].draw_element_type == draw_element_arc &&
           std::abs(elements[0].arc.end_degrees - elements[0].arc.start_degrees) >= 360.0 - 1e-5) {
            gerber_error_code err = ok;
            draw_analytic_circle(elements[0].arc.center, std::abs(elements[0].arc.radius), polarity, gnet, err);
            return err;
        }

        // 1. Build closed contour of straight lines and <= 90-degree circular sub-arcs
        std::vector<contour_segment> segs;
        segs.reserve(num_elements + 4);
        bool has_any_arc = false;

        auto connect_to_prev = [&](vec2d &start_pt) {
            if(segs.empty()) {
                return;
            }
            double gap_sq = start_pt.subtract(segs.back().p1).length_squared();
            if(gap_sq < 1e-4) {
                // Snap rounding gap (e.g. 2.4 inch format arc endpoints) to keep contour watertight
                start_pt = segs.back().p1;
            } else {
                // Bridge any larger gap with a closing line so the chord fan has no open ray slits
                contour_segment bridge{};
                bridge.p0 = segs.back().p1;
                bridge.p1 = start_pt;
                bridge.is_arc = false;
                segs.push_back(bridge);
            }
        };

        for(size_t n = 0; n < num_elements; ++n) {
            gerber_draw_element const &el = elements[n];
            if(el.draw_element_type == draw_element_line) {
                vec2d a = el.line.start;
                vec2d b = el.line.end;
                connect_to_prev(a);
                if(a.subtract(b).length_squared() > 1e-18) {
                    contour_segment s{};
                    s.p0 = a;
                    s.p1 = b;
                    s.is_arc = false;
                    segs.push_back(s);
                }
            } else if(el.draw_element_type == draw_element_arc) {
                double r = std::abs(el.arc.radius);
                double start_deg = el.arc.start_degrees;
                double end_deg = el.arc.end_degrees;
                double span = std::abs(end_deg - start_deg);
                if(r <= 0.0 || span <= 1e-7) {
                    continue;
                }
                int sub_count = std::max(1, static_cast<int>(std::ceil(span / 90.0)));
                double start_r = deg_2_rad(start_deg);
                double end_r = deg_2_rad(end_deg);
                vec2d prev_pt{ el.arc.center.x + std::cos(start_r) * r, el.arc.center.y + std::sin(start_r) * r };
                connect_to_prev(prev_pt);
                for(int k = 0; k < sub_count; ++k) {
                    double a0 = start_r + (end_r - start_r) * (static_cast<double>(k) / sub_count);
                    double a1 = start_r + (end_r - start_r) * (static_cast<double>(k + 1) / sub_count);
                    vec2d next_pt{ el.arc.center.x + std::cos(a1) * r, el.arc.center.y + std::sin(a1) * r };
                    contour_segment s{};
                    s.p0 = prev_pt;
                    s.p1 = next_pt;
                    s.center = el.arc.center;
                    s.radius = r;
                    s.start_rad = a0;
                    s.end_rad = a1;
                    s.is_arc = true;
                    segs.push_back(s);
                    prev_pt = next_pt;
                    has_any_arc = true;
                }
            }
        }

        if(segs.empty()) {
            return ok;
        }

        // Ensure contour closes cleanly
        double close_dist_sq = segs.back().p1.subtract(segs.front().p0).length_squared();
        if(close_dist_sq < 1e-4) {
            segs.back().p1 = segs.front().p0;
        } else {
            contour_segment closing{};
            closing.p0 = segs.back().p1;
            closing.p1 = segs.front().p0;
            closing.is_arc = false;
            segs.push_back(closing);
        }

        if(!has_any_arc && segs.size() < 3) {
            return ok;
        }

        // 2. Compute exact signed area (polygon chords + exact circular segments) and enforce CCW orientation
        double area2 = 0.0;
        for(auto const &s : segs) {
            area2 += s.p0.x * s.p1.y - s.p1.x * s.p0.y;
            if(s.is_arc) {
                double dtheta = s.end_rad - s.start_rad;
                area2 += s.radius * s.radius * (dtheta - std::sin(dtheta));
            }
        }
        if(std::abs(area2) < 1e-18) {
            return ok;
        }
        if(area2 < 0.0) {
            std::reverse(segs.begin(), segs.end());
            for(auto &s : segs) {
                std::swap(s.p0, s.p1);
                std::swap(s.start_rad, s.end_rad);
            }
        }

        // 3. Exact contour bounds
        rect contour_bounds{ DBL_MAX, DBL_MAX, -DBL_MAX, -DBL_MAX };
        for(auto const &s : segs) {
            contour_bounds.expand_to_contain(s.p0);
            contour_bounds.expand_to_contain(s.p1);
            if(s.is_arc) {
                rect ab = get_arc_extents(s.center, s.radius, rad_2_deg(s.start_rad), rad_2_deg(s.end_rad));
                contour_bounds.expand_to_contain(ab.min_pos);
                contour_bounds.expand_to_contain(ab.max_pos);
            }
        }

        bool const is_clear = (polarity == polarity_clear);
        tesselator_entity &e = ensure_entity(gnet, is_clear);
        e.num_contours += 1;
        e.bounds.expand_to_contain(contour_bounds.min_pos);
        e.bounds.expand_to_contain(contour_bounds.max_pos);

        uint32_t const entity_id = static_cast<uint32_t>(gnet->entity_id);

        // Record contour for exact CPU picking & outline mask generation
        uint32_t seg_first = static_cast<uint32_t>(pick_segments.size());
        for(auto const &s : segs) {
            pick_segments.push_back(s);
        }
        uint32_t contour_idx = static_cast<uint32_t>(pick_contours.size());
        pick_contours.push_back(pick_contour{ seg_first, static_cast<uint32_t>(segs.size()), contour_bounds });
        pick_items.push_back(pick_item{ contour_idx, pick_contour_kind, static_cast<uint8_t>(is_clear ? 1 : 0), 0 });
        e.pick_count += 1;

        // 4. Emit exact boundary outlines (straight edges -> line2, circular arc edges -> sdf_outline)
        // Cancel opposite zero-width bridge edge pairs (A->B and B->A) used for hole cuts so they do not appear in wireframe/outlines.
        std::vector<uint8_t> skip_outline(segs.size(), 0);
        {
            struct straight_ref
            {
                size_t index;
                double mid_x;
            };
            std::vector<straight_ref> straights;
            straights.reserve(segs.size());
            for(size_t i = 0; i < segs.size(); ++i) {
                if(!segs[i].is_arc) {
                    straights.push_back({ i, 0.5 * (segs[i].p0.x + segs[i].p1.x) });
                }
            }
            if(straights.size() >= 2) {
                std::sort(straights.begin(), straights.end(), [](straight_ref const &a, straight_ref const &b) {
                    return a.mid_x < b.mid_x;
                });
                double constexpr bridge_eps = 1e-6;
                for(size_t a = 0; a < straights.size(); ++a) {
                    size_t ia = straights[a].index;
                    if(skip_outline[ia]) {
                        continue;
                    }
                    contour_segment const &sa = segs[ia];
                    for(size_t b = a + 1; b < straights.size(); ++b) {
                        if(straights[b].mid_x - straights[a].mid_x > bridge_eps) {
                            break;
                        }
                        size_t ib = straights[b].index;
                        if(skip_outline[ib]) {
                            continue;
                        }
                        contour_segment const &sb = segs[ib];
                        if(std::abs(sa.p0.x - sb.p1.x) <= bridge_eps && std::abs(sa.p0.y - sb.p1.y) <= bridge_eps &&
                           std::abs(sa.p1.x - sb.p0.x) <= bridge_eps && std::abs(sa.p1.y - sb.p0.y) <= bridge_eps) {
                            skip_outline[ia] = 1;
                            skip_outline[ib] = 1;
                            break;
                        }
                    }
                }
            }
        }
        for(size_t i = 0; i < segs.size(); ++i) {
            if(skip_outline[i]) {
                continue;
            }
            auto const &s = segs[i];
            if(!s.is_arc) {
                uint32_t v0 = static_cast<uint32_t>(outline_vertices.size());
                outline_vertices.emplace_back(static_cast<float>(s.p0.x), static_cast<float>(s.p0.y));
                outline_vertices.emplace_back(static_cast<float>(s.p1.x), static_cast<float>(s.p1.y));
                outline_lines.emplace_back(v0, v0 + 1, entity_id, 0u);
            } else {
                double sweep = std::abs(s.end_rad - s.start_rad);
                if(sweep > 1e-9 && s.radius > 0.0) {
                    double mid_rad = 0.5 * (s.start_rad + s.end_rad);
                    double half_rad = 0.5 * sweep;
                    gpu::sdf_primitive arc_edge{};
                    arc_edge.p0[0] = static_cast<float>(s.center.x);
                    arc_edge.p0[1] = static_cast<float>(s.center.y);
                    arc_edge.p1[0] = static_cast<float>(std::cos(mid_rad));
                    arc_edge.p1[1] = static_cast<float>(std::sin(mid_rad));
                    arc_edge.param0 = static_cast<float>(s.radius);
                    arc_edge.param1 = 0.0f;    // zero stroke width -> exact curve outline
                    arc_edge.param2 = static_cast<float>(std::cos(half_rad));
                    arc_edge.param3 = static_cast<float>(std::sin(half_rad));
                    arc_edge.entity_id = entity_id;
                    arc_edge.type = gpu::sdf_arc_stroke;
                    arc_edge.is_clear = is_clear ? 1u : 0u;
                    outline_arcs.push_back(arc_edge);
                }
            }
        }

        // 5. Fast-path: simple convex straight-line polygons (rectangles, macro lines, regular polygons) -> direct triangles!
        if(!has_any_arc && segs.size() >= 3 && segs.size() <= 16) {
            bool is_convex = true;
            for(size_t i = 0; i < segs.size(); ++i) {
                vec2d const &a = segs[i].p0;
                vec2d const &b = segs[i].p1;
                vec2d const &c = segs[(i + 1) % segs.size()].p1;
                double cross = (b.x - a.x) * (c.y - b.y) - (b.y - a.y) * (c.x - b.x);
                if(cross < -1e-12) {
                    is_convex = false;
                    break;
                }
            }
            if(is_convex) {
                uint32_t base_v = static_cast<uint32_t>(fill_vertices.size());
                for(auto const &s : segs) {
                    fill_vertices.emplace_back(static_cast<float>(s.p0.x), static_cast<float>(s.p0.y), entity_id);
                }
                uint32_t first_idx = static_cast<uint32_t>(fill_indices.size());
                uint32_t added_indices = 0;
                for(size_t i = 1; i + 1 < segs.size(); ++i) {
                    fill_indices.push_back(base_v);
                    fill_indices.push_back(base_v + static_cast<uint32_t>(i));
                    fill_indices.push_back(base_v + static_cast<uint32_t>(i + 1));
                    added_indices += 3;
                }
                if(!batches.empty() && batches.back().kind == batch_direct_tris && batches.back().is_clear == is_clear &&
                   batches.back().first + batches.back().count == first_idx) {
                    batches.back().count += added_indices;
                } else {
                    draw_batch b{};
                    b.kind = batch_direct_tris;
                    b.is_clear = is_clear;
                    b.first = first_idx;
                    b.count = added_indices;
                    batches.push_back(b);
                }
                return ok;
            }
        }

        // 6. Phase 3: General/curved contour -> Exact GPU Stencil-Then-Cover (chord fan + circular arc lenses + cover quad)
        has_stencil_regions = true;

        uint32_t chord_first = static_cast<uint32_t>(stencil_chord_verts.size());
        if(segs.size() >= 3) {
            float ax = static_cast<float>(segs[0].p0.x);
            float ay = static_cast<float>(segs[0].p0.y);
            for(size_t i = 1; i + 1 < segs.size(); ++i) {
                stencil_chord_verts.emplace_back(ax, ay, entity_id);
                stencil_chord_verts.emplace_back(static_cast<float>(segs[i].p0.x), static_cast<float>(segs[i].p0.y), entity_id);
                stencil_chord_verts.emplace_back(static_cast<float>(segs[i].p1.x), static_cast<float>(segs[i].p1.y), entity_id);
            }
        }
        uint32_t chord_count = static_cast<uint32_t>(stencil_chord_verts.size()) - chord_first;

        uint32_t arc_first = static_cast<uint32_t>(stencil_arc_verts.size());
        for(auto const &s : segs) {
            if(!s.is_arc || s.radius <= 0.0) {
                continue;
            }
            double sweep = s.end_rad - s.start_rad;
            if(std::abs(sweep) <= 1e-9) {
                continue;
            }
            double mid_rad = 0.5 * (s.start_rad + s.end_rad);
            double half_sweep = 0.5 * std::abs(sweep);
            double inv_cos = 1.0 / std::cos(half_sweep);    // half_sweep <= 45 deg -> cos >= 0.7071
            double tx = s.center.x + std::cos(mid_rad) * (s.radius * inv_cos);
            double ty = s.center.y + std::sin(mid_rad) * (s.radius * inv_cos);
            double u0 = (s.p0.x - s.center.x) / s.radius;
            double v0 = (s.p0.y - s.center.y) / s.radius;
            double ut = std::cos(mid_rad) * inv_cos;
            double vt = std::sin(mid_rad) * inv_cos;
            double u1 = (s.p1.x - s.center.x) / s.radius;
            double v1 = (s.p1.y - s.center.y) / s.radius;

            stencil_arc_verts.emplace_back(static_cast<float>(s.p0.x), static_cast<float>(s.p0.y), static_cast<float>(u0), static_cast<float>(v0), entity_id);
            stencil_arc_verts.emplace_back(static_cast<float>(tx), static_cast<float>(ty), static_cast<float>(ut), static_cast<float>(vt), entity_id);
            stencil_arc_verts.emplace_back(static_cast<float>(s.p1.x), static_cast<float>(s.p1.y), static_cast<float>(u1), static_cast<float>(v1), entity_id);
        }
        uint32_t arc_count = static_cast<uint32_t>(stencil_arc_verts.size()) - arc_first;

        // Cover quad covering the exact contour bounding box (with tiny safety pad)
        uint32_t cover_first = static_cast<uint32_t>(stencil_cover_verts.size());
        float pad = 0.001f;
        float x0 = static_cast<float>(contour_bounds.min_pos.x) - pad;
        float y0 = static_cast<float>(contour_bounds.min_pos.y) - pad;
        float x1 = static_cast<float>(contour_bounds.max_pos.x) + pad;
        float y1 = static_cast<float>(contour_bounds.max_pos.y) + pad;
        stencil_cover_verts.emplace_back(x0, y0);
        stencil_cover_verts.emplace_back(x1, y0);
        stencil_cover_verts.emplace_back(x1, y1);
        stencil_cover_verts.emplace_back(x0, y0);
        stencil_cover_verts.emplace_back(x1, y1);
        stencil_cover_verts.emplace_back(x0, y1);
        uint32_t cover_count = 6;

        if(!batches.empty() && batches.back().kind == batch_stencil_region && batches.back().is_clear == is_clear &&
           batches.back().contour_count < max_contours_per_stencil_batch &&
           batches.back().first + batches.back().count == chord_first &&
           batches.back().arc_first + batches.back().arc_count == arc_first &&
           batches.back().cover_first + batches.back().cover_count == cover_first) {
            batches.back().count += chord_count;
            batches.back().arc_count += arc_count;
            batches.back().cover_count += cover_count;
            batches.back().contour_count += 1;
        } else {
            draw_batch b{};
            b.kind = batch_stencil_region;
            b.is_clear = is_clear;
            b.contour_count = 1;
            b.first = chord_first;
            b.count = chord_count;
            b.arc_first = arc_first;
            b.arc_count = arc_count;
            b.cover_first = cover_first;
            b.cover_count = cover_count;
            batches.push_back(b);
        }

        return ok;
    }

    //////////////////////////////////////////////////////////////////////

    void gerber_drawer::set_gerber(gerber_file *g)
    {
        clear();
        if(g == nullptr) {
            return;
        }

        g->draw(*this);

        // Build entity flags array (indexed by entity_id)
        int max_entity_id = 0;
        for(auto const &e : entities) {
            max_entity_id = std::max(max_entity_id, e.entity_id());
        }
        entity_flags.increase_size_to(static_cast<size_t>(max_entity_id) + 1);
        if(!entity_flags.empty()) {
            memset(entity_flags.data(), 0, entity_flags.size());
        }
        for(auto const &e : entities) {
            int id = e.entity_id();
            if(id >= 0 && static_cast<size_t>(id) < entity_flags.size()) {
                entity_flags[id] |= static_cast<uint8_t>(e.flags);
            }
        }
    }

    //////////////////////////////////////////////////////////////////////
    // Exact CPU picking

    bool gerber_drawer::point_in_entity(tesselator_entity const &e, vec2d const &pt) const
    {
        if(!e.bounds.contains(pt)) {
            return false;
        }
        bool const entity_is_clear = (e.flags & entity_flags_t::clear) != 0;
        bool inside = false;
        for(uint32_t i = 0; i < e.pick_count; ++i) {
            pick_item const &pi = pick_items[e.pick_first + i];
            bool hit = false;
            if(pi.kind == pick_sdf) {
                hit = eval_sdf_cpu(sdf_primitives[pi.index], pt) <= 0.0;
            } else {
                pick_contour const &c = pick_contours[pi.index];
                if(c.bounds.contains(pt)) {
                    hit = point_in_contour(pick_segments.data() + c.seg_first, c.seg_count, pt);
                }
            }
            if(hit) {
                inside = ((pi.is_clear != 0) == entity_is_clear);
            }
        }
        return inside;
    }

    //////////////////////////////////////////////////////////////////////

    bool gerber_drawer::rect_touches_entity(tesselator_entity const &e, rect const &world_rect) const
    {
        if(world_rect.contains_rect(e.bounds)) {
            return true;
        }
        if(!world_rect.overlaps_rect(e.bounds)) {
            return false;
        }
        vec2d bl = world_rect.min_pos;
        vec2d tr = world_rect.max_pos;
        vec2d tl{ bl.x, tr.y };
        vec2d br{ tr.x, bl.y };
        if(point_in_entity(e, bl) || point_in_entity(e, tr) || point_in_entity(e, tl) || point_in_entity(e, br)) {
            return true;
        }
        bool const entity_is_clear = (e.flags & entity_flags_t::clear) != 0;
        for(uint32_t i = 0; i < e.pick_count; ++i) {
            pick_item const &pi = pick_items[e.pick_first + i];
            if((pi.is_clear != 0) != entity_is_clear) {
                continue;
            }
            if(pi.kind == pick_sdf) {
                if(rect_touches_sdf(sdf_primitives[pi.index], world_rect)) {
                    return true;
                }
            } else {
                pick_contour const &c = pick_contours[pi.index];
                if(world_rect.overlaps_rect(c.bounds) && rect_touches_contour(pick_segments.data() + c.seg_first, c.seg_count, world_rect)) {
                    return true;
                }
            }
        }
        return false;
    }

    //////////////////////////////////////////////////////////////////////

    int gerber_drawer::flag_touching_entities(rect const &world_rect, int clear_flags, int set_flags)
    {
        int n = 0;
        rect norm = world_rect.normalize();
        for(auto &e : entities) {
            e.flags &= ~clear_flags;
            if(rect_touches_entity(e, norm)) {
                e.flags |= set_flags;
                n += 1;
            }
        }
        return n;
    }

    //////////////////////////////////////////////////////////////////////

    int gerber_drawer::flag_enclosed_entities(rect const &world_rect, int clear_flags, int set_flags)
    {
        int n = 0;
        rect norm = world_rect.normalize();
        for(auto &e : entities) {
            e.flags &= ~clear_flags;
            if(norm.contains_rect(e.bounds)) {
                e.flags |= set_flags;
                n += 1;
            }
        }
        return n;
    }

    //////////////////////////////////////////////////////////////////////

    int gerber_drawer::flag_entities_at_point(vec2d point, int clear_flags, int set_flags)
    {
        int n = 0;
        for(auto &e : entities) {
            e.flags &= ~clear_flags;
            if(point_in_entity(e, point)) {
                e.flags |= set_flags;
                n += 1;
            }
        }
        return n;
    }

    //////////////////////////////////////////////////////////////////////

    void gerber_drawer::clear_entity_flags(int flags)
    {
        for(auto &e : entities) {
            e.flags &= ~flags;
        }
    }

    //////////////////////////////////////////////////////////////////////

    void gerber_drawer::find_entities_at_point(vec2d point, std::vector<int> &indices)
    {
        int n = static_cast<int>(entities.size());
        for(int i = 0; i < n; ++i) {
            if(point_in_entity(entities[i], point)) {
                indices.push_back(i);
            }
        }
    }

    //////////////////////////////////////////////////////////////////////

    void gerber_drawer::select_hovered_entities()
    {
        for(auto &e : entities) {
            if((e.flags & entity_flags_t::hovered)) {
                e.flags = (e.flags & ~entity_flags_t::hovered) | entity_flags_t::selected;
            }
        }
    }

    //////////////////////////////////////////////////////////////////////
    // Given board outline entities, create a solid union hull mask for inverted layers

    void gerber_drawer::create_mask()
    {
        using namespace Clipper2Lib;

        constexpr int64_t CLIPPER_SCALE = 1000000;
        constexpr double MASK_DEV_MM = 0.002;    // 2 micron chord accuracy for board outline hull

        auto to_pt64 = [](double x, double y) {
            return Point64(static_cast<int64_t>(std::llround(x * CLIPPER_SCALE)),
                           static_cast<int64_t>(std::llround(y * CLIPPER_SCALE)));
        };

        auto arc_steps = [](double r, double span_rad) {
            double cos_v = (r > MASK_DEV_MM) ? std::clamp(1.0 - MASK_DEV_MM / r, -1.0, 1.0) : -1.0;
            double step_rad = 2.0 * std::acos(cos_v);
            int steps = (step_rad > 1e-6) ? static_cast<int>(std::ceil(std::abs(span_rad) / step_rad)) : 8;
            return std::clamp(steps, 8, 1024);
        };

        Paths64 paths;

        constexpr double PI = std::numbers::pi;

        // 1. Sample SDF primitives (e.g. board outline drawn as capsules/arcs/circles)
        for(size_t i = 0; i < sdf_primitives.size(); ++i) {
            gpu::sdf_primitive const &prim = sdf_primitives[i];
            if(prim.is_clear != 0) {
                continue;
            }
            if(prim.type == gpu::sdf_circle) {
                double cx = prim.p0[0], cy = prim.p0[1], r = prim.param0;
                int steps = arc_steps(r, 2.0 * PI);
                Path64 path;
                path.reserve(steps);
                for(int k = 0; k < steps; ++k) {
                    double a = 2.0 * PI * k / steps;
                    path.push_back(to_pt64(cx + std::cos(a) * r, cy + std::sin(a) * r));
                }
                paths.push_back(std::move(path));
            } else if(prim.type == gpu::sdf_capsule) {
                double x0 = prim.p0[0], y0 = prim.p0[1], x1 = prim.p1[0], y1 = prim.p1[1], r = prim.param0;
                double ang = std::atan2(y1 - y0, x1 - x0);
                int steps = arc_steps(r, PI);
                Path64 path;
                path.reserve(static_cast<size_t>(steps) * 2 + 2);
                for(int k = 0; k <= steps; ++k) {
                    double a = (ang - PI * 0.5) + PI * k / steps;
                    path.push_back(to_pt64(x1 + std::cos(a) * r, y1 + std::sin(a) * r));
                }
                for(int k = 0; k <= steps; ++k) {
                    double a = (ang + PI * 0.5) + PI * k / steps;
                    path.push_back(to_pt64(x0 + std::cos(a) * r, y0 + std::sin(a) * r));
                }
                paths.push_back(std::move(path));
            } else if(prim.type == gpu::sdf_arc_stroke) {
                double cx = prim.p0[0], cy = prim.p0[1];
                double R = prim.param0, hw = prim.param1;
                double mid = std::atan2(static_cast<double>(prim.p1[1]), static_cast<double>(prim.p1[0]));
                double half = std::atan2(static_cast<double>(prim.param3), static_cast<double>(prim.param2));
                double a0 = mid - half;
                double a1 = mid + half;
                int outer_steps = arc_steps(R + hw, 2.0 * half);
                int cap_steps = arc_steps(hw, PI);
                Path64 path;
                for(int k = 0; k <= outer_steps; ++k) {
                    double a = a0 + (a1 - a0) * k / outer_steps;
                    path.push_back(to_pt64(cx + std::cos(a) * (R + hw), cy + std::sin(a) * (R + hw)));
                }
                double ex = cx + std::cos(a1) * R, ey = cy + std::sin(a1) * R;
                for(int k = 1; k < cap_steps; ++k) {
                    double a = a1 + PI * k / cap_steps;
                    path.push_back(to_pt64(ex + std::cos(a) * hw, ey + std::sin(a) * hw));
                }
                double inner_r = std::max(0.0, R - hw);
                if(inner_r > 0.0) {
                    for(int k = 0; k <= outer_steps; ++k) {
                        double a = a1 + (a0 - a1) * k / outer_steps;
                        path.push_back(to_pt64(cx + std::cos(a) * inner_r, cy + std::sin(a) * inner_r));
                    }
                }
                double sx = cx + std::cos(a0) * R, sy = cy + std::sin(a0) * R;
                for(int k = 1; k < cap_steps; ++k) {
                    double a = (a0 - PI) + PI * k / cap_steps;
                    path.push_back(to_pt64(sx + std::cos(a) * hw, sy + std::sin(a) * hw));
                }
                paths.push_back(std::move(path));
            } else if(prim.type == gpu::sdf_ring) {
                double cx = prim.p0[0], cy = prim.p0[1], r = prim.param0;
                int steps = arc_steps(r, 2.0 * PI);
                Path64 path;
                path.reserve(steps);
                for(int k = 0; k < steps; ++k) {
                    double a = 2.0 * PI * k / steps;
                    path.push_back(to_pt64(cx + std::cos(a) * r, cy + std::sin(a) * r));
                }
                paths.push_back(std::move(path));
            }
        }

        // 2. Sample contours (regions / polygons / rectangles)
        for(size_t i = 0; i < pick_contours.size(); ++i) {
            pick_contour const &c = pick_contours[i];
            Path64 path;
            for(uint32_t j = 0; j < c.seg_count; ++j) {
                contour_segment const &s = pick_segments[c.seg_first + j];
                if(!s.is_arc) {
                    path.push_back(to_pt64(s.p0.x, s.p0.y));
                } else {
                    int steps = arc_steps(s.radius, s.end_rad - s.start_rad);
                    for(int k = 0; k < steps; ++k) {
                        double a = s.start_rad + (s.end_rad - s.start_rad) * k / steps;
                        path.push_back(to_pt64(s.center.x + std::cos(a) * s.radius, s.center.y + std::sin(a) * s.radius));
                    }
                }
            }
            if(path.size() >= 3) {
                paths.push_back(std::move(path));
            }
        }

        Clipper64 clipper;
        clipper.AddSubject(paths);

        PolyTree64 tree;
        clipper.Execute(ClipType::Union, FillRule::NonZero, tree);

        TESStesselator *tess = tessNewTess(nullptr);
        if(tess == nullptr) {
            LOG_ERROR("create_mask: tessNewTess failed");
            return;
        }
        tessSetOption(tess, TESS_CONSTRAINED_DELAUNAY_TRIANGULATION, 1);

        // Each top-level child in the tree is an "Outer" boundary (a board hull)
        for(const auto &child : tree) {
            std::vector<float> coords;
            for(const auto &pt : child->Polygon()) {
                coords.push_back(static_cast<float>(pt.x / (double)CLIPPER_SCALE));
                coords.push_back(static_cast<float>(pt.y / (double)CLIPPER_SCALE));
            }
            if(!child->Polygon().empty()) {
                tessAddContour(tess, 2, coords.data(), sizeof(float) * 2, (int)child->Polygon().size());
            }
        }

        mask.release();
        mask.init();

        if(tessTesselate(tess, TESS_WINDING_ODD, TESS_POLYGONS, 3, 2, nullptr)) {
            const TESSreal *verts = tessGetVertices(tess);
            const TESSindex *elems = tessGetElements(tess);
            int nVerts = tessGetVertexCount(tess);
            int nElems = tessGetElementCount(tess);

            uint32_t indexOffset = (uint32_t)mask.vertices.size();
            for(int i = 0; i < nVerts; i++) {
                mask.vertices.push_back({ verts[i * 2], verts[i * 2 + 1] });
            }
            for(int t = 0; t < nElems; t++) {
                const TESSindex *tri = &elems[t * 3];
                if(tri[0] != TESS_UNDEF && tri[1] != TESS_UNDEF && tri[2] != TESS_UNDEF) {
                    mask.indices.push_back(indexOffset + tri[0]);
                    mask.indices.push_back(indexOffset + tri[1]);
                    mask.indices.push_back(indexOffset + tri[2]);
                }
            }
        }
        tessDeleteTess(tess);

        got_mask = true;
    }

}    // namespace gerber
