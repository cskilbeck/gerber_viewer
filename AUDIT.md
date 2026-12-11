# Gerber Explorer Code Audit & Remediation Tracker

Persistent tracking checklist of issues identified during the full codebase audit (`gerber_lib`, `gerber_explorer`, HLSL/MSL shaders, CMake/CI). Check items off and add brief notes as each is resolved and verified.

---

## P0 — Critical (Crashes, UAF, Deadlocks, Data Corruption, Broken Backends)

- [x] **P0-01: ImGui `PushStyleColor`/`PopStyleColor` mismatch on Flip X & Flip Y toolbar buttons**
  - **Where:** `gerber_explorer/gerber_explorer.cpp`
  - **Resolution:** Captured `flip_x_pushed` / `flip_y_pushed` before `PushStyleColor` and popped based on the captured state.

- [x] **P0-02: Use-after-free races on `gerber_layer *`, `active_entity`, and `drawer->mask`**
  - **Where:** `gerber_explorer/gerber_explorer.cpp`, `gerber_explorer/gerber_explorer.h`
  - **Resolution:** Added move-only `layer_job_guard` RAII token so `job_count` increments synchronously before `pool.add_job()` and decrements on completion/cancellation/exception; re-bound `active_entity` to the newly active drawer when swapping in `on_render()`; routed `set_outline_layer()` through `tesselate_layer()` so mask creation writes to the idle drawer and swaps on the main thread; snapshotted `tesselation_quality`/`invert` and made `next_index` atomic.

- [x] **P0-03: Deadlocks in `job_pool::shut_down()`, `load_gerber()`, `on_render()`, plus destructor UB**
  - **Where:** `gerber_explorer/job_pool.h`, `gerber_explorer/job_pool.cpp`, `gerber_explorer/gerber_explorer.cpp`
  - **Resolution:** Added `shutting_down` guard under `queue_mutex` (rejects new jobs, checked after `cv.wait`); declared `workers` last in `job_pool` and called `shut_down()` in `~job_pool()`; clamped default worker count to `>= 1`; wrapped worker job execution in `try/catch`; ran initial tessellation directly inside `load_gerber()` with `std::unique_ptr<gerber_layer>` and `stop_token` checks, removing the blocking `while(!loaded)` sleep loop; replaced `on_render()`'s `while(pool.get_info().active != 0)` busy-spin with non-blocking `retesselating` check.

- [x] **P0-04: `typed_arena::pop_back()` fails to rewind `used_size` & multi-contour vertex corruption**
  - **Where:** `gerber_lib/gerber_arena.h`, `gerber_explorer/gerber_drawer.cpp`
  - **Resolution:** `typed_arena::pop_back()` now guards `count == 0` and rewinds `used_size = count * sizeof(U)`; added `truncate(size_t)`; updated `gerber_drawer::fill_elements()` to compare against `offset`, truncate culled contours back to `offset`, and recheck `size() - offset < 3` after `pop_back()`.

- [x] **P0-05: `gerber_arena` virtual memory safety bugs**
  - **Where:** `gerber_lib/gerber_arena.h`, `gerber_lib/gerber_arena.cpp`
  - **Resolution:** Clamped `commit_size` to `reserve_size - committed_size`; mapped POSIX `MAP_FAILED` to `nullptr`; guarded `base_address == nullptr`, overflow-safe bounds checks, and transactional `used_size` update; used placement `new` + null checks in `push_back`/`emplace_back`/`increase_size_to`; enforced trivial destructibility & alignment via `static_assert`; released before re-init; replaced global page-size dependency with function-local static `get_system_page_size()`.

- [x] **P0-06: Linux/Vulkan SPIR-V descriptor collision & HLSL vertex attribute mismatch**
  - **Where:** `gerber_explorer/shaders_hlsl/blit.frag.hlsl`, `selection.frag.hlsl`, `layer.vert.hlsl`
  - **Resolution:** Added `#ifdef __spirv__ [[vk::combinedImageSampler]]` on `cover_texture`/`cover_sampler` in both fragment shaders (verified `OpTypeSampledImage` at set 2 binding 0 via `dxc -spirv` and zero warnings on DXIL); changed `layer.vert.hlsl` `entity_id` from `int` to `uint`.

- [x] **P0-07: GPU buffer leaks on layer delete/shutdown, missing `SDL_WaitForGPUIdle`, pipeline double-free**
  - **Where:** `gerber_explorer/gerber_explorer.cpp`, `gerber_explorer/gpu_base.cpp`
  - **Resolution:** Added `destroy_layer()` releasing `gpu_resources` before `delete` across all deletion paths and `on_closed()` (plus draining `loaded_layers`); called `SDL_WaitForGPUIdle` in `on_closed()` and `device::shutdown()`; nulled `color_lines` and `layer_fill_wireframe` in `pipelines::cleanup()`.

- [x] **P0-08: 2D matrix & arc extent math bugs**
  - **Where:** `gerber_lib/gerber_2d.cpp`
  - **Resolution:** Fixed row-vector multiplication order in `matrix::rotate_around()`; fixed `B`/`C` swap and near-singular guard in `matrix::invert()`; normalized `fabs(radius)` and swapped `start_degrees`/`end_degrees` for CW arcs in `get_arc_extents()`.

- [x] **P0-09: Critical `gerber_lib` crashes, OOB reads, and double-free bugs**
  - **Where:** `gerber_lib/gerber_reader.cpp`, `gerber_lib.cpp`, `gerber_aperture.cpp`, `gerber_log.cpp`, `gerber_image.h`, `gerber_stats.h`, `gerber_aperture.h`, `gerber_lib.h`
  - **Resolution:** Fixed `gerber_reader::open(data, size)` pointer format (`{:p}` + `void const *`); guarded `G37*` null `region_start_node`; validated Outline macro stack size/range and fixed `required_without` closing-vertex logic + leak via `std::unique_ptr`; enforced minimum parameter counts for standard apertures and guarded `get_description()`, `draw()`, `draw_linear_rectangle()`, and `parse_gerber_segment()`; guarded empty `name` and `points.size()` underflow; guarded `log_emitter_function != nullptr` and clamped log-level arrays; deleted copy ops on `gerber_image`, `gerber_stats`, `gerber_aperture`, and `gerber_file` and default-initialized raw pointers/members.

- [x] **P0-10: Inverted 3D hole walls, picking/arc infinite loops, and `edge_grid` div-by-zero**
  - **Where:** `gerber_explorer/gpu_3d_drawer.cpp`, `gerber_explorer/gerber_drawer.cpp`
  - **Resolution:** Removed inverted `is_hole` side-wall winding reversal in `extrude_polygon()` and `extrude_conformal_region()`; fixed `flag_touching_entities()`, `flag_entities_at_point()`, `find_entities_at_point()`, `set_gerber()`, and `create_mask()` to iterate per contour with `s <= end` and size guards (and `double` precision in Clipper scaling); replaced float-increment arc loops with clamped integer step counts; guarded empty `paths` and `cell_size <= 0` with `std::floor` in `edge_grid`.

- [x] **P0-11: Uninitialized `gpu_window::window_state` & hang/crash on `on_init()` failure**
  - **Where:** `gerber_explorer/gpu_window.h`, `gerber_explorer/gpu_window.cpp`, `gerber_explorer/gerber_explorer.cpp`
  - **Resolution:** Value-initialized `window_state_t{}`; checked `should_close` at top of `gpu_window::update()` before `SDL_WaitEvent`; tracked `imgui_backends_initialized` to guard event processing and ImGui shutdown; skipped `save_settings()` in `on_closed()` if `!init_complete`.

---

## P1 — High (Spec Correctness, Rendering, Robustness, Portability, CI)

- [x] **P1-01: `gerber_reader::get_double()` never applies negative sign** (`gerber_lib/gerber_reader.cpp`)
  - **Resolution:** Applied `if(negate) number = -number;`, rejected non-finite numbers, and read raw bytes without skipping whitespace mid-number.
- [x] **P1-02: Aperture macro Shunting-Yard `flush_stack` pops `(` on binary operators** (`gerber_lib/gerber_aperture.cpp`)
  - **Resolution:** `flush_stack()` now only pops `opcode_open_bracket` for `opcode_close_bracket` and returns `error_syntax_error` on mismatched `(` / `)`.
- [x] **P1-03: Mid-file `%AD` overwrites previous net's aperture & swallows errors** (`gerber_lib/gerber_lib.cpp`)
  - **Resolution:** Removed `net->aperture = aperture_number;`, propagated `CHECK(parse_aperture_definition(...))`, and validated `min_aperture <= aperture_number <= max_num_apertures` before insertion.
- [x] **P1-04: `G36*` wipes `state.current_aperture = 0`, breaking post-`G37*` draws** (`gerber_lib/gerber_lib.cpp`)
  - **Resolution:** Preserved `state.current_aperture` across `G36*`/`G37*` regions.
- [x] **P1-05: Standard Polygon (`P`) aperture always fails (`parameters.size() < 5`) & stub `fill_polygon()`** (`gerber_lib/gerber_lib.cpp`, `gerber_lib/gerber_lib.h`)
  - **Resolution:** Changed check to `parameters.size() < 2` with optional rotation defaulting to `0.0`, and implemented `fill_polygon()`.
- [x] **P1-06: `parse_m_code()` returns `bool` while using `CHECK()` (errors become EOF)** (`gerber_lib/gerber_lib.cpp`, `gerber_lib/gerber_lib.h`)
  - **Resolution:** Changed signature to `gerber_error_code parse_m_code(bool &done)` and propagated via `CHECK(parse_m_code(done))`.
- [x] **P1-07: Single-quadrant arc angle math (`calculate_arc_sq`) & modal `D02`/`D03` arc call** (`gerber_lib/gerber_lib.cpp`)
  - **Resolution:** Rewrote `calculate_arc_sq()` using center-to-endpoint vectors, directed CW/CCW sweep `<= 90 + eps`, and non-zero radius checks; guarded `calculate_arc()` call to only run when `aperture_state == aperture_state_on && (center_x != 0 || center_y != 0)`.
- [x] **P1-08: Macro primitive geometry/bounds/polarity bugs (`line20`, `outline`, `polygon`, `line21`, double `aperture_matrix`)** (`gerber_lib/gerber_lib.cpp`)
  - **Resolution:** Fixed `line20` perpendicular vector width, `outline`/`polygon`/`line21`/`line22` rotation around macro origin `(0,0)`, `points.clear()` & bounds checks, unified `draw_macro()` via `get_aperture_points()` (including `polygon` and `line22`), and respected both primitive exposure and `net->level->polarity`.
- [x] **P1-09: Excellon drill parser bugs (explicit decimals, modal `G01` routing, `T01X...Y...`, `;` comments before `M48`, duplicate tool leak)** (`gerber_lib/gerber_drill.cpp`)
  - **Resolution:** Added explicit decimal coordinate support, modal `route_mode` (`G00`/`G01`/`G05`), leading whitespace trimming, `;` comment skipping in `detect_excellon()`, body `T<n>C<d>` / `T<n>X...Y...` support, duplicate tool cleanup, and finite/non-negative diameter checks.
- [x] **P1-10: Gerber state persistence & command bugs (`AS`/`MI`/`MO` reset `net_state`; `OF`/`SF`/`G70`/`G71` mutate old nets; `SR` missing `unit_scale`; `KO` bounds & copy; `MI` order; modal `D01`/`D03` at same coords; `TD*` wipes `TF`; `tokenize_keep_empty`; `classify()` shadowing & `G04` comments; `draw_arc` `acos` NaN & negative inner radius)** (`gerber_lib/gerber_lib.cpp`, `gerber_lib/gerber_net.cpp`, `gerber_lib/gerber_reader.h`)
  - **Resolution:** Copied previous `gerber_net_state` on construction; allocated new `gerber_net_state` in `G70`/`G71`/`OF`/`SF`; fixed `MI` axis combination, `SR` `unit_scale` & negative check, `KO` `-DBL_MAX`/Y-bounds/`gerber_level *`, `TO`/`TD` `CHECK`, separate `file_attributes` for `TF`, `tokenize_keep_empty`, `classify()` priority + `G04` comment storage + inner layer clamp, `X`/`Y`/`D<nn>` modal `changed_state`, 1-char macro names & parameter limit check, and `draw_arc` `acos` clamp / `inner_radius > 0` guard.
- [x] **P1-11: HiDPI / pixel-density viewport mismatch across render passes** (`gerber_explorer/gpu_render.cpp`)
  - **Resolution:** Replaced `SDL_GetWindowDisplayScale` with `SDL_GetWindowPixelDensity` and applied it consistently across RT sizing, layer blits, selection/outline blits, `line2` viewport/thickness uniforms, and overlay viewport.
- [x] **P1-12: `line2` AA disabled by `ONE` blend factor & quad height clipping** (`shaders_hlsl/line2.*`, `shaders_msl/line2.*`)
  - **Resolution:** Output premultiplied `float4(final_color * alpha, alpha)` in HLSL & MSL fragment shaders and padded `quad_width_px`/`quad_height_px` by `+ 2.0` in HLSL & MSL vertex shaders.
- [x] **P1-13: Viewport zero/negative size NaN/wraparound, `viewport_width = window_height` typo, Ctrl-click `zoom_anim` bug** (`gerber_explorer/gerber_explorer.cpp`, `gerber_explorer/gpu_matrix.cpp`, `gerber_explorer/gpu_render.cpp`)
  - **Resolution:** Fixed `viewport_height = window_height`, removed redundant `new_viewport_size.divide(viewport_size)`, guarded zero/negative viewports in `on_render()`, `gpu_render()`, `make_ortho()`, `correct_aspect_ratio()`, and `zoom_at_point()`, and removed spurious `zoom_anim = mouse_mode == mouse_drag_zoom_select` from `set_mouse_mode()`.
- [x] **P1-14: Inverted layers vanish when outline layer has no ready mask + unchecked `selected_layer->drawer`** (`gerber_explorer/gpu_render.cpp`)
  - **Resolution:** Checked `has_outline_mask` (vertex/index buffers + `num_indices > 0`) for both clear-color fallback and mask draw; guarded `selected_layer->is_valid()` before dereferencing `selected_layer->drawer`.
- [x] **P1-15: Uncaught `nlohmann::json::type_error` in `settings_t::from_json()` & throwing `create_directories()` at static init** (`gerber_explorer/settings.h`, `gerber_explorer/settings.cpp`, `gerber_explorer/gpu_window.cpp`, `gerber_explorer/util.cpp`, `gerber_explorer/gerber_explorer.cpp`)
  - **Resolution:** Caught `nlohmann::json::exception` per field in `from_json()` and in `save()`; clamped loaded enum/range settings; switched `config_path()` to non-throwing `create_directories(base_path, ec)` and initialized `imgui_ini_filename` lazily inside `gpu_window::init()`.
- [x] **P1-16: NativeFileDialog path leaks & Windows UTF-8 / ANSI codepage path corruption** (`gerber_explorer/gerber_explorer.cpp`, `gerber_explorer/util.h`, `gerber_explorer/util.cpp`, `gerber_lib/gerber_reader.cpp`, `gerber_lib/gerber_lib.cpp`, `gerber_explorer/gpu_3d_drawer.h`, `gerber_explorer/gpu_3d_drawer.cpp`)
  - **Resolution:** Freed NFD paths (`NFD_PathSet_FreePathU8` / `NFD_FreePathU8`); added `path_from_utf8`/`utf8_from_path`; used `_wgetenv` on Windows; switched `gerber_reader::open`, `classify()`, `gpu_window`, and `export_stl` (using `std::ofstream` with error checks) to UTF-8 / `std::filesystem::path`.
- [x] **P1-17: Signed `char` UB in `<cctype>` calls (`tolower`, `toupper`, `isdigit`)** (`gerber_lib/gerber_util.cpp`, `gerber_lib/gerber_reader.cpp`, `gerber_lib/gerber_lib.cpp`, `gerber_explorer/gpu_colors.h`)
  - **Resolution:** Replaced raw `isdigit`/`tolower`/`toupper` calls with `unsigned char` casts or `'0'..'9'` checks (and fixed `color_from_string` empty-string check order).
- [x] **P1-18: Untrusted-input DoS & UB in parsers (`$2000000000=1*` OOM, unbounded `num_sides`, div-by-zero, `from_chars` NaN/Inf, 32-bit coord overflow, `FILE_FORMAT` DoS, `skip()` past EOF, `read_short()` sign-extension, `filesystem::exists` exceptions)** (`gerber_lib/gerber_aperture.cpp`, `gerber_lib/gerber_lib.cpp`, `gerber_lib/gerber_reader.cpp`, `gerber_lib/gerber_drill.cpp`, `gerber_lib/gerber_state.h`, `gerber_lib/gerber_util.cpp`)
  - **Resolution:** Bounded macro variable IDs, `primitive` accumulation, `polygon_number_of_sides` (`3..12`), and Excellon `FILE_FORMAT`; rejected div-by-zero and non-finite `from_chars` doubles; upgraded Gerber coordinates to overflow-checked `int64_t`; fixed `skip()`/`rewind()`, `read_short()` sign-extension, and non-throwing `std::filesystem` checks.
- [x] **P1-19: CI & CMake portability fixes (`-DUSE_STATIC_RUNTIME` -> `-DSTATIC_RUNTIME`, Ubuntu Vulkan/SDL3 deps, macOS LLVM `ar`/`ranlib` detection & `install_name_tool`/`codesign`, `_XM_ARM_NEON_INTRINSICS_` on Intel Mac, unconditional AVX2 & `-ffast-math`, unconditional `-flto` breaking MinGW GCC Release when `IPO_SUPPORTED` is `FALSE`, DXC `URL_HASH` & host arch)** (`.github/workflows/releaser.yml`, `CMakeLists.txt`, `cmake/*.cmake`, `third_party/CMakeLists.txt`, `gerber_explorer/CMakeLists.txt`)
  - **Resolution:** Fixed `-DSTATIC_RUNTIME`, updated Ubuntu Vulkan/SDL3 CI packages, checked `$ENV{CXX}` before `project()` on macOS, rewrote both symlink and `REAL_PATH` dylibs + `libunwind`, made `codesign_bundle.cmake` fatal on failure, guarded NEON by ARM64, made AVX2 opt-in (`ENABLE_AVX2`), replaced `-ffast-math`/`/fp:fast` with `-fno-math-errno -fno-trapping-math`, gated Clang `-flto` on `IPO_SUPPORTED` (fixing MinGW GCC Release), and added Windows DXC SHA-256 `URL_HASH` + ARM64 host arch selection.

---

## P2 — Medium (Error Handling, Secondary Races, Logging, Edge Cases)

- [x] **P2-01: Unchecked `SDL_GPU` creation/mapping/pass returns, Release `debug_mode = true`, and `uint32_t` GPU buffer size overflow** (`gerber_explorer/gpu_base.cpp`, `gerber_explorer/gpu_drawer.h`, `gerber_explorer/gpu_drawer.cpp`, `gerber_explorer/gpu_render.cpp`)
  - **Resolution:** Gated `SDL_CreateGPUDevice` `debug_mode` on `#ifdef _DEBUG`; destroyed `gpu` on `SDL_ClaimWindowForGPUDevice` failure; added null/error checks in `upload_to_buffer`, `render_target::init`, and `pipelines::init` (with RAII shader cleanup); added `checked_buffer_size` overflow guards, buffer creation null checks, and `flags_buffer_size` reallocation tracking in `gpu_drawer`; added `SDL_GPUTextureSupportsSampleCount` + `SDL_WaitForGPUIdle` + fallback on MSAA recreation and null buffer guards before binding in `gpu_render.cpp`.
- [x] **P2-02: Secondary data races (`next_index`, `is_outline_layer`, `entity_flags`, `settings.tesselation_quality`, `l->invert`), worker exception handling, and `loaded_layers`/aborted-load leaks** (`gerber_explorer/gerber_explorer.h`, `gerber_explorer/gerber_explorer.cpp`, `gerber_explorer/job_pool.cpp`)
  - **Resolution:** Made `next_index` atomic; snapshotted `settings.tesselation_quality`, `l->invert`, and selection `entity_flags` on the main thread before dispatching worker jobs; deferred `is_outline_layer` adoption to the main thread in `on_render()`; wrapped worker execution in `try/catch`; used `std::unique_ptr<gerber_layer>` in `load_gerber()` and drained `loaded_layers` in `on_closed()`.
- [x] **P2-03: `gerber_log` OOB on `log_level_none`, data races, unreachable `SAFE_TRAP()`, non-monotonic clock, uncaught `std::format_error`** (`gerber_lib/gerber_log.h`, `gerber_lib/gerber_log.cpp`)
  - **Resolution:** Made `log_level` and `log_emitter_function` atomic and serialized emission with a mutex; rejected `level < log_level_debug || level >= log_level_none`; switched to monotonic `steady_clock` with function-local static startup time; added null `fmt`/`context` guards, `try/catch(std::format_error)`, and moved `SAFE_TRAP()` before `std::abort()` on fatal logs.
- [x] **P2-04: `SCOPED` macro namespace typo & dangling ref; non-monotonic `util.h::get_time()`; SIOF in `error_names_map`/`*_names_map` & 4 missing `gerber_opcode` names** (`gerber_lib/gerber_util.h`, `gerber_explorer/util.h`, `gerber_lib/gerber_error.cpp`, `gerber_lib/gerber_enums.h`, `gerber_lib/gerber_enums.cpp`)
  - **Resolution:** Fixed `#define SCOPED gerber_util::deferrer <<` and stored `std::decay_t<F>` in `defer_finalizer`; switched `util.h::get_time()` to `steady_clock`; replaced global `std::map`s with zero-SIOF `switch` in `gerber_error.cpp` and function-local static map getters in `gerber_enums.cpp`; added the 4 missing `gerber_opcode` names and trimmed trailing space on `"nop"`.
- [x] **P2-05: Misordered `layer_defaults` table, unvalidated `settings.board_view`/`tesselation_quality`, stuck `measure_mode`/relative cursor on focus loss, multiple outline layers** (`gerber_explorer/gerber_explorer.h`, `gerber_explorer/gerber_explorer.cpp`, `gerber_explorer/gpu_window.cpp`, `gerber_explorer/gerber_drawer.h`, `gerber_explorer/gerber_drawer.cpp`)
  - **Resolution:** Reordered `layer_defaults` (`paste_top` before `pads_top`, `pads_bottom` before `paste_bottom`) and initialized fallback pointer `p = &layer_defaults[0]`; clamped `board_view`/`tesselation_quality`/`units`/`multisamples` on load and in drawers; added `on_window_focus()` to clear `measure_mode`/`measure_dragging`/cursor/drag state on focus loss and forwarded mouse-up events even over ImGui; checked `get_outline_layer() == nullptr` before adopting a newly loaded outline layer; null-checked `active_entity->net` and `level` in `set_active_entity()`.
- [x] **P2-06: `gerber_drawer::release()` misses `mask.release()`, stale `entity_flags`, unchecked `TESS_UNDEF` & `tessNewTess` in `create_mask()`** (`gerber_explorer/gerber_drawer.h`, `gerber_explorer/gerber_drawer.cpp`)
  - **Resolution:** Default-initialized `tesselation_quality{ medium }` and called `release()` in `~gerber_drawer()`; released `mask` and cleared `got_mask` in `clear()`/`release()`; zero-filled `entity_flags` in `set_gerber()`; checked `tessNewTess() != nullptr` and filtered `TESS_UNDEF` indices in `create_mask()`.
- [x] **P2-07: `gpu_colors.h` inverted `lerp()`, signed `<< 24` UB, unclamped channel bleed** (`gerber_explorer/gpu_colors.h`)
  - **Resolution:** Fixed inverted `colorf4::lerp()` formula; added clamping `float_to_byte()` and unsigned `uint32_t` shifts across `operator color()`, `color_from_floats()`, and both `set_alpha()` overloads.
- [x] **P2-08: `rect::is_empty_rect()` on sentinel rects & `NaN` in `overlaps_rect()`/`line_intersects_rect()`** (`gerber_lib/gerber_2d.h`, `gerber_lib/gerber_2d.cpp`)
  - **Resolution:** Fixed `rect::is_empty_rect()` to `!(max_pos.x > min_pos.x && max_pos.y > min_pos.y)`, made `rect::overlaps_rect()` and `rect::aspect_ratio()` NaN/finite-safe, and guarded `line_intersects_rect()` against NaN and non-normalized rects.
- [x] **P2-09: `gerber_file::reset()` dangling `region_start_node` & uninitialized state; non-`explicit` self-registering `gerber_net_state(gerber_image *)`** (`gerber_lib/gerber_lib.cpp`, `gerber_lib/gerber_state.h`, `gerber_lib/gerber_image.h`, `gerber_lib/gerber_draw.h`, `gerber_lib/gerber_net.h`)
  - **Resolution:** Reset all `gerber_file` state fields in `cleanup()`/`reset()`; default-initialized `gerber_draw_element()` (`draw_element_line`, `line{}`); marked `gerber_net_state(gerber_image *)` `explicit`.
- [x] **P2-10: `gpu_3d_drawer` `float * int64_t` precision loss, `polarity_negative` handling, `export_stl` unchecked `fwrite`** (`gerber_explorer/gpu_3d_drawer.cpp`)
  - **Resolution:** Clamped `tesselation_quality`, promoted coordinates to `double` with `std::llround` before `* CLIPPER_SCALE`, handled `polarity_negative` via `should_fill = (current_polarity != polarity_clear)` in `resolve_2d()`, and switched `export_stl` to UTF-8 `std::ofstream` with error checks.

---

## P3 — Low (Performance, Cleanup, Testing)

- [x] **P3-01: Persistent overlay VBO instead of per-frame GPU buffer alloc/submit** (`gerber_explorer/gerber_explorer.h`, `gerber_explorer/gerber_explorer.cpp`, `gerber_explorer/gpu_render.cpp`)
  - **Resolution:** Replaced per-frame overlay VBO allocation/submission with persistent `gpu_overlay_vbo` + `gpu_overlay_transfer` uploaded via `SDL_BeginGPUCopyPass(cmd)` on the active frame command buffer and released in `on_closed()`.
- [x] **P3-02: Minor cleanups & edge cases** (`gerber_explorer/gerber_explorer.cpp`, `gerber_explorer/util.cpp`, `gerber_lib/gerber_stats.h`, `gerber_lib/gerber_stats.cpp`, `gerber_explorer/CMakeLists.txt`, `cmake/print_size.cmake`)
  - **Resolution:** Removed dead `ordered_layers` sort in `on_render()`; null-checked icons in `IconCheckbox`/`IconButton` and guarded empty `labels` in `RightAlignButtons()`; guarded `parameter != nullptr` in `gerber_stats::add_aperture()` and fixed `increment_d_list_count()` to add `count` (non-`const`); limited shader compilation loops to `VERT_SHADERS_USED`/`FRAG_SHADERS_USED` (dropping unused `arc`/`line` shaders); restricted macOS bundle creation to Release/RelWithDebInfo; fixed missing leading zero in `print_size.cmake`.
- [x] **P3-03: Add automated CTest suite exercising `gerber_lib` + `gerber_test_files/` under ASan/UBSan** (`CMakeLists.txt`, `tests/CMakeLists.txt`, `tests/gerber_lib_tests.cpp`, `gerber_lib/gerber_lib.cpp`)
  - **Resolution:** Added CTest integration and `gerber_lib_tests` (240 checks covering arena, 2D math, reader, macros/Shunting-Yard, Gerber parser regressions, Excellon drill, utilities, and all 43 files in `gerber_test_files/`). Also fixed 4 subtle parser edge cases caught by the suite (`classify()` returning `layer::drill` for Excellon files, stray `G37*` rejecting immediately in `parse_g_code()`, standard Polygon `P` side-count `3..12` validation, and whitespace trimming on `%ADD` parameter tokens so Ucamco's `SMD_prim_21.gbr` parses cleanly). Verified 100% pass across MSVC Debug/Release, Clang-CL Debug/Release, MinGW GCC Release, and MSVC AddressSanitizer.
