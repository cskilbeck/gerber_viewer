#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <format>
#include <iostream>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

#include "gerber_lib.h"
#include "gerber_aperture.h"
#include "gerber_arena.h"
#include "gerber_2d.h"
#include "gerber_enums.h"
#include "gerber_error.h"
#include "gerber_log.h"
#include "gerber_reader.h"
#include "gerber_stats.h"
#include "gerber_util.h"

namespace
{
    using namespace gerber_lib;

    int g_failures = 0;
    int g_checks = 0;

    void expect_impl(bool cond, char const *expr, char const *file, int line, std::string_view msg = {})
    {
        ++g_checks;
        if(!cond) {
            ++g_failures;
            std::cerr << "[FAIL] " << file << ":" << line << ": " << expr;
            if(!msg.empty()) {
                std::cerr << " (" << msg << ")";
            }
            std::cerr << "\n";
        }
    }

#define EXPECT(expr) expect_impl(static_cast<bool>(expr), #expr, __FILE__, __LINE__)
#define EXPECT_MSG(expr, msg) expect_impl(static_cast<bool>(expr), #expr, __FILE__, __LINE__, (msg))

    bool approx_eq(double a, double b, double eps = 1e-4)
    {
        return std::isfinite(a) && std::isfinite(b) && std::abs(a - b) <= eps;
    }

    //////////////////////////////////////////////////////////////////////

    struct counting_drawer : gerber_draw_interface
    {
        size_t fill_calls{ 0 };
        size_t total_elements{ 0 };
        size_t non_finite_elements{ 0 };
        rect drawn_bounds{ DBL_MAX, DBL_MAX, -DBL_MAX, -DBL_MAX };

        void set_gerber(gerber_file *) override
        {
        }

        gerber_error_code fill_elements(gerber_draw_element const *elements, size_t num_elements, gerber_polarity, gerber_net *) override
        {
            ++fill_calls;
            total_elements += num_elements;
            for(size_t i = 0; i < num_elements; ++i) {
                auto const &el = elements[i];
                if(el.draw_element_type == draw_element_line) {
                    if(!std::isfinite(el.line.start.x) || !std::isfinite(el.line.start.y) ||
                       !std::isfinite(el.line.end.x) || !std::isfinite(el.line.end.y)) {
                        ++non_finite_elements;
                    } else {
                        drawn_bounds.expand_to_contain(el.line.start);
                        drawn_bounds.expand_to_contain(el.line.end);
                    }
                } else if(el.draw_element_type == draw_element_arc) {
                    if(!std::isfinite(el.arc.center.x) || !std::isfinite(el.arc.center.y) ||
                       !std::isfinite(el.arc.start_degrees) || !std::isfinite(el.arc.end_degrees) ||
                       !std::isfinite(el.arc.radius) || el.arc.radius < 0.0) {
                        ++non_finite_elements;
                    } else {
                        rect r = get_arc_extents(el.arc.center, el.arc.radius, el.arc.start_degrees, el.arc.end_degrees);
                        drawn_bounds.expand_to_contain(r.min_pos);
                        drawn_bounds.expand_to_contain(r.max_pos);
                    }
                }
            }
            return ok;
        }
    };

    //////////////////////////////////////////////////////////////////////

    void test_arena()
    {
        typed_arena<uint32_t, 1024 * 1024> arena;
        // alloc before init should safely return nullptr
        EXPECT(arena.alloc(16) == nullptr);

        EXPECT(arena.init());
        for(uint32_t i = 0; i < 10; ++i) {
            arena.push_back(i * 10);
        }
        EXPECT(arena.size() == 10);
        EXPECT(arena.used_size == 10 * sizeof(uint32_t));

        // pop_back must rewind used_size so next push_back overwrites the popped slot
        arena.pop_back();
        arena.pop_back();
        EXPECT(arena.size() == 8);
        EXPECT(arena.used_size == 8 * sizeof(uint32_t));

        arena.push_back(999);
        EXPECT(arena.size() == 9);
        EXPECT(arena[8] == 999);
        EXPECT(arena.used_size == 9 * sizeof(uint32_t));

        // truncate rewinds both count and used_size
        arena.truncate(3);
        EXPECT(arena.size() == 3);
        EXPECT(arena.used_size == 3 * sizeof(uint32_t));
        arena.push_back(777);
        EXPECT(arena.size() == 4);
        EXPECT(arena[3] == 777);

        // pop_back on empty is a safe no-op
        arena.clear();
        arena.pop_back();
        EXPECT(arena.empty());
        EXPECT(arena.used_size == 0);

        // re-init cleanly releases old reservation
        EXPECT(arena.init());
        arena.push_back(42);
        EXPECT(arena.size() == 1 && arena[0] == 42);
        arena.release();
        EXPECT(arena.base_address == nullptr);
    }

    //////////////////////////////////////////////////////////////////////

    void test_math_2d()
    {
        // rotate_around(90 deg, {10, 5})
        matrix rot = matrix::rotate_around(90.0, vec2d{ 10.0, 5.0 });
        vec2d pivot = transform_point(rot, vec2d{ 10.0, 5.0 });
        EXPECT(approx_eq(pivot.x, 10.0) && approx_eq(pivot.y, 5.0));
        vec2d p = transform_point(rot, vec2d{ 11.0, 5.0 });
        EXPECT(approx_eq(p.x, 10.0) && approx_eq(p.y, 6.0));

        // matrix::invert
        matrix m = matrix::multiply(matrix::translate({ 3.5, -7.25 }),
                                    matrix::multiply(matrix::rotate(37.0), matrix::scale({ 2.0, 0.5 })));
        matrix inv = matrix::invert(m);
        matrix id = matrix::multiply(m, inv);
        EXPECT(approx_eq(id.A, 1.0) && approx_eq(id.B, 0.0) && approx_eq(id.C, 0.0) && approx_eq(id.D, 1.0) &&
               approx_eq(id.X, 0.0) && approx_eq(id.Y, 0.0));

        // singular matrix inversion returns identity safely
        matrix singular{ 0.0, 0.0, 0.0, 0.0, 5.0, 6.0 };
        matrix singular_inv = matrix::invert(singular);
        EXPECT(approx_eq(singular_inv.A, 1.0) && approx_eq(singular_inv.D, 1.0) && approx_eq(singular_inv.X, 0.0));

        // get_arc_extents CW & CCW
        rect ccw = get_arc_extents({ 0.0, 0.0 }, 10.0, 0.0, 180.0);
        EXPECT(approx_eq(ccw.min_pos.x, -10.0) && approx_eq(ccw.max_pos.x, 10.0));
        EXPECT(approx_eq(ccw.min_pos.y, 0.0) && approx_eq(ccw.max_pos.y, 10.0));

        rect cw = get_arc_extents({ 0.0, 0.0 }, 10.0, 180.0, 0.0);
        EXPECT(approx_eq(cw.min_pos.x, -10.0) && approx_eq(cw.max_pos.x, 10.0));
        EXPECT(approx_eq(cw.min_pos.y, 0.0) && approx_eq(cw.max_pos.y, 10.0));

        rect cw_bottom = get_arc_extents({ 0.0, 0.0 }, 10.0, 0.0, -180.0);
        EXPECT(approx_eq(cw_bottom.min_pos.x, -10.0) && approx_eq(cw_bottom.max_pos.x, 10.0));
        EXPECT(approx_eq(cw_bottom.min_pos.y, -10.0) && approx_eq(cw_bottom.max_pos.y, 0.0));

        // rect::is_empty_rect on sentinel and degenerate rects
        rect sentinel(DBL_MAX, DBL_MAX, -DBL_MAX, -DBL_MAX);
        rect zero_rect(0.0, 0.0, 0.0, 0.0);
        rect inverted_rect(5.0, 5.0, 2.0, 2.0);
        rect unit_rect(0.0, 0.0, 1.0, 1.0);
        EXPECT(sentinel.is_empty_rect());
        EXPECT(zero_rect.is_empty_rect());
        EXPECT(inverted_rect.is_empty_rect());
        EXPECT(!unit_rect.is_empty_rect());

        // NaN safety
        double nan_v = std::numeric_limits<double>::quiet_NaN();
        rect nan_rect(nan_v, 0.0, 1.0, 1.0);
        EXPECT(!nan_rect.overlaps_rect(unit_rect));
        EXPECT(!unit_rect.overlaps_rect(nan_rect));
        EXPECT(!line_intersects_rect(nan_rect, vec2f{ 0.0f, 0.0f }, vec2f{ 1.0f, 1.0f }));
        EXPECT(!line_intersects_rect(unit_rect, vec2f{ static_cast<float>(nan_v), 0.0f }, vec2f{ 1.0f, 1.0f }));
        EXPECT(line_intersects_rect(unit_rect, vec2f{ -1.0f, 0.5f }, vec2f{ 2.0f, 0.5f }));
    }

    //////////////////////////////////////////////////////////////////////

    void test_reader()
    {
        // Non-NUL-terminated buffer test
        std::vector<char> raw = { '-', '1', '2', '.', '3', '4', '5' };
        gerber_reader r;
        EXPECT(r.open(raw.data(), raw.size()) == ok);
        double d = 0.0;
        size_t len = 0;
        EXPECT(r.get_double(&d, &len) == ok);
        EXPECT(approx_eq(d, -12.345, 1e-6));
        EXPECT(len == 6);    // length counts digits + decimal point (excluding sign)
        EXPECT(r.eof());

        // Reject NaN/Inf in get_double
        char const *nan_str = "NaN";
        EXPECT(r.open(nan_str, 3) == ok);
        EXPECT(r.get_double(&d) != ok);

        char const *inf_str = "inf";
        EXPECT(r.open(inf_str, 3) == ok);
        EXPECT(r.get_double(&d) != ok);

        // Large 64-bit integer & overflow rejection
        char const *big_int = "123456789012";
        EXPECT(r.open(big_int, std::strlen(big_int)) == ok);
        int64_t i64 = 0;
        EXPECT(r.get_int64(&i64) == ok);
        EXPECT(i64 == 123456789012LL);

        char const *overflow_int = "99999999999999999999999";
        EXPECT(r.open(overflow_int, std::strlen(overflow_int)) == ok);
        EXPECT(r.get_int64(&i64) != ok);

        // read_short with high-bit bytes (no sign extension)
        char const high_bytes[2] = { static_cast<char>(0xFF), static_cast<char>(0x80) };
        EXPECT(r.open(high_bytes, 2) == ok);
        uint32_t val = 0;
        EXPECT(r.read_short(&val, 2) == ok);
        EXPECT(val == 0xFF80u);

        // skip / rewind clamping
        char const *abc = "abc";
        EXPECT(r.open(abc, 3) == ok);
        r.skip(100);
        EXPECT(r.eof());
        EXPECT(r.file_pos == 3);
        r.rewind(100);
        EXPECT(r.file_pos == 0);

        // tokenize_keep_empty
        std::vector<std::string> tokens;
        tokenize("a,,b,", tokens, ",", tokenize_keep_empty);
        EXPECT(tokens.size() == 4);
        if(tokens.size() == 4) {
            EXPECT(tokens[0] == "a");
            EXPECT(tokens[1].empty());
            EXPECT(tokens[2] == "b");
            EXPECT(tokens[3].empty());
        }
    }

    //////////////////////////////////////////////////////////////////////

    void test_macros_and_expressions()
    {
        // Parenthesized expression: 2x(3+4-5) = 4mm diameter circle -> bounds [-2, 2]
        char const *expr_gbr =
            "%FSLAX26Y26*%\n"
            "%MOMM*%\n"
            "%AMTESTM*\n"
            "1,1,2x(3+4-5),0,0*%\n"
            "%ADD10TESTM*%\n"
            "D10*\n"
            "X0Y0D03*\n"
            "M02*\n";
        {
            gerber_file f;
            EXPECT(f.parse_memory(expr_gbr, std::strlen(expr_gbr)) == ok);
            counting_drawer drawer;
            EXPECT(f.draw(drawer) == ok);
            EXPECT(drawer.fill_calls > 0);
            EXPECT(drawer.non_finite_elements == 0);
            EXPECT(approx_eq(drawer.drawn_bounds.width(), 4.0, 0.05));
            EXPECT(approx_eq(drawer.drawn_bounds.height(), 4.0, 0.05));
        }

        // Mismatched parentheses rejected
        char const *bad_paren_gbr =
            "%FSLAX26Y26*%\n"
            "%MOMM*%\n"
            "%AMBADP*\n"
            "1,1,2x(3+4,0,0*%\n"
            "%ADD10BADP*%\n"
            "D10*\n"
            "X0Y0D03*\n"
            "M02*\n";
        {
            gerber_file f;
            EXPECT(f.parse_memory(bad_paren_gbr, std::strlen(bad_paren_gbr)) != ok);
        }

        // Division by zero rejected cleanly
        char const *div_zero_gbr =
            "%FSLAX26Y26*%\n"
            "%MOMM*%\n"
            "%AMDIVZ*\n"
            "1,1,1/0,0,0*%\n"
            "%ADD10DIVZ*%\n"
            "D10*\n"
            "X0Y0D03*\n"
            "M02*\n";
        {
            gerber_file f;
            gerber_error_code err = f.parse_memory(div_zero_gbr, std::strlen(div_zero_gbr));
            counting_drawer drawer;
            gerber_error_code draw_err = (err == ok) ? f.draw(drawer) : err;
            EXPECT(draw_err != ok);
        }

        // Untrusted huge variable ID DoS ($2000000000=1*) rejected without OOM
        char const *huge_var_gbr =
            "%FSLAX26Y26*%\n"
            "%MOMM*%\n"
            "%AMDOS*\n"
            "$2000000000=1*\n"
            "1,1,$1,0,0*%\n"
            "%ADD10DOS,1.0*%\n"
            "D10*\n"
            "X0Y0D03*\n"
            "M02*\n";
        {
            gerber_file f;
            gerber_error_code err = f.parse_memory(huge_var_gbr, std::strlen(huge_var_gbr));
            counting_drawer drawer;
            gerber_error_code draw_err = (err == ok) ? f.draw(drawer) : err;
            EXPECT(draw_err != ok);
        }

        // Outline primitive (4) valid & malformed vertex count
        char const *outline_gbr =
            "%FSLAX26Y26*%\n"
            "%MOMM*%\n"
            "%AMTRI*\n"
            "4,1,3,0,0,2,0,1,2,0,0,0*%\n"
            "%ADD10TRI*%\n"
            "D10*\n"
            "X0Y0D03*\n"
            "M02*\n";
        {
            gerber_file f;
            EXPECT(f.parse_memory(outline_gbr, std::strlen(outline_gbr)) == ok);
            counting_drawer drawer;
            EXPECT(f.draw(drawer) == ok);
            EXPECT(drawer.fill_calls > 0 && drawer.non_finite_elements == 0);
            EXPECT(approx_eq(drawer.drawn_bounds.width(), 2.0, 0.05));
            EXPECT(approx_eq(drawer.drawn_bounds.height(), 2.0, 0.05));
        }

        char const *bad_outline_gbr =
            "%FSLAX26Y26*%\n"
            "%MOMM*%\n"
            "%AMBADTRI*\n"
            "4,1,-5,0,0,1,0,0,1,0*%\n"
            "%ADD10BADTRI*%\n"
            "D10*\n"
            "X0Y0D03*\n"
            "M02*\n";
        {
            gerber_file f;
            gerber_error_code err = f.parse_memory(bad_outline_gbr, std::strlen(bad_outline_gbr));
            counting_drawer drawer;
            gerber_error_code draw_err = (err == ok) ? f.draw(drawer) : err;
            EXPECT(draw_err != ok);
        }
    }

    //////////////////////////////////////////////////////////////////////

    void test_gerber_parser_regressions()
    {
        // Mid-file %AD must not overwrite prior net, and G36/G37 must preserve current_aperture
        char const *midfile_and_region_gbr =
            "%FSLAX26Y26*%\n"
            "%MOMM*%\n"
            "%ADD10C,1.0*%\n"
            "D10*\n"
            "X1000000Y1000000D03*\n"
            "%ADD11C,2.0*%\n"
            "G36*\n"
            "X5000000Y5000000D02*\n"
            "X7000000Y5000000D01*\n"
            "X7000000Y7000000D01*\n"
            "X5000000Y7000000D01*\n"
            "X5000000Y5000000D01*\n"
            "G37*\n"
            "X10000000Y10000000D03*\n"
            "M02*\n";
        {
            gerber_file f;
            EXPECT(f.parse_memory(midfile_and_region_gbr, std::strlen(midfile_and_region_gbr)) == ok);
            counting_drawer drawer;
            EXPECT(f.draw(drawer) == ok);
            // Expect 3 shapes: first D10 flash, region, post-G37 D10 flash
            EXPECT(drawer.fill_calls == 3);
            EXPECT(drawer.non_finite_elements == 0);
        }

        // Stray G37* without G36* must return error without crashing
        char const *stray_g37_gbr =
            "%FSLAX26Y26*%\n"
            "%MOMM*%\n"
            "%ADD10C,1.0*%\n"
            "D10*\n"
            "G37*\n"
            "M02*\n";
        {
            gerber_file f;
            EXPECT(f.parse_memory(stray_g37_gbr, std::strlen(stray_g37_gbr)) != ok);
        }

        // Standard Polygon P aperture (valid & invalid side count)
        char const *poly_gbr =
            "%FSLAX26Y26*%\n"
            "%MOMM*%\n"
            "%ADD10P,4.0X6X30X1.0*%\n"
            "D10*\n"
            "X0Y0D03*\n"
            "M02*\n";
        {
            gerber_file f;
            EXPECT(f.parse_memory(poly_gbr, std::strlen(poly_gbr)) == ok);
            counting_drawer drawer;
            EXPECT(f.draw(drawer) == ok);
            EXPECT(drawer.fill_calls >= 1 && drawer.non_finite_elements == 0);
        }

        char const *bad_poly_gbr =
            "%FSLAX26Y26*%\n"
            "%MOMM*%\n"
            "%ADD10P,4.0X999999*%\n"
            "D10*\n"
            "X0Y0D03*\n"
            "M02*\n";
        {
            gerber_file f;
            EXPECT(f.parse_memory(bad_poly_gbr, std::strlen(bad_poly_gbr)) != ok);
        }

        // Single-quadrant arc (G74*)
        char const *sq_arc_gbr =
            "%FSLAX26Y26*%\n"
            "%MOMM*%\n"
            "%ADD10C,0.5*%\n"
            "D10*\n"
            "G74*\n"
            "G03*\n"
            "X10000000Y0D02*\n"
            "X0Y10000000I10000000J0D01*\n"
            "M02*\n";
        {
            gerber_file f;
            EXPECT(f.parse_memory(sq_arc_gbr, std::strlen(sq_arc_gbr)) == ok);
            counting_drawer drawer;
            EXPECT(f.draw(drawer) == ok);
            EXPECT(drawer.fill_calls >= 1 && drawer.non_finite_elements == 0);
        }

        // %TD*% clears object attributes without wiping %TF file attributes; classify priority
        char const *attr_gbr =
            "%TF.FileFunction,Soldermask,Top*%\n"
            "%TO.AperFunction,SMDPad*%\n"
            "%TD*%\n"
            "%FSLAX26Y26*%\n"
            "%MOMM*%\n"
            "%ADD10C,1.0*%\n"
            "D10*\n"
            "X0Y0D03*\n"
            "M02*\n";
        {
            gerber_file f;
            EXPECT(f.parse_memory(attr_gbr, std::strlen(attr_gbr)) == ok);
            EXPECT(f.attributes.empty());
            EXPECT(f.file_attributes.find("FileFunction") != f.file_attributes.end());
            EXPECT(f.layer_type == layer::soldermask_top);
        }
    }

    //////////////////////////////////////////////////////////////////////

    void test_excellon_drill()
    {
        // Comments before M48, explicit decimal coords, T01X...Y..., modal G01 routing
        char const *drill =
            "; Drill test file\n"
            "; Second comment\n"
            "M48\n"
            "METRIC,TZ\n"
            "T1C1.0\n"
            "%\n"
            "T01X10.5Y-5.25\n"
            "G00X0.0Y0.0\n"
            "M15\n"
            "G01X5.0Y0.0\n"
            "X5.0Y5.0\n"
            "M16\n"
            "M30\n";
        {
            gerber_file f;
            EXPECT(f.parse_memory(drill, std::strlen(drill)) == ok);
            EXPECT(f.layer_type == layer::drill);
            counting_drawer drawer;
            EXPECT(f.draw(drawer) == ok);
            EXPECT(drawer.fill_calls >= 3);
            EXPECT(drawer.non_finite_elements == 0);
            // Drill at (10.5, -5.25) with radius 0.5 -> max X >= 10.9, min Y <= -5.7
            EXPECT(drawer.drawn_bounds.max_pos.x >= 10.9);
            EXPECT(drawer.drawn_bounds.min_pos.y <= -5.7);
        }

        // Malformed ;FILE_FORMAT=99:99 comment safely ignored (keeps valid default format, no UB/DoS)
        char const *bad_drill =
            "M48\n"
            ";FILE_FORMAT=99:99\n"
            "METRIC\n"
            "T1C1.0\n"
            "%\n"
            "T1\n"
            "X100Y100\n"
            "M30\n";
        {
            gerber_file f;
            EXPECT(f.parse_memory(bad_drill, std::strlen(bad_drill)) == ok);
            counting_drawer drawer;
            EXPECT(f.draw(drawer) == ok);
            EXPECT(drawer.non_finite_elements == 0);
        }
    }

    //////////////////////////////////////////////////////////////////////

    void test_misc_utilities()
    {
        // Enums & error strings (no SIOF, all opcodes named, no trailing space on nop)
        EXPECT(std::format("{}", opcode_nop) == "nop");
        EXPECT(std::format("{}", opcode_open_bracket) == "open_bracket");
        EXPECT(std::format("{}", opcode_close_bracket) == "close_bracket");
        EXPECT(std::format("{}", opcode_unary_minus) == "unary_minus");
        EXPECT(std::format("{}", opcode_unary_plus) == "unary_plus");
        EXPECT(std::string_view(get_error_text(ok)) == "ok");

        // Stats fixes
        gerber_stats stats;
        stats.add_aperture(1, 10, aperture_type_circle, nullptr);
        stats.add_new_d_list(10);
        EXPECT(stats.increment_d_list_count(10, 5, 1) == ok);
        EXPECT(!stats.d_codes.empty() && stats.d_codes[0]->count == 5);

        // Log safety with log_level_none
        gerber_log_level prev = log_level.load(std::memory_order_relaxed);
        log_set_level(log_level_none);
        gerber_log_context ctx{ "test", log_level_debug };
        gerber_lib::log(log_level_none, ctx, "should be ignored");
        log_set_level(prev);

        // SCOPED defer macro
        int counter = 0;
        {
            auto guard = SCOPED([&] { counter += 1; });
            EXPECT(counter == 0);
        }
        EXPECT(counter == 1);
    }

    //////////////////////////////////////////////////////////////////////

    void test_analytic_hooks()
    {
        struct analytic_counter : gerber_draw_interface
        {
            size_t circles{ 0 };
            size_t capsules{ 0 };
            size_t arcs{ 0 };
            size_t contours{ 0 };

            void set_gerber(gerber_file *) override
            {
            }

            gerber_error_code fill_elements(gerber_draw_element const *, size_t, gerber_polarity, gerber_net *) override
            {
                ++contours;
                return ok;
            }

            bool draw_analytic_circle(vec2d const &, double, gerber_polarity, gerber_net *, gerber_error_code &err) override
            {
                ++circles;
                err = ok;
                return true;
            }

            bool draw_analytic_capsule(vec2d const &, vec2d const &, double, gerber_polarity, gerber_net *, gerber_error_code &err) override
            {
                ++capsules;
                err = ok;
                return true;
            }

            bool draw_analytic_arc(vec2d const &, double, double, double, double, gerber_polarity, gerber_net *, gerber_error_code &err) override
            {
                ++arcs;
                err = ok;
                return true;
            }
        };

        char const *gbr =
            "%FSLAX26Y26*%\n"
            "%MOMM*%\n"
            "%ADD10C,1.0*%\n"
            "%ADD11O,3.0X1.0*%\n"
            "%ADD12R,2.0X1.0*%\n"
            "D10*\n"
            "X0Y0D03*\n"                        // circle flash
            "X0Y0D02*\n"
            "X5000000Y0D01*\n"                  // linear capsule trace
            "G75*\n"
            "G03*\n"
            "X0Y5000000I-5000000J0D01*\n"       // circular arc trace
            "G01*\n"
            "D11*\n"
            "X10000000Y0D03*\n"                 // oval/obround capsule
            "D12*\n"
            "X15000000Y0D03*\n"                 // rectangle contour
            "M02*\n";

        gerber_file f;
        EXPECT(f.parse_memory(gbr, std::strlen(gbr)) == ok);
        analytic_counter ac;
        EXPECT(f.draw(ac) == ok);
        EXPECT(ac.circles == 1);
        EXPECT(ac.capsules == 2);
        EXPECT(ac.arcs == 1);
        EXPECT(ac.contours == 1);
    }

    //////////////////////////////////////////////////////////////////////

    void test_corpus(std::filesystem::path const &corpus_dir)
    {
        std::error_code ec;
        if(!std::filesystem::exists(corpus_dir, ec) || !std::filesystem::is_directory(corpus_dir, ec)) {
            std::cerr << "[FAIL] Corpus directory not found: " << corpus_dir << "\n";
            ++g_failures;
            return;
        }

        std::vector<std::filesystem::path> files;
        for(auto const &entry : std::filesystem::directory_iterator(corpus_dir, ec)) {
            if(entry.is_regular_file(ec)) {
                files.push_back(entry.path());
            }
        }
        std::sort(files.begin(), files.end());
        EXPECT(!files.empty());

        size_t parsed_ok = 0;
        size_t expected_unsupported = 0;
        for(auto const &p : files) {
            auto u8 = p.u8string();
            std::string path_str(reinterpret_cast<char const *>(u8.data()), u8.size());
            std::string fname = p.filename().string();
            gerber_file f;
            gerber_error_code err = f.parse_file(path_str.c_str());

            // Known unsupported X2 %AB (aperture block) samples
            bool const uses_aperture_blocks =
                (fname == "4-11-6_Block_with_different_orientations.gbr" || fname == "4-6-4_Nested_blocks.gbr");
            if(uses_aperture_blocks) {
                EXPECT_MSG(err == error_unsupported_command,
                           std::format("expected unsupported_command for {}, got {}", fname, get_error_text(err)));
                ++expected_unsupported;
                continue;
            }

            EXPECT_MSG(err == ok, std::format("parse_file failed for {}: {}", fname, get_error_text(err)));
            if(err == ok) {
                ++parsed_ok;
                counting_drawer drawer;
                gerber_error_code draw_err = f.draw(drawer);
                EXPECT_MSG(draw_err == ok, std::format("draw failed for {}: {}", fname, get_error_text(draw_err)));
                EXPECT_MSG(drawer.non_finite_elements == 0, std::format("non-finite elements in {}", fname));
            }
        }
        std::cout << "Corpus: parsed & drew " << parsed_ok << "/" << (files.size() - expected_unsupported)
                  << " supported files (" << expected_unsupported << " expected unsupported %AB files)\n";
    }
}    // namespace

//////////////////////////////////////////////////////////////////////

int main(int argc, char **argv)
{
    log_set_level(log_level_error);

    test_arena();
    test_math_2d();
    test_reader();
    test_macros_and_expressions();
    test_gerber_parser_regressions();
    test_excellon_drill();
    test_misc_utilities();
    test_analytic_hooks();

    if(argc > 1 && argv[1] != nullptr && argv[1][0] != '\0') {
        test_corpus(std::filesystem::path(argv[1]));
    }

    if(g_failures != 0) {
        std::cerr << g_failures << " failure(s) out of " << g_checks << " checks.\n";
        return 1;
    }
    std::cout << "All " << g_checks << " checks passed.\n";
    return 0;
}
