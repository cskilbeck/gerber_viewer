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

        if(drawer.fill_vertices.empty() || drawer.fill_indices.empty()) {
            return;
        }

        LOG_DEBUG("Creating GPU resources for layer '{}'", drawer.name());

        // Fill geometry
        {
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

        // Flags storage buffer - pad uint8 to uint32 for storage buffer compatibility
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

        // Line instance storage buffer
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

        // Line vertex storage buffer
        if(!drawer.outline_vertices.empty()) {
            uint32_t size = 0;
            if(checked_buffer_size(drawer.outline_vertices.size(), sizeof(gerber_lib::vec2f), size)) {
                line_vertex_buffer = dev.create_buffer(SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ, size, "line_verts");
                if(line_vertex_buffer) {
                    dev.upload_to_buffer(line_vertex_buffer, drawer.outline_vertices.data(), size);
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
        LOG_DEBUG("GPU resources created: {} verts, {} indices, {} lines",
                 drawer.fill_vertices.size(), drawer.fill_indices.size(), num_lines);
    }

    void gpu_drawer_resources::release(gpu::device &dev)
    {
        dev.release_buffer(vertex_buffer);
        dev.release_buffer(index_buffer);
        dev.release_buffer(flags_buffer);
        dev.release_buffer(line_instance_buffer);
        dev.release_buffer(line_vertex_buffer);
        dev.release_buffer(mask_vertex_buffer);
        dev.release_buffer(mask_index_buffer);
        vertex_buffer = index_buffer = flags_buffer = nullptr;
        line_instance_buffer = line_vertex_buffer = nullptr;
        mask_vertex_buffer = mask_index_buffer = nullptr;
        num_indices = num_lines = mask_num_indices = flags_buffer_size = 0;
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
