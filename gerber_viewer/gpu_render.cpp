//////////////////////////////////////////////////////////////////////
// SDL_GPU rendering path for gerber_viewer
// This file contains the gpu_render() function and helpers.
// It parallels the GL rendering in on_render() (gerber_viewer.cpp).

#include "gerber_viewer.h"
#include "gerber_net.h"
#include "gpu_matrix.h"
#include "imgui.h"
#include "imgui_impl_sdlgpu3.h"

LOG_CONTEXT("gpu_render", info);

using namespace gerber;

using rect = gerber_lib::rect;
using vec2d = gerber_lib::vec2d;

static SDL_GPUSampleCount msaa_int_to_enum(int n)
{
    if(n >= 8) return SDL_GPU_SAMPLECOUNT_8;
    if(n >= 4) return SDL_GPU_SAMPLECOUNT_4;
    if(n >= 2) return SDL_GPU_SAMPLECOUNT_2;
    return SDL_GPU_SAMPLECOUNT_1;
}

//////////////////////////////////////////////////////////////////////

void gerber_viewer::gpu_render()
{
    gpu_cmd = SDL_AcquireGPUCommandBuffer(gpu_dev.gpu);
    if(!gpu_cmd) {
        LOG_ERROR("Failed to acquire command buffer: {}", SDL_GetError());
        return;
    }

    // Acquire swapchain texture (shared with on_gpu_imgui)
    gpu_swapchain_texture = nullptr;
    uint32_t sw_w, sw_h;
    if(!SDL_AcquireGPUSwapchainTexture(gpu_cmd, window, &gpu_swapchain_texture, &sw_w, &sw_h)) {
        SDL_SubmitGPUCommandBuffer(gpu_cmd);
        gpu_cmd = nullptr;
        return;
    }
    if(!gpu_swapchain_texture) {
        SDL_SubmitGPUCommandBuffer(gpu_cmd);
        gpu_cmd = nullptr;
        return;
    }

    SDL_GPUCommandBuffer *cmd = gpu_cmd;
    SDL_GPUTexture *swapchain_texture = gpu_swapchain_texture;

    // Compute physical-to-logical pixel ratio (matches swapchain pixel coordinates)
    float pixel_scale = SDL_GetWindowPixelDensity(window);
    if(pixel_scale <= 0.0f) pixel_scale = 1.0f;

    if(frames < 5) {
        int win_w, win_h, pix_w, pix_h;
        SDL_GetWindowSize(window, &win_w, &win_h);
        SDL_GetWindowSizeInPixels(window, &pix_w, &pix_h);
        LOG_INFO("Frame {}: window={}x{}, pixels={}x{}, swapchain={}x{}, viewport=({},{} {}x{}), pixel_scale={}, window_size=({},{})",
                 frames, win_w, win_h, pix_w, pix_h, sw_w, sw_h,
                 viewport_xpos, viewport_ypos, viewport_width, viewport_height,
                 pixel_scale, window_width, window_height);
    }

    // Recreate pipelines if MSAA setting changed
    SDL_GPUSampleCount samples = msaa_int_to_enum(settings.multisamples);
    if(!SDL_GPUTextureSupportsSampleCount(gpu_dev.gpu, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, samples)) {
        samples = SDL_GPU_SAMPLECOUNT_1;
        settings.multisamples = 1;
    }
    if(settings.multisamples != gpu_current_msaa) {
        SDL_GPUTextureFormat swapchain_format = SDL_GetGPUSwapchainTextureFormat(gpu_dev.gpu, window);
        SDL_WaitForGPUIdle(gpu_dev.gpu);
        gpu_pipelines.cleanup(gpu_dev);
        if(gpu_pipelines.init(gpu_dev, swapchain_format, samples)) {
            gpu_current_msaa = settings.multisamples;
        } else {
            LOG_ERROR("Failed to recreate pipelines for {}x MSAA, falling back to 1x", settings.multisamples);
            settings.multisamples = 1;
            samples = SDL_GPU_SAMPLECOUNT_1;
            gpu_current_msaa = 1;
            gpu_pipelines.init(gpu_dev, swapchain_format, samples);
        }
        gpu_render_target.cleanup(gpu_dev);    // force RT recreation with new sample count
    }

    // ---- Clear swapchain to background color ----
    {
        SDL_GPUColorTargetInfo ct{};
        ct.texture = swapchain_texture;
        ct.load_op = SDL_GPU_LOADOP_CLEAR;
        ct.store_op = SDL_GPU_STOREOP_STORE;
        ct.clear_color.r = settings.background_color.r;
        ct.clear_color.g = settings.background_color.g;
        ct.clear_color.b = settings.background_color.b;
        ct.clear_color.a = 1.0f;

        SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(cmd, &ct, 1, nullptr);
        SDL_EndGPURenderPass(pass);
    }

    if(viewport_width <= 0 || viewport_height <= 0) {
        return;
    }

    // Resize render target to match viewport dimensions in swapchain pixels
    uint32_t rt_w = static_cast<uint32_t>(viewport_width * pixel_scale);
    uint32_t rt_h = static_cast<uint32_t>(viewport_height * pixel_scale);

    if(rt_w == 0 || rt_h == 0) {
        return;
    }

    if(gpu_render_target.width != rt_w || gpu_render_target.height != rt_h) {
        gpu_render_target.init(gpu_dev, rt_w, rt_h, samples);
    }

    // Create quad VBO for line2 instanced rendering (once)
    if(!gpu_quad_vbo) {
        gpu::vertex_solid quad_verts[] = { {-0.5f,-0.5f}, {0.5f,-0.5f}, {-0.5f,0.5f}, {0.5f,0.5f} };
        gpu_quad_vbo = gpu_dev.create_buffer(SDL_GPU_BUFFERUSAGE_VERTEX, sizeof(quad_verts), "quad_vbo");
        gpu_dev.upload_to_buffer(gpu_quad_vbo, quad_verts, sizeof(quad_verts));
    }

    // ---- Render each layer (use the sorted order from on_render) ----
    gerber_layer *outline_layer = get_outline_layer();

    // Ensure outline layer's GPU resources exist even if it's not visible
    // (needed for inverted layer mask rendering)
    if(outline_layer != nullptr && outline_layer->got_mask && outline_layer->drawer != nullptr) {
        outline_layer->gpu_resources.create(gpu_dev, *outline_layer->drawer);
    }

    // Build ordered_layers and sort them the same way on_render() does
    std::vector<gerber_layer *> ordered_layers;
    for(auto *l : layers) {
        if(layer_is_visible(l) && l->is_valid()) {
            ordered_layers.push_back(l);
        }
    }
    if(settings.board_view != board_view_all) {
        std::sort(ordered_layers.begin(), ordered_layers.end(), [this](gerber_layer const *a, gerber_layer const *b) {
            using namespace gerber_lib;
            layer::type_t drill_ordered = layer::type_t::drill_top;
            if(settings.board_view == board_view_bottom) {
                drill_ordered = layer::type_t::drill_bottom;
                std::swap(a, b);
            }
            int ta = a->file.layer_type;
            int tb = b->file.layer_type;
            if(is_layer_type(ta, layer::type_t::drill)) {
                ta = drill_ordered;
            }
            if(is_layer_type(tb, layer::type_t::drill)) {
                tb = drill_ordered;
            }
            return ta > tb;
        });
    }

    // Helper: create GPU resources and sync entity_flags -> GPU flags_buffer
    auto sync_layer_gpu = [this](gerber_layer &layer) {
        layer.gpu_resources.create(gpu_dev, *layer.drawer);
        if(!layer.gpu_resources.ready) {
            return;
        }
        size_t const flag_count = layer.drawer->entity_flags.size();
        if(flag_count > 0) {
            std::vector<uint8_t> merged_flags(flag_count, 0);
            for(auto const &e : layer.drawer->entities) {
                int id = e.entity_id();
                if(id >= 0 && static_cast<size_t>(id) < flag_count) {
                    merged_flags[static_cast<size_t>(id)] |= static_cast<uint8_t>(e.flags);
                }
            }
            if(memcmp(layer.drawer->entity_flags.data(), merged_flags.data(), flag_count) != 0) {
                memcpy(layer.drawer->entity_flags.data(), merged_flags.data(), flag_count);
                layer.gpu_resources.update_flags(gpu_dev, *layer.drawer);
            }
        }
    };

    for(auto *layer_ptr : ordered_layers) {
        gerber_layer &layer = *layer_ptr;
        sync_layer_gpu(layer);
        if(!layer.gpu_resources.ready) {
            continue;
        }

        gpu_render_layer(cmd, layer, outline_layer);

        // Blit resolved RT to swapchain
        if(frames < 5) {
            LOG_INFO("Blit: RT={}x{}, viewport=({},{} {}x{}), swapchain={}x{}",
                     gpu_render_target.width, gpu_render_target.height,
                     viewport_xpos, viewport_ypos, viewport_width, viewport_height, sw_w, sw_h);
        }
        if(gpu_render_target.color_texture) {
            SDL_GPUColorTargetInfo blit_ct{};
            blit_ct.texture = swapchain_texture;
            blit_ct.load_op = SDL_GPU_LOADOP_LOAD;
            blit_ct.store_op = SDL_GPU_STOREOP_STORE;

            SDL_GPURenderPass *blit_pass = SDL_BeginGPURenderPass(cmd, &blit_ct, 1, nullptr);
            SDL_GPUViewport blit_vp{ viewport_xpos * pixel_scale, viewport_ypos * pixel_scale,
                                     viewport_width * pixel_scale, viewport_height * pixel_scale, 0, 1 };
            SDL_SetGPUViewport(blit_pass, &blit_vp);
            SDL_BindGPUGraphicsPipeline(blit_pass, gpu_pipelines.blit);

            // Blit fragment uniforms: fill_color + other_color
            struct {
                float fill_color[4];
                float other_color[4];
            } blit_uniforms;
            gpu::colorf4 fc(layer.fill_color);
            gpu::colorf4 oc(gpu::colors::black);
            memcpy(blit_uniforms.fill_color, fc.f, sizeof(float) * 4);
            memcpy(blit_uniforms.other_color, oc.f, sizeof(float) * 4);
            SDL_PushGPUFragmentUniformData(cmd, 0, &blit_uniforms, sizeof(blit_uniforms));

            // Bind resolved (or color if no MSAA) texture as sampler input
            SDL_GPUTextureSamplerBinding tsb{};
            tsb.texture = (gpu_render_target.sample_count != SDL_GPU_SAMPLECOUNT_1)
                            ? gpu_render_target.resolve_texture
                            : gpu_render_target.color_texture;
            tsb.sampler = gpu_pipelines.nearest_sampler;
            SDL_BindGPUFragmentSamplers(blit_pass, 0, &tsb, 1);

            SDL_DrawGPUPrimitives(blit_pass, 3, 1, 0, 0);

            SDL_EndGPURenderPass(blit_pass);
        }
    }

    // ---- Selection overlay ----
    if(selected_layer != nullptr && selected_layer->is_valid() && !selected_layer->drawer->entities.empty()) {
        sync_layer_gpu(*selected_layer);
        if(selected_layer->gpu_resources.ready) {
            gpu_render_selection(cmd, swapchain_texture);
        }
    }

    // ---- Overlay graphics (axes, selection rect, measure line) ----
    gpu_render_overlay(cmd, swapchain_texture);

    // Don't submit yet — on_gpu_imgui() will render ImGui and submit
}

//////////////////////////////////////////////////////////////////////

void gerber_viewer::gpu_render_layer(SDL_GPUCommandBuffer *cmd, gerber_layer &layer, gerber_layer *outline_layer)
{
    auto &res = layer.gpu_resources;
    auto &rt = gpu_render_target;
    auto const &drawer = *layer.drawer;

    if(!rt.color_texture || !rt.stencil_texture) return;

    float pixel_scale = SDL_GetWindowPixelDensity(window);
    if(pixel_scale <= 0.0f) pixel_scale = 1.0f;
    float stroke_scale = SDL_GetWindowDisplayScale(window);
    if(stroke_scale <= 0.0f) stroke_scale = pixel_scale;
    vec2d const scale = view_scale();
    float const ppwu = static_cast<float>(std::min(scale.x, scale.y) * pixel_scale);
    float const world_pad = 2.0f / std::max(ppwu, 1e-6f);

    // ---- Wireframe mode: crisp analytic outlines of all primitives & region boundaries ----
    if(settings.wireframe) {
        SDL_GPUColorTargetInfo ct{};
        ct.texture = rt.color_texture;
        ct.load_op = SDL_GPU_LOADOP_CLEAR;
        ct.clear_color = { 0, 0, 0, 0 };
        if(rt.sample_count != SDL_GPU_SAMPLECOUNT_1) {
            ct.store_op = SDL_GPU_STOREOP_RESOLVE_AND_STORE;
            ct.resolve_texture = rt.resolve_texture;
        } else {
            ct.store_op = SDL_GPU_STOREOP_STORE;
        }

        SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(cmd, &ct, 1, nullptr);
        float const wire_thick = 1.25f * stroke_scale;

        auto draw_sdf_wire = [&](SDL_GPUBuffer *prim_buf, uint32_t count) {
            if(!prim_buf || count == 0 || !res.flags_buffer || !gpu_quad_vbo) return;
            SDL_BindGPUGraphicsPipeline(pass, gpu_pipelines.sdf_outline);
            struct {
                gpu::matrix transform;
                float ppwu;
                float thickness_px;
                uint32_t first_instance;
                uint32_t wireframe_mode;
                uint32_t red_flag;
                uint32_t green_flag;
                uint32_t blue_flag;
                uint32_t _pad0;
            } uni{};
            uni.transform = world_matrix;
            uni.ppwu = ppwu;
            uni.thickness_px = wire_thick;
            uni.first_instance = 0;
            uni.wireframe_mode = 1;
            SDL_PushGPUVertexUniformData(cmd, 0, &uni, sizeof(uni));

            SDL_GPUBuffer *sbufs[] = { prim_buf, res.flags_buffer };
            SDL_BindGPUVertexStorageBuffers(pass, 0, sbufs, 2);
            SDL_GPUBufferBinding qvb{};
            qvb.buffer = gpu_quad_vbo;
            SDL_BindGPUVertexBuffers(pass, 0, &qvb, 1);
            SDL_DrawGPUPrimitives(pass, 4, count, 0, 0);
        };

        draw_sdf_wire(res.sdf_prim_buffer, res.num_sdf_prims);
        draw_sdf_wire(res.outline_arc_buffer, res.num_outline_arcs);

        if(res.line_instance_buffer && res.line_vertex_buffer && res.flags_buffer && gpu_quad_vbo && res.num_lines > 0) {
            SDL_BindGPUGraphicsPipeline(pass, gpu_pipelines.line2);
            struct {
                gpu::matrix transform;
                float viewport_size[2];
                float thickness;
                uint32_t red_flag;
                uint32_t green_flag;
                uint32_t blue_flag;
                float _pad[2];
            } line_uni{};
            line_uni.transform = world_matrix;
            line_uni.viewport_size[0] = viewport_width * pixel_scale;
            line_uni.viewport_size[1] = viewport_height * pixel_scale;
            line_uni.thickness = wire_thick;
            line_uni.red_flag = entity_flags_t::fill | entity_flags_t::clear;
            SDL_PushGPUVertexUniformData(cmd, 0, &line_uni, sizeof(line_uni));

            gpu::colorf4 red_c(gpu::colors::red);
            gpu::colorf4 black_c(gpu::colors::black);
            struct { float thickness; float _pad[3]; float red[4], green[4], blue[4]; } line_fs{};
            line_fs.thickness = wire_thick;
            memcpy(line_fs.red, red_c.f, 16);
            memcpy(line_fs.green, black_c.f, 16);
            memcpy(line_fs.blue, black_c.f, 16);
            SDL_PushGPUFragmentUniformData(cmd, 0, &line_fs, sizeof(line_fs));

            SDL_GPUBuffer *storage_bufs[] = { res.line_instance_buffer, res.line_vertex_buffer, res.flags_buffer };
            SDL_BindGPUVertexStorageBuffers(pass, 0, storage_bufs, 3);
            SDL_GPUBufferBinding qvb{};
            qvb.buffer = gpu_quad_vbo;
            SDL_BindGPUVertexBuffers(pass, 0, &qvb, 1);
            SDL_DrawGPUPrimitives(pass, 4, res.num_lines, 0, 0);
        }

        SDL_EndGPURenderPass(pass);
        return;
    }

    // ---- Solid fill mode: painter's-order analytic SDF + direct tris + stencil-then-cover regions ----
    {
        SDL_GPUColorTargetInfo ct{};
        ct.texture = rt.color_texture;
        ct.load_op = SDL_GPU_LOADOP_CLEAR;
        ct.clear_color = { 0, 0, 0, 0 };
        if(rt.sample_count != SDL_GPU_SAMPLECOUNT_1) {
            ct.store_op = SDL_GPU_STOREOP_RESOLVE_AND_STORE;
            ct.resolve_texture = rt.resolve_texture;
        } else {
            ct.store_op = SDL_GPU_STOREOP_STORE;
        }

        SDL_GPUDepthStencilTargetInfo dst{};
        dst.texture = rt.stencil_texture;
        dst.load_op = SDL_GPU_LOADOP_DONT_CARE;
        dst.store_op = SDL_GPU_STOREOP_DONT_CARE;
        dst.stencil_load_op = SDL_GPU_LOADOP_CLEAR;
        dst.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
        dst.clear_stencil = 0;

        bool const has_outline_mask = outline_layer != nullptr &&
                                      outline_layer->gpu_resources.mask_vertex_buffer != nullptr &&
                                      outline_layer->gpu_resources.mask_index_buffer != nullptr &&
                                      outline_layer->gpu_resources.mask_num_indices > 0;

        if(layer.invert && !has_outline_mask) {
            ct.clear_color = { 1, 0, 0, 0 };
        }

        SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(cmd, &ct, 1, &dst);
        SDL_SetGPUStencilReference(pass, 0);

        // If inverted with outline mask, draw the mask in red first
        if(layer.invert && has_outline_mask) {
            auto &mask_res = outline_layer->gpu_resources;
            SDL_BindGPUGraphicsPipeline(pass, gpu_pipelines.solid);

            struct {
                gpu::matrix transform;
                float color[4];
            } solid_uniforms;
            solid_uniforms.transform = world_matrix;
            solid_uniforms.color[0] = 1;
            solid_uniforms.color[1] = 0;
            solid_uniforms.color[2] = 0;
            solid_uniforms.color[3] = 1;
            SDL_PushGPUVertexUniformData(cmd, 0, &solid_uniforms, sizeof(solid_uniforms));

            SDL_GPUBufferBinding vb_bind{};
            vb_bind.buffer = mask_res.mask_vertex_buffer;
            SDL_BindGPUVertexBuffers(pass, 0, &vb_bind, 1);

            SDL_GPUBufferBinding ib_bind{};
            ib_bind.buffer = mask_res.mask_index_buffer;
            SDL_BindGPUIndexBuffer(pass, &ib_bind, SDL_GPU_INDEXELEMENTSIZE_32BIT);

            SDL_DrawGPUIndexedPrimitives(pass, mask_res.mask_num_indices, 1, 0, 0, 0);
        }

        for(auto const &batch : drawer.batches) {
            bool const eff_clear = batch.is_clear != layer.invert;

            switch(batch.kind) {
            case batch_direct_tris: {
                if(!res.flags_buffer || !res.vertex_buffer || !res.index_buffer || batch.count == 0) break;
                SDL_BindGPUGraphicsPipeline(pass, gpu_pipelines.layer_fill);

                struct { gpu::matrix transform; int32_t draw_flags; int32_t _pad[3]; } vs_u{};
                vs_u.transform = world_matrix;
                vs_u.draw_flags = entity_flags_t::fill | entity_flags_t::clear;
                SDL_PushGPUVertexUniformData(cmd, 0, &vs_u, sizeof(vs_u));

                struct { int32_t red_flags, green_flags, blue_flags, _pad; float value[4]; } fs_u{};
                fs_u.red_flags = eff_clear ? 0 : 0xFF;
                fs_u.green_flags = eff_clear ? 0xFF : 0;
                fs_u.blue_flags = 0;
                fs_u.value[0] = fs_u.value[1] = fs_u.value[2] = fs_u.value[3] = 1.0f;
                SDL_PushGPUFragmentUniformData(cmd, 0, &fs_u, sizeof(fs_u));

                SDL_BindGPUVertexStorageBuffers(pass, 0, &res.flags_buffer, 1);
                SDL_GPUBufferBinding vb{}; vb.buffer = res.vertex_buffer;
                SDL_BindGPUVertexBuffers(pass, 0, &vb, 1);
                SDL_GPUBufferBinding ib{}; ib.buffer = res.index_buffer;
                SDL_BindGPUIndexBuffer(pass, &ib, SDL_GPU_INDEXELEMENTSIZE_32BIT);
                SDL_DrawGPUIndexedPrimitives(pass, batch.count, 1, batch.first, 0, 0);
            } break;

            case batch_sdf_prims: {
                if(!res.sdf_prim_buffer || !res.flags_buffer || !gpu_quad_vbo || batch.count == 0) break;
                SDL_BindGPUGraphicsPipeline(pass, gpu_pipelines.sdf_fill);

                struct {
                    gpu::matrix transform;
                    float world_pad;
                    uint32_t first_instance;
                    uint32_t draw_flags;
                    uint32_t invert_layer;
                    uint32_t red_flag;
                    uint32_t green_flag;
                    uint32_t blue_flag;
                    uint32_t _pad0;
                } sdf_u{};
                sdf_u.transform = world_matrix;
                sdf_u.world_pad = world_pad;
                sdf_u.first_instance = batch.first;
                sdf_u.draw_flags = 0;
                sdf_u.invert_layer = layer.invert ? 1u : 0u;
                SDL_PushGPUVertexUniformData(cmd, 0, &sdf_u, sizeof(sdf_u));

                SDL_GPUBuffer *sbufs[] = { res.sdf_prim_buffer, res.flags_buffer };
                SDL_BindGPUVertexStorageBuffers(pass, 0, sbufs, 2);
                SDL_GPUBufferBinding qvb{}; qvb.buffer = gpu_quad_vbo;
                SDL_BindGPUVertexBuffers(pass, 0, &qvb, 1);
                SDL_DrawGPUPrimitives(pass, 4, batch.count, 0, 0);
            } break;

            case batch_stencil_region: {
                if(!res.flags_buffer || !res.stencil_cover_buffer || batch.cover_count == 0) break;

                // Step A: Stencil chord fan
                if(res.stencil_chord_buffer && batch.count > 0) {
                    SDL_BindGPUGraphicsPipeline(pass, gpu_pipelines.stencil_chord);

                    struct { gpu::matrix transform; int32_t draw_flags; int32_t _pad[3]; } vs_u{};
                    vs_u.transform = world_matrix;
                    vs_u.draw_flags = entity_flags_t::fill | entity_flags_t::clear;
                    SDL_PushGPUVertexUniformData(cmd, 0, &vs_u, sizeof(vs_u));

                    struct { int32_t red_flags, green_flags, blue_flags, _pad; float value[4]; } fs_u{};
                    fs_u.red_flags = 0xFF;
                    fs_u.value[0] = fs_u.value[1] = fs_u.value[2] = fs_u.value[3] = 1.0f;
                    SDL_PushGPUFragmentUniformData(cmd, 0, &fs_u, sizeof(fs_u));

                    SDL_BindGPUVertexStorageBuffers(pass, 0, &res.flags_buffer, 1);
                    SDL_GPUBufferBinding vb{}; vb.buffer = res.stencil_chord_buffer;
                    SDL_BindGPUVertexBuffers(pass, 0, &vb, 1);
                    SDL_DrawGPUPrimitives(pass, batch.count, 1, batch.first, 0);
                }

                // Step B: Stencil exact circular-arc lenses
                if(res.stencil_arc_buffer && batch.arc_count > 0) {
                    SDL_BindGPUGraphicsPipeline(pass, gpu_pipelines.stencil_arc);

                    struct { gpu::matrix transform; uint32_t draw_flags; uint32_t _pad[3]; } arc_u{};
                    arc_u.transform = world_matrix;
                    arc_u.draw_flags = 0;
                    SDL_PushGPUVertexUniformData(cmd, 0, &arc_u, sizeof(arc_u));

                    SDL_BindGPUVertexStorageBuffers(pass, 0, &res.flags_buffer, 1);
                    SDL_GPUBufferBinding vb{}; vb.buffer = res.stencil_arc_buffer;
                    SDL_BindGPUVertexBuffers(pass, 0, &vb, 1);
                    SDL_DrawGPUPrimitives(pass, batch.arc_count, 1, batch.arc_first, 0);
                }

                // Step C: Cover quad (writes color where stencil != 0 and resets stencil to 0)
                SDL_BindGPUGraphicsPipeline(pass, gpu_pipelines.stencil_cover_select);
                struct { gpu::matrix transform; float color[4]; } cover_u{};
                cover_u.transform = world_matrix;
                cover_u.color[0] = eff_clear ? 0.0f : 1.0f;
                cover_u.color[1] = eff_clear ? 1.0f : 0.0f;
                cover_u.color[2] = 0.0f;
                cover_u.color[3] = 1.0f;
                SDL_PushGPUVertexUniformData(cmd, 0, &cover_u, sizeof(cover_u));

                SDL_GPUBufferBinding cvb{}; cvb.buffer = res.stencil_cover_buffer;
                SDL_BindGPUVertexBuffers(pass, 0, &cvb, 1);
                SDL_DrawGPUPrimitives(pass, batch.cover_count, 1, batch.cover_first, 0);
            } break;
            }
        }

        SDL_EndGPURenderPass(pass);
    }

    // Blit is handled by the caller (gpu_render) after this function returns
}

//////////////////////////////////////////////////////////////////////

void gerber_viewer::gpu_render_selection(SDL_GPUCommandBuffer *cmd, SDL_GPUTexture *swapchain_texture)
{
    auto &res = selected_layer->gpu_resources;
    auto &rt = gpu_render_target;
    auto const &drawer = *selected_layer->drawer;

    if(!rt.color_texture || !rt.stencil_texture || !res.ready || !res.flags_buffer) return;

    float pixel_scale = SDL_GetWindowPixelDensity(window);
    if(pixel_scale <= 0.0f) pixel_scale = 1.0f;
    float stroke_scale = SDL_GetWindowDisplayScale(window);
    if(stroke_scale <= 0.0f) stroke_scale = pixel_scale;
    vec2d const scale = view_scale();
    float const ppwu = static_cast<float>(std::min(scale.x, scale.y) * pixel_scale);
    float const world_pad = 2.0f / std::max(ppwu, 1e-6f);

    uint8_t draw_flags = entity_flags_t::selected | entity_flags_t::active | entity_flags_t::hovered;

    // Fast check: which selection flags are active on any entity?
    uint8_t active_sel_mask = 0;
    for(auto const &e : drawer.entities) {
        active_sel_mask |= static_cast<uint8_t>(e.flags & draw_flags);
    }
    if(active_sel_mask == 0) {
        return;
    }

    // ---- Step 1: Selection fill to MSAA RT + Stencil ----
    {
        SDL_GPUColorTargetInfo ct{};
        ct.texture = rt.color_texture;
        ct.load_op = SDL_GPU_LOADOP_CLEAR;
        ct.clear_color = { 0, 0, 0, 0 };
        if(rt.sample_count != SDL_GPU_SAMPLECOUNT_1) {
            ct.store_op = SDL_GPU_STOREOP_RESOLVE_AND_STORE;
            ct.resolve_texture = rt.resolve_texture;
        } else {
            ct.store_op = SDL_GPU_STOREOP_STORE;
        }

        SDL_GPUDepthStencilTargetInfo dst{};
        dst.texture = rt.stencil_texture;
        dst.load_op = SDL_GPU_LOADOP_DONT_CARE;
        dst.store_op = SDL_GPU_STOREOP_DONT_CARE;
        dst.stencil_load_op = SDL_GPU_LOADOP_CLEAR;
        dst.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
        dst.clear_stencil = 0;

        SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(cmd, &ct, 1, &dst);
        SDL_SetGPUStencilReference(pass, 0);

        // 1a. Direct convex fill triangles
        if(res.vertex_buffer && res.index_buffer && res.num_indices > 0) {
            SDL_BindGPUGraphicsPipeline(pass, gpu_pipelines.layer_fill_select);

            struct { gpu::matrix transform; int32_t draw_flags; int32_t _pad[3]; } vs_uni{};
            vs_uni.transform = world_matrix;
            vs_uni.draw_flags = draw_flags;
            SDL_PushGPUVertexUniformData(cmd, 0, &vs_uni, sizeof(vs_uni));

            struct { int32_t red_flags, green_flags, blue_flags, _pad; float value[4]; } fs_uni{};
            fs_uni.red_flags = entity_flags_t::hovered;
            fs_uni.green_flags = entity_flags_t::selected;
            fs_uni.blue_flags = entity_flags_t::active;
            fs_uni.value[0] = fs_uni.value[1] = fs_uni.value[2] = fs_uni.value[3] = 1.0f;
            SDL_PushGPUFragmentUniformData(cmd, 0, &fs_uni, sizeof(fs_uni));

            SDL_BindGPUVertexStorageBuffers(pass, 0, &res.flags_buffer, 1);
            SDL_GPUBufferBinding vb{}; vb.buffer = res.vertex_buffer;
            SDL_BindGPUVertexBuffers(pass, 0, &vb, 1);
            SDL_GPUBufferBinding ib{}; ib.buffer = res.index_buffer;
            SDL_BindGPUIndexBuffer(pass, &ib, SDL_GPU_INDEXELEMENTSIZE_32BIT);
            SDL_DrawGPUIndexedPrimitives(pass, res.num_indices, 1, 0, 0, 0);
        }

        // 1b. Analytic SDF primitives
        if(res.sdf_prim_buffer && res.num_sdf_prims > 0 && gpu_quad_vbo) {
            SDL_BindGPUGraphicsPipeline(pass, gpu_pipelines.sdf_fill_select);

            struct {
                gpu::matrix transform;
                float world_pad;
                uint32_t first_instance;
                uint32_t draw_flags;
                uint32_t invert_layer;
                uint32_t red_flag;
                uint32_t green_flag;
                uint32_t blue_flag;
                uint32_t _pad0;
            } sdf_u{};
            sdf_u.transform = world_matrix;
            sdf_u.world_pad = world_pad;
            sdf_u.first_instance = 0;
            sdf_u.draw_flags = draw_flags;
            sdf_u.red_flag = entity_flags_t::hovered;
            sdf_u.green_flag = entity_flags_t::selected;
            sdf_u.blue_flag = entity_flags_t::active;
            SDL_PushGPUVertexUniformData(cmd, 0, &sdf_u, sizeof(sdf_u));

            SDL_GPUBuffer *sbufs[] = { res.sdf_prim_buffer, res.flags_buffer };
            SDL_BindGPUVertexStorageBuffers(pass, 0, sbufs, 2);
            SDL_GPUBufferBinding qvb{}; qvb.buffer = gpu_quad_vbo;
            SDL_BindGPUVertexBuffers(pass, 0, &qvb, 1);
            SDL_DrawGPUPrimitives(pass, 4, res.num_sdf_prims, 0, 0);
        }

        // 1c. Stencil-then-cover regions (up to 3 flag channels: hovered -> R, selected -> G, active -> B)
        if(drawer.has_stencil_regions && res.stencil_cover_buffer && res.num_stencil_cover_verts > 0) {
            struct sel_channel { uint8_t flag; float r, g, b; };
            sel_channel const channels[3] = {
                { entity_flags_t::hovered,  1.0f, 0.0f, 0.0f },
                { entity_flags_t::selected, 0.0f, 1.0f, 0.0f },
                { entity_flags_t::active,   0.0f, 0.0f, 1.0f },
            };
            for(auto const &ch : channels) {
                if((active_sel_mask & ch.flag) == 0) continue;

                if(res.stencil_chord_buffer && res.num_stencil_chord_verts > 0) {
                    SDL_BindGPUGraphicsPipeline(pass, gpu_pipelines.stencil_chord);
                    struct { gpu::matrix transform; int32_t draw_flags; int32_t _pad[3]; } vs_u{};
                    vs_u.transform = world_matrix;
                    vs_u.draw_flags = ch.flag;
                    SDL_PushGPUVertexUniformData(cmd, 0, &vs_u, sizeof(vs_u));

                    struct { int32_t red_flags, green_flags, blue_flags, _pad; float value[4]; } fs_u{};
                    fs_u.red_flags = 0xFF;
                    fs_u.value[0] = fs_u.value[1] = fs_u.value[2] = fs_u.value[3] = 1.0f;
                    SDL_PushGPUFragmentUniformData(cmd, 0, &fs_u, sizeof(fs_u));

                    SDL_BindGPUVertexStorageBuffers(pass, 0, &res.flags_buffer, 1);
                    SDL_GPUBufferBinding vb{}; vb.buffer = res.stencil_chord_buffer;
                    SDL_BindGPUVertexBuffers(pass, 0, &vb, 1);
                    SDL_DrawGPUPrimitives(pass, res.num_stencil_chord_verts, 1, 0, 0);
                }

                if(res.stencil_arc_buffer && res.num_stencil_arc_verts > 0) {
                    SDL_BindGPUGraphicsPipeline(pass, gpu_pipelines.stencil_arc);
                    struct { gpu::matrix transform; uint32_t draw_flags; uint32_t _pad[3]; } arc_u{};
                    arc_u.transform = world_matrix;
                    arc_u.draw_flags = ch.flag;
                    SDL_PushGPUVertexUniformData(cmd, 0, &arc_u, sizeof(arc_u));

                    SDL_BindGPUVertexStorageBuffers(pass, 0, &res.flags_buffer, 1);
                    SDL_GPUBufferBinding vb{}; vb.buffer = res.stencil_arc_buffer;
                    SDL_BindGPUVertexBuffers(pass, 0, &vb, 1);
                    SDL_DrawGPUPrimitives(pass, res.num_stencil_arc_verts, 1, 0, 0);
                }

                SDL_BindGPUGraphicsPipeline(pass, gpu_pipelines.stencil_cover_select);
                struct { gpu::matrix transform; float color[4]; } cover_u{};
                cover_u.transform = world_matrix;
                cover_u.color[0] = ch.r;
                cover_u.color[1] = ch.g;
                cover_u.color[2] = ch.b;
                cover_u.color[3] = 1.0f;
                SDL_PushGPUVertexUniformData(cmd, 0, &cover_u, sizeof(cover_u));

                SDL_GPUBufferBinding cvb{}; cvb.buffer = res.stencil_cover_buffer;
                SDL_BindGPUVertexBuffers(pass, 0, &cvb, 1);
                SDL_DrawGPUPrimitives(pass, res.num_stencil_cover_verts, 1, 0, 0);
            }
        }

        SDL_EndGPURenderPass(pass);
    }

    // ---- Step 2: Blit selection fill to swapchain ----
    {
        gpu::color hovered_color = 0x60ffffff;
        gpu::color selected_color = 0x90ffffff;
        gpu::color active_color = 0xd0ffffff;

        SDL_GPUColorTargetInfo blit_ct{};
        blit_ct.texture = swapchain_texture;
        blit_ct.load_op = SDL_GPU_LOADOP_LOAD;
        blit_ct.store_op = SDL_GPU_STOREOP_STORE;

        SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(cmd, &blit_ct, 1, nullptr);
        SDL_GPUViewport vp{ viewport_xpos * pixel_scale, viewport_ypos * pixel_scale,
                            viewport_width * pixel_scale, viewport_height * pixel_scale, 0, 1 };
        SDL_SetGPUViewport(pass, &vp);

        SDL_BindGPUGraphicsPipeline(pass, gpu_pipelines.selection);

        struct { float red[4], green[4], blue[4]; } sel_uni;
        gpu::colorf4 rc(hovered_color), gc(selected_color), bc(active_color);
        memcpy(sel_uni.red, rc.f, 16);
        memcpy(sel_uni.green, gc.f, 16);
        memcpy(sel_uni.blue, bc.f, 16);
        SDL_PushGPUFragmentUniformData(cmd, 0, &sel_uni, sizeof(sel_uni));

        SDL_GPUTexture *sample_tex = (rt.sample_count != SDL_GPU_SAMPLECOUNT_1) ? rt.resolve_texture : rt.color_texture;
        SDL_GPUTextureSamplerBinding tsb{};
        tsb.texture = sample_tex;
        tsb.sampler = gpu_pipelines.nearest_sampler;
        SDL_BindGPUFragmentSamplers(pass, 0, &tsb, 1);

        SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);

        SDL_EndGPURenderPass(pass);
    }

    // ---- Step 3: Outline pass (straight edges via line2 + analytic SDF primitives & curved edges via sdf_outline) ----
    bool const has_any_outlines = (res.num_lines > 0 && res.line_instance_buffer && res.line_vertex_buffer) ||
                                  (res.num_sdf_prims > 0 && res.sdf_prim_buffer) ||
                                  (res.num_outline_arcs > 0 && res.outline_arc_buffer);
    if(settings.outline_width > 0.0f && has_any_outlines && res.flags_buffer && gpu_quad_vbo) {
        {
            SDL_GPUColorTargetInfo ct{};
            ct.texture = rt.color_texture;
            ct.load_op = SDL_GPU_LOADOP_CLEAR;
            ct.clear_color = { 0, 0, 0, 0 };
            if(rt.sample_count != SDL_GPU_SAMPLECOUNT_1) {
                ct.store_op = SDL_GPU_STOREOP_RESOLVE_AND_STORE;
                ct.resolve_texture = rt.resolve_texture;
            } else {
                ct.store_op = SDL_GPU_STOREOP_STORE;
            }

            SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(cmd, &ct, 1, nullptr);

            // 3a. Straight edges (rectangles, straight region/macro edges)
            if(res.line_instance_buffer && res.line_vertex_buffer && res.num_lines > 0) {
                SDL_BindGPUGraphicsPipeline(pass, gpu_pipelines.line2);

                struct {
                    gpu::matrix transform;
                    float viewport_size[2];
                    float thickness;
                    uint32_t red_flag;
                    uint32_t green_flag;
                    uint32_t blue_flag;
                    float _pad[2];
                } line_uni{};
                line_uni.transform = world_matrix;
                line_uni.viewport_size[0] = viewport_width * pixel_scale;
                line_uni.viewport_size[1] = viewport_height * pixel_scale;
                line_uni.thickness = settings.outline_width * stroke_scale;
                line_uni.red_flag = entity_flags_t::active;
                line_uni.green_flag = entity_flags_t::selected;
                line_uni.blue_flag = entity_flags_t::hovered;
                SDL_PushGPUVertexUniformData(cmd, 0, &line_uni, sizeof(line_uni));

                gpu::colorf4 red_c(gpu::colors::red);
                gpu::colorf4 green_c(gpu::colors::green);
                gpu::colorf4 blue_c(gpu::colors::blue);
                struct { float thickness; float _pad[3]; float red[4], green[4], blue[4]; } line_fs{};
                line_fs.thickness = settings.outline_width * stroke_scale;
                memcpy(line_fs.red, red_c.f, 16);
                memcpy(line_fs.green, green_c.f, 16);
                memcpy(line_fs.blue, blue_c.f, 16);
                SDL_PushGPUFragmentUniformData(cmd, 0, &line_fs, sizeof(line_fs));

                SDL_GPUBuffer *storage_bufs[] = { res.line_instance_buffer, res.line_vertex_buffer, res.flags_buffer };
                SDL_BindGPUVertexStorageBuffers(pass, 0, storage_bufs, 3);
                SDL_GPUBufferBinding qvb{}; qvb.buffer = gpu_quad_vbo;
                SDL_BindGPUVertexBuffers(pass, 0, &qvb, 1);
                SDL_DrawGPUPrimitives(pass, 4, res.num_lines, 0, 0);
            }

            // 3b. Analytic SDF primitives + curved region boundary arcs
            auto draw_sdf_sel_outlines = [&](SDL_GPUBuffer *prim_buf, uint32_t count) {
                if(!prim_buf || count == 0) return;
                SDL_BindGPUGraphicsPipeline(pass, gpu_pipelines.sdf_outline);
                struct {
                    gpu::matrix transform;
                    float ppwu;
                    float thickness_px;
                    uint32_t first_instance;
                    uint32_t wireframe_mode;
                    uint32_t red_flag;
                    uint32_t green_flag;
                    uint32_t blue_flag;
                    uint32_t _pad0;
                } uni{};
                uni.transform = world_matrix;
                uni.ppwu = ppwu;
                uni.thickness_px = settings.outline_width * stroke_scale;
                uni.first_instance = 0;
                uni.wireframe_mode = 0;
                uni.red_flag = entity_flags_t::active;
                uni.green_flag = entity_flags_t::selected;
                uni.blue_flag = entity_flags_t::hovered;
                SDL_PushGPUVertexUniformData(cmd, 0, &uni, sizeof(uni));

                SDL_GPUBuffer *sbufs[] = { prim_buf, res.flags_buffer };
                SDL_BindGPUVertexStorageBuffers(pass, 0, sbufs, 2);
                SDL_GPUBufferBinding qvb{}; qvb.buffer = gpu_quad_vbo;
                SDL_BindGPUVertexBuffers(pass, 0, &qvb, 1);
                SDL_DrawGPUPrimitives(pass, 4, count, 0, 0);
            };

            draw_sdf_sel_outlines(res.sdf_prim_buffer, res.num_sdf_prims);
            draw_sdf_sel_outlines(res.outline_arc_buffer, res.num_outline_arcs);

            SDL_EndGPURenderPass(pass);
        }

        // ---- Step 4: Blit outline to swapchain ----
        {
            auto const &oc = settings.outline_color;
            gpu::color outline_color = ((uint32_t)(oc.r * 255) & 0xff)
                                    | (((uint32_t)(oc.g * 255) & 0xff) << 8)
                                    | (((uint32_t)(oc.b * 255) & 0xff) << 16);
            gpu::colorf4 rc(gpu::set_alpha(outline_color, 0.9f));    // active
            gpu::colorf4 gc(gpu::set_alpha(outline_color, 0.75f));   // selected
            gpu::colorf4 bc(gpu::set_alpha(outline_color, 0.5f));    // hovered

            SDL_GPUColorTargetInfo blit_ct{};
            blit_ct.texture = swapchain_texture;
            blit_ct.load_op = SDL_GPU_LOADOP_LOAD;
            blit_ct.store_op = SDL_GPU_STOREOP_STORE;

            SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(cmd, &blit_ct, 1, nullptr);
            SDL_GPUViewport vp{ viewport_xpos * pixel_scale, viewport_ypos * pixel_scale,
                                viewport_width * pixel_scale, viewport_height * pixel_scale, 0, 1 };
            SDL_SetGPUViewport(pass, &vp);

            SDL_BindGPUGraphicsPipeline(pass, gpu_pipelines.selection);

            struct { float red[4], green[4], blue[4]; } sel_uni;
            memcpy(sel_uni.red, rc.f, 16);
            memcpy(sel_uni.green, gc.f, 16);
            memcpy(sel_uni.blue, bc.f, 16);
            SDL_PushGPUFragmentUniformData(cmd, 0, &sel_uni, sizeof(sel_uni));

            SDL_GPUTexture *sample_tex = (rt.sample_count != SDL_GPU_SAMPLECOUNT_1) ? rt.resolve_texture : rt.color_texture;
            SDL_GPUTextureSamplerBinding tsb{};
            tsb.texture = sample_tex;
            tsb.sampler = gpu_pipelines.nearest_sampler;
            SDL_BindGPUFragmentSamplers(pass, 0, &tsb, 1);

            SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);

            SDL_EndGPURenderPass(pass);
        }
    }
}

//////////////////////////////////////////////////////////////////////

void gerber_viewer::gpu_render_overlay(SDL_GPUCommandBuffer *cmd, SDL_GPUTexture *swapchain_texture)
{
    // Build overlay drawlist (same as GL path)
    gpu_overlay.reset();

    if(mouse_mode == mouse_drag_zoom_select) {
        // TODO: correct_aspect_ratio for zoom select preview
        gpu_overlay.add_rect(drag_rect, 0x800000ff);
        gpu_overlay.add_outline_rect(drag_rect, 0xffffffff);
    }

    vec2d origin = viewport_pos_from_world_pos({ 0, 0 });

    if(settings.show_axes) {
        gpu_overlay.lines();
        gpu_overlay.add_line({ 0, origin.y }, { viewport_size.x, origin.y }, gpu::colors::cyan);
        gpu_overlay.add_line({ origin.x, 0 }, { origin.x, viewport_size.y }, gpu::colors::cyan);
    }

    if(settings.show_extent && selected_layer != nullptr && selected_layer->is_valid()) {
        if(active_entity != nullptr) {
            rect s = viewport_rect_from_board_rect(active_entity->bounds);
            gpu_overlay.add_outline_rect(s, gpu::colors::yellow);
        } else {
            rect ext = selected_layer->extent();
            if(ext.width() != 0 && ext.height() != 0) {
                rect s{ viewport_pos_from_world_pos(ext.min_pos), viewport_pos_from_world_pos(ext.max_pos) };
                gpu_overlay.add_outline_rect(s, gpu::colors::yellow);
            }
        }
    }

    if(mouse_mode == mouse_drag_select) {
        rect f{ drag_mouse_start_pos, drag_mouse_cur_pos };
        uint32_t c = 0x40ff8020;
        if(f.min_pos.x > f.max_pos.x) {
            c = 0x4080ff20;
        }
        gpu_overlay.add_rect(f, c);
        gpu_overlay.add_outline_rect(f, 0xffffffff);
    }

    if(measure_dragging || measure_line_visible) {
        vec2d start_screen = viewport_pos_from_world_pos(measure_start_world);
        vec2d end_screen = viewport_pos_from_world_pos(measure_end_world);
        gpu_overlay.lines();
        gpu_overlay.add_line(start_screen, end_screen, gpu::colors::yellow);
    }

    if(gpu_overlay.verts.empty()) {
        return;
    }

    // Upload overlay verts via persistent VBO + transfer buffer on the active frame command buffer
    uint32_t constexpr max_overlay_vb_size = static_cast<uint32_t>(gpu::drawlist::max_verts * sizeof(gpu::vertex_color));
    uint32_t vb_size = static_cast<uint32_t>(std::min(gpu_overlay.verts.size(), static_cast<size_t>(gpu::drawlist::max_verts)) * sizeof(gpu::vertex_color));
    if(vb_size == 0) {
        return;
    }

    if(!gpu_overlay_vbo) {
        gpu_overlay_vbo = gpu_dev.create_buffer(SDL_GPU_BUFFERUSAGE_VERTEX, max_overlay_vb_size, "overlay_vbo");
    }
    if(!gpu_overlay_transfer) {
        gpu_overlay_transfer = gpu_dev.create_transfer_buffer(SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, max_overlay_vb_size);
    }
    if(!gpu_overlay_vbo || !gpu_overlay_transfer) {
        return;
    }

    void *mapped = SDL_MapGPUTransferBuffer(gpu_dev.gpu, gpu_overlay_transfer, true);
    if(!mapped) {
        return;
    }
    memcpy(mapped, gpu_overlay.verts.data(), vb_size);
    SDL_UnmapGPUTransferBuffer(gpu_dev.gpu, gpu_overlay_transfer);

    SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(cmd);
    if(copy != nullptr) {
        SDL_GPUTransferBufferLocation src{};
        src.transfer_buffer = gpu_overlay_transfer;
        src.offset = 0;
        SDL_GPUBufferRegion dst{};
        dst.buffer = gpu_overlay_vbo;
        dst.offset = 0;
        dst.size = vb_size;
        SDL_UploadToGPUBuffer(copy, &src, &dst, true);
        SDL_EndGPUCopyPass(copy);
    }

    // Render overlay to swapchain
    SDL_GPUColorTargetInfo ct{};
    ct.texture = swapchain_texture;
    ct.load_op = SDL_GPU_LOADOP_LOAD;
    ct.store_op = SDL_GPU_STOREOP_STORE;

    SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(cmd, &ct, 1, nullptr);
    if(!pass) {
        return;
    }
    float pixel_scale = SDL_GetWindowPixelDensity(window);
    if(pixel_scale <= 0.0f) pixel_scale = 1.0f;
    SDL_GPUViewport vp_overlay{ viewport_xpos * pixel_scale, viewport_ypos * pixel_scale,
                                viewport_width * pixel_scale, viewport_height * pixel_scale, 0, 1 };
    SDL_SetGPUViewport(pass, &vp_overlay);

    SDL_GPUBufferBinding vb{};
    vb.buffer = gpu_overlay_vbo;

    SDL_GPUPrimitiveType current_primitive = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    SDL_BindGPUGraphicsPipeline(pass, gpu_pipelines.color);
    SDL_PushGPUVertexUniformData(cmd, 0, &ortho_screen_matrix, sizeof(ortho_screen_matrix));
    SDL_BindGPUVertexBuffers(pass, 0, &vb, 1);

    for(auto const &entry : gpu_overlay.entries) {
        if(entry.count > 0) {
            if(entry.primitive != current_primitive) {
                current_primitive = entry.primitive;
                SDL_BindGPUGraphicsPipeline(pass, (current_primitive == SDL_GPU_PRIMITIVETYPE_LINELIST)
                                                      ? gpu_pipelines.color_lines
                                                      : gpu_pipelines.color);
                SDL_PushGPUVertexUniformData(cmd, 0, &ortho_screen_matrix, sizeof(ortho_screen_matrix));
                SDL_BindGPUVertexBuffers(pass, 0, &vb, 1);
            }
            SDL_DrawGPUPrimitives(pass, entry.count, 1, entry.offset, 0);
        }
    }

    SDL_EndGPURenderPass(pass);
}

//////////////////////////////////////////////////////////////////////

void gerber_viewer::on_gpu_imgui()
{
    if(!gpu_cmd) {
        // gpu_render() failed to acquire — nothing to do
        return;
    }

    ImDrawData *draw_data = ImGui::GetDrawData();
    if(draw_data) {
        // Must call PrepareDrawData BEFORE the render pass to upload vertex/index buffers
        ImGui_ImplSDLGPU3_PrepareDrawData(draw_data, gpu_cmd);

        if(gpu_swapchain_texture) {
            SDL_GPUColorTargetInfo ct{};
            ct.texture = gpu_swapchain_texture;
            ct.load_op = SDL_GPU_LOADOP_LOAD;
            ct.store_op = SDL_GPU_STOREOP_STORE;

            SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(gpu_cmd, &ct, 1, nullptr);
            ImGui_ImplSDLGPU3_RenderDrawData(draw_data, gpu_cmd, pass);
            SDL_EndGPURenderPass(pass);
        }
    }

    SDL_SubmitGPUCommandBuffer(gpu_cmd);
    gpu_cmd = nullptr;
    gpu_swapchain_texture = nullptr;
}
