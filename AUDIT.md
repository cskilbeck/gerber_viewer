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

- [ ] **P1-01: `gerber_reader::get_double()` never applies negative sign** (`gerber_lib/gerber_reader.cpp:289-328`)
- [ ] **P1-02: Aperture macro Shunting-Yard `flush_stack` pops `(` on binary operators** (`gerber_lib/gerber_aperture.cpp:107-115, 221-259`)
- [ ] **P1-03: Mid-file `%AD` overwrites previous net's aperture & swallows errors** (`gerber_lib/gerber_lib.cpp:933-970`)
- [ ] **P1-04: `G36*` wipes `state.current_aperture = 0`, breaking post-`G37*` draws** (`gerber_lib/gerber_lib.cpp:2272`)
- [ ] **P1-05: Standard Polygon (`P`) aperture always fails (`parameters.size() < 5`) & stub `fill_polygon()`** (`gerber_lib/gerber_lib.cpp:2577, 3204`)
- [ ] **P1-06: `parse_m_code()` returns `bool` while using `CHECK()` (errors become EOF)** (`gerber_lib/gerber_lib.cpp:861-891`)
- [ ] **P1-07: Single-quadrant arc angle math (`calculate_arc_sq`) & modal `D02`/`D03` arc call** (`gerber_lib/gerber_lib.cpp:107-186, 2260-2266, 2343-2347`)
- [ ] **P1-08: Macro primitive geometry/bounds/polarity bugs (`line20`, `outline`, `polygon`, `line21`, double `aperture_matrix`)** (`gerber_lib/gerber_lib.cpp:1904-2040, 2444-2446, 2589-2713`)
- [ ] **P1-09: Excellon drill parser bugs (explicit decimals, modal `G01` routing, `T01X...Y...`, `;` comments before `M48`, duplicate tool leak)** (`gerber_lib/gerber_drill.cpp:18-99, 317, 338, 406`)
- [ ] **P1-10: Gerber state persistence & command bugs (`AS`/`MI`/`MO` reset `net_state`; `OF`/`SF`/`G70`/`G71` mutate old nets; `SR` missing `unit_scale`; `KO` bounds & copy; `MI` order; modal `D01`/`D03` at same coords; `TD*` wipes `TF`; `tokenize_keep_empty`; `classify()` shadowing & `G04` comments; `draw_arc` `acos` NaN & negative inner radius)** (`gerber_lib/gerber_lib.cpp`, `gerber_lib/gerber_net.cpp`, `gerber_lib/gerber_reader.h`)
- [ ] **P1-11: HiDPI / pixel-density viewport mismatch across render passes** (`gerber_explorer/gpu_render.cpp:55-80, 187-189, 410-412, 463-464, 516-518, 613-617`)
- [ ] **P1-12: `line2` AA disabled by `ONE` blend factor & quad height clipping** (`gerber_explorer/gpu_base.cpp:386-397`, `shaders_hlsl/line2.*`, `shaders_msl/line2.*`)
- [ ] **P1-13: Viewport zero/negative size NaN/wraparound, `viewport_width = window_height` typo, Ctrl-click `zoom_anim` bug** (`gerber_explorer/gerber_explorer.cpp:520-530, 824-825, 2019-2046`, `gerber_explorer/gpu_matrix.cpp:42-64`, `gerber_explorer/gpu_render.cpp:79-80`)
- [ ] **P1-14: Inverted layers vanish when outline layer has no ready mask + unchecked `selected_layer->drawer`** (`gerber_explorer/gpu_render.cpp:218, 254-265`)
- [ ] **P1-15: Uncaught `nlohmann::json::type_error` in `settings_t::from_json()` & throwing `create_directories()` at static init** (`gerber_explorer/settings.h:83-94`, `gerber_explorer/gpu_window.cpp:26`, `gerber_explorer/util.cpp:98-100`)
- [ ] **P1-16: NativeFileDialog path leaks & Windows UTF-8 / ANSI codepage path corruption** (`gerber_explorer/gerber_explorer.cpp:978-1025, 1112, 1368`, `gerber_explorer/util.cpp:37, 57-68`)
- [ ] **P1-17: Signed `char` UB in `<cctype>` calls (`tolower`, `toupper`, `isdigit`)** (`gerber_lib/gerber_util.cpp:15`, `gerber_lib/gerber_reader.cpp:305`, `gerber_lib/gerber_lib.cpp:408, 1085-1115`, `gerber_explorer/gpu_colors.h:175`)
- [ ] **P1-18: Untrusted-input DoS & UB in parsers (`$2000000000=1*` OOM, unbounded `num_sides`, div-by-zero, `from_chars` NaN/Inf, 32-bit coord overflow, `FILE_FORMAT` DoS, `skip()` past EOF, `read_short()` sign-extension, `filesystem::exists` exceptions)** (`gerber_lib/gerber_aperture.cpp`, `gerber_lib/gerber_lib.cpp`, `gerber_lib/gerber_reader.cpp`, `gerber_lib/gerber_drill.cpp`)
- [ ] **P1-19: CI & CMake portability fixes (`-DUSE_STATIC_RUNTIME` -> `-DSTATIC_RUNTIME`, Ubuntu Vulkan/SDL3 deps, macOS LLVM `ar`/`ranlib` detection & `install_name_tool`/`codesign`, `_XM_ARM_NEON_INTRINSICS_` on Intel Mac, unconditional AVX2 & `-ffast-math`, DXC `URL_HASH` & host arch)** (`.github/workflows/releaser.yml`, `CMakeLists.txt`, `cmake/*.cmake`, `third_party/CMakeLists.txt`, `gerber_explorer/CMakeLists.txt`)

---

## P2 — Medium (Error Handling, Secondary Races, Logging, Edge Cases)

- [ ] **P2-01: Unchecked `SDL_GPU` creation/mapping/pass returns, Release `debug_mode = true`, and `uint32_t` GPU buffer size overflow** (`gerber_explorer/gpu_base.cpp`, `gerber_explorer/gpu_drawer.cpp`, `gerber_explorer/gpu_render.cpp`)
- [ ] **P2-02: Secondary data races (`next_index`, `is_outline_layer`, `entity_flags`, `settings.tesselation_quality`, `l->invert`), worker exception handling, and `loaded_layers`/aborted-load leaks** (`gerber_explorer/gerber_explorer.cpp`, `gerber_explorer/job_pool.cpp`)
- [ ] **P2-03: `gerber_log` OOB on `log_level_none`, data races, unreachable `SAFE_TRAP()`, non-monotonic clock, uncaught `std::format_error`** (`gerber_lib/gerber_log.h`, `gerber_lib/gerber_log.cpp`)
- [ ] **P2-04: `SCOPED` macro namespace typo & dangling ref; non-monotonic `util.h::get_time()`; SIOF in `error_names_map`/`*_names_map` & 4 missing `gerber_opcode` names** (`gerber_lib/gerber_util.h`, `gerber_explorer/util.h`, `gerber_lib/gerber_error.cpp`, `gerber_lib/gerber_enums.cpp`)
- [ ] **P2-05: Misordered `layer_defaults` table, unvalidated `settings.board_view`/`tesselation_quality`, stuck `measure_mode`/relative cursor on focus loss, multiple outline layers** (`gerber_explorer/gerber_explorer.cpp`, `gerber_explorer/gerber_drawer.h`, `gerber_explorer/gerber_drawer.cpp`)
- [ ] **P2-06: `gerber_drawer::release()` misses `mask.release()`, stale `entity_flags`, unchecked `TESS_UNDEF` & `tessNewTess` in `create_mask()`** (`gerber_explorer/gerber_drawer.cpp`)
- [ ] **P2-07: `gpu_colors.h` inverted `lerp()`, signed `<< 24` UB, unclamped channel bleed** (`gerber_explorer/gpu_colors.h`)
- [ ] **P2-08: `rect::is_empty_rect()` on sentinel rects & `NaN` in `overlaps_rect()`/`line_intersects_rect()`** (`gerber_lib/gerber_2d.h`, `gerber_lib/gerber_2d.cpp`)
- [ ] **P2-09: `gerber_file::reset()` dangling `region_start_node` & uninitialized state; non-`explicit` self-registering `gerber_net_state(gerber_image *)`** (`gerber_lib/gerber_lib.cpp`, `gerber_lib/gerber_state.h`, `gerber_lib/gerber_image.h`, `gerber_lib/gerber_draw.h`, `gerber_lib/gerber_net.h`, `gerber_lib/gerber_net.cpp`)
- [ ] **P2-10: `gpu_3d_drawer` `float * int64_t` precision loss, `polarity_negative` handling, `export_stl` unchecked `fwrite`** (`gerber_explorer/gpu_3d_drawer.cpp`)

---

## P3 — Low (Performance, Cleanup, Testing)

- [ ] **P3-01: Persistent overlay VBO instead of per-frame GPU buffer alloc/submit** (`gerber_explorer/gpu_render.cpp:599-605`)
- [ ] **P3-02: Minor cleanups & edge cases** (`gerber_explorer.cpp:2168-2200` dead sort, `util.cpp:274` empty `labels` underflow, `gerber_stats.cpp:85` ignored `count` & `const`, unused HLSL `arc`/`line` shaders, MinGW `WIN32_EXECUTABLE`, multi-config macOS Debug bundle)
- [ ] **P3-03: Add automated CTest suite exercising `gerber_lib` + `gerber_test_files/` under ASan/UBSan**
