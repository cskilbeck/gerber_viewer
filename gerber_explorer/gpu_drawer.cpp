//////////////////////////////////////////////////////////////////////

#include <limits>
#include "gpu_drawer.h"
#include "gerber_drawer.h"

LOG_CONTEXT("gpu_drawer", info);

namespace gerber
{
    namespace
    {
        bool checked_buffer_size(size_t count, size_t elem_size, uint32_t &out_size)
        {
            if(count == 0 || elem_size == 0 || count > std::numeric_limits<uint32_t>::max() / elem_size) {
                return false;
            }
            out_size = static_cast<uint32_t>(count * elem_size);
            return true;
        }
    }    // namespace

    void gpu_drawer_resources::create(gpu::device &dev, gerber_drawer const &drawer)
    {
        if(ready) {
            return;
        }

        release(dev);

        if(!drawer.has_geometry() && !drawer.got_mask) {
            return;
        }

        LOG_DEBUG("Creating GPU resources for layer '{}'", drawer.name());

        // Direct convex fill triangles
        if(!drawer.fill_vertices.empty() && !drawer.fill_indices.empty()) {
            uint32_t vb_size = 0;
            uint32_t ib_size = 0;
            if(!checked_buffer_size(drawer.fill_vertices.size(), sizeof(gpu::vertex_entity), vb_size) ||
               !checked_buffer_size(drawer.fill_indices.size(), sizeof(uint32_t), ib_size)) {
                LOG_ERROR("Fill geometry buffer size overflow for layer '{}'", drawer.name());
                return;
            }
            vertex_buffer = dev.create_buffer(SDL_GPU_BUFFERUSAGE_VERTEX, vb_size, "fill_verts");
            index_buffer = dev.create_buffer(SDL_GPU_BUFFERUSAGE_INDEX, ib_size, "fill_indices");
            if(!vertex_buffer || !index_buffer) {
                LOG_ERROR("Failed to create fill GPU buffers for layer '{}'", drawer.name());
                release(dev);
                return;
            }
            dev.upload_to_buffer(vertex_buffer, drawer.fill_vertices.data(), vb_size);
            num_indices = static_cast<uint32_t>(drawer.fill_indices.size());
            dev.upload_to_buffer(index_buffer, drawer.fill_indices.data(), ib_size);
        }

        // Entity flags storage buffer - pad uint8 to uint32 for storage buffer compatibility
        if(!drawer.entity_flags.empty()) {
            uint32_t size = 0;
            if(checked_buffer_size(drawer.entity_flags.size(), sizeof(uint32_t), size)) {
                size_t count = drawer.entity_flags.size();
                std::vector<uint32_t> flags32(count);
                for(size_t i = 0; i < count; ++i) {
                    flags32[i] = drawer.entity_flags[i];
                }
                flags_buffer = dev.create_buffer(SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ, size, "flags");
                if(flags_buffer) {
                    flags_buffer_size = size;
                    dev.upload_to_buffer(flags_buffer, flags32.data(), size);
                }
            }
        }

        // Phase 2: Analytic SDF primitives storage buffer
        if(!drawer.sdf_primitives.empty()) {
            uint32_t size = 0;
            if(checked_buffer_size(drawer.sdf_primitives.size(), sizeof(gpu::sdf_primitive), size)) {
                sdf_prim_buffer = dev.create_buffer(SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ, size, "sdf_prims");
                if(sdf_prim_buffer) {
                    num_sdf_prims = static_cast<uint32_t>(drawer.sdf_primitives.size());
                    dev.upload_to_buffer(sdf_prim_buffer, drawer.sdf_primitives.data(), size);
                }
            }
        }

        // Phase 3: Stencil-then-cover buffers
        if(!drawer.stencil_chord_verts.empty()) {
            uint32_t size = 0;
            if(checked_buffer_size(drawer.stencil_chord_verts.size(), sizeof(gpu::vertex_entity), size)) {
                stencil_chord_buffer = dev.create_buffer(SDL_GPU_BUFFERUSAGE_VERTEX, size, "stencil_chords");
                if(stencil_chord_buffer) {
                    num_stencil_chord_verts = static_cast<uint32_t>(drawer.stencil_chord_verts.size());
                    dev.upload_to_buffer(stencil_chord_buffer, drawer.stencil_chord_verts.data(), size);
                }
            }
        }
        if(!drawer.stencil_arc_verts.empty()) {
            uint32_t size = 0;
            if(checked_buffer_size(drawer.stencil_arc_verts.size(), sizeof(gpu::vertex_arc_lens), size)) {
                stencil_arc_buffer = dev.create_buffer(SDL_GPU_BUFFERUSAGE_VERTEX, size, "stencil_arcs");
                if(stencil_arc_buffer) {
                    num_stencil_arc_verts = static_cast<uint32_t>(drawer.stencil_arc_verts.size());
                    dev.upload_to_buffer(stencil_arc_buffer, drawer.stencil_arc_verts.data(), size);
                }
            }
        }
        if(!drawer.stencil_cover_verts.empty()) {
            uint32_t size = 0;
            if(checked_buffer_size(drawer.stencil_cover_verts.size(), sizeof(gpu::vertex_solid), size)) {
                stencil_cover_buffer = dev.create_buffer(SDL_GPU_BUFFERUSAGE_VERTEX, size, "stencil_covers");
                if(stencil_cover_buffer) {
                    num_stencil_cover_verts = static_cast<uint32_t>(drawer.stencil_cover_verts.size());
                    dev.upload_to_buffer(stencil_cover_buffer, drawer.stencil_cover_verts.data(), size);
                }
            }
        }

        // Straight outline edges (line2)
        if(!drawer.outline_lines.empty()) {
            uint32_t size = 0;
            if(checked_buffer_size(drawer.outline_lines.size(), sizeof(gpu::line_instance), size)) {
                line_instance_buffer = dev.create_buffer(SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ, size, "line_instances");
                if(line_instance_buffer) {
                    num_lines = static_cast<uint32_t>(drawer.outline_lines.size());
                    dev.upload_to_buffer(line_instance_buffer, drawer.outline_lines.data(), size);
                }
            }
        }
        if(!drawer.outline_vertices.empty()) {
            uint32_t size = 0;
            if(checked_buffer_size(drawer.outline_vertices.size(), sizeof(gerber_lib::vec2f), size)) {
                line_vertex_buffer = dev.create_buffer(SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ, size, "line_verts");
                if(line_vertex_buffer) {
                    dev.upload_to_buffer(line_vertex_buffer, drawer.outline_vertices.data(), size);
                }
            }
        }

        // Curved region outline edges (sdf_outline)
        if(!drawer.outline_arcs.empty()) {
            uint32_t size = 0;
            if(checked_buffer_size(drawer.outline_arcs.size(), sizeof(gpu::sdf_primitive), size)) {
                outline_arc_buffer = dev.create_buffer(SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ, size, "outline_arcs");
                if(outline_arc_buffer) {
                    num_outline_arcs = static_cast<uint32_t>(drawer.outline_arcs.size());
                    dev.upload_to_buffer(outline_arc_buffer, drawer.outline_arcs.data(), size);
                }
            }
        }

        // Mask geometry (for inverted layers)
        if(drawer.got_mask && !drawer.mask.vertices.empty() && !drawer.mask.indices.empty()) {
            uint32_t mvb_size = 0;
            uint32_t mib_size = 0;
            if(checked_buffer_size(drawer.mask.vertices.size(), sizeof(gpu::vertex_solid), mvb_size) &&
               checked_buffer_size(drawer.mask.indices.size(), sizeof(uint32_t), mib_size)) {
                mask_vertex_buffer = dev.create_buffer(SDL_GPU_BUFFERUSAGE_VERTEX, mvb_size, "mask_verts");
                mask_index_buffer = dev.create_buffer(SDL_GPU_BUFFERUSAGE_INDEX, mib_size, "mask_indices");
                if(mask_vertex_buffer && mask_index_buffer) {
                    dev.upload_to_buffer(mask_vertex_buffer, drawer.mask.vertices.data(), mvb_size);
                    mask_num_indices = static_cast<uint32_t>(drawer.mask.indices.size());
                    dev.upload_to_buffer(mask_index_buffer, drawer.mask.indices.data(), mib_size);
                } else {
                    dev.release_buffer(mask_vertex_buffer);
                    dev.release_buffer(mask_index_buffer);
                    mask_vertex_buffer = mask_index_buffer = nullptr;
                    mask_num_indices = 0;
                }
            }
        }

        ready = true;
        LOG_DEBUG("GPU resources created: {} sdf prims, {} tri indices, {} stencil chords, {} stencil arcs, {} lines, {} outline arcs",
                  num_sdf_prims, num_indices, num_stencil_chord_verts, num_stencil_arc_verts, num_lines, num_outline_arcs);
    }

    void gpu_drawer_resources::release(gpu::device &dev)
    {
        dev.release_buffer(vertex_buffer);
        dev.release_buffer(index_buffer);
        dev.release_buffer(flags_buffer);
        dev.release_buffer(sdf_prim_buffer);
        dev.release_buffer(stencil_chord_buffer);
        dev.release_buffer(stencil_arc_buffer);
        dev.release_buffer(stencil_cover_buffer);
        dev.release_buffer(line_instance_buffer);
        dev.release_buffer(line_vertex_buffer);
        dev.release_buffer(outline_arc_buffer);
        dev.release_buffer(mask_vertex_buffer);
        dev.release_buffer(mask_index_buffer);
        vertex_buffer = index_buffer = flags_buffer = nullptr;
        sdf_prim_buffer = stencil_chord_buffer = stencil_arc_buffer = stencil_cover_buffer = nullptr;
        line_instance_buffer = line_vertex_buffer = outline_arc_buffer = nullptr;
        mask_vertex_buffer = mask_index_buffer = nullptr;
        num_indices = num_sdf_prims = num_stencil_chord_verts = num_stencil_arc_verts = num_stencil_cover_verts = 0;
        num_lines = num_outline_arcs = mask_num_indices = flags_buffer_size = 0;
        ready = false;
    }

    void gpu_drawer_resources::update_flags(gpu::device &dev, gerber_drawer const &drawer)
    {
        if(drawer.entity_flags.empty()) {
            return;
        }
        uint32_t size = 0;
        if(!checked_buffer_size(drawer.entity_flags.size(), sizeof(uint32_t), size)) {
            return;
        }
        if(!flags_buffer || size > flags_buffer_size) {
            dev.release_buffer(flags_buffer);
            flags_buffer = dev.create_buffer(SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ, size, "flags");
            flags_buffer_size = flags_buffer ? size : 0;
            if(!flags_buffer) {
                return;
            }
        }
        size_t count = drawer.entity_flags.size();
        std::vector<uint32_t> flags32(count);
        for(size_t i = 0; i < count; ++i) {
            flags32[i] = drawer.entity_flags[i];
        }
        dev.upload_to_buffer(flags_buffer, flags32.data(), size);
    }

}    // namespace gerber
