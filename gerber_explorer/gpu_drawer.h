//////////////////////////////////////////////////////////////////////
// SDL_GPU drawer - manages GPU buffers for a single gerber layer

#pragma once

#include "gpu_base.h"
#include "gerber_arena.h"

namespace gerber
{
    struct gerber_drawer;    // forward - we read its arenas

    struct gpu_drawer_resources
    {
        // Direct convex fill triangles
        SDL_GPUBuffer *vertex_buffer{};      // vertex_entity data
        SDL_GPUBuffer *index_buffer{};       // uint32 triangle indices
        uint32_t num_indices{};

        // Entity flags storage buffer (uint32 per entity, padded from uint8)
        SDL_GPUBuffer *flags_buffer{};
        uint32_t flags_buffer_size{};

        // Phase 2: Analytic SDF primitives (circles, capsules, arc strokes, rings)
        SDL_GPUBuffer *sdf_prim_buffer{};
        uint32_t num_sdf_prims{};

        // Phase 3: Stencil-then-cover buffers for general/curved contours
        SDL_GPUBuffer *stencil_chord_buffer{};    // vertex_entity
        uint32_t num_stencil_chord_verts{};
        SDL_GPUBuffer *stencil_arc_buffer{};      // vertex_arc_lens
        uint32_t num_stencil_arc_verts{};
        SDL_GPUBuffer *stencil_cover_buffer{};    // vertex_solid
        uint32_t num_stencil_cover_verts{};

        // Analytic outlines: straight edges (line2) + curved region edges (sdf_outline)
        SDL_GPUBuffer *line_instance_buffer{};    // line_instance structs
        SDL_GPUBuffer *line_vertex_buffer{};      // vec2f positions
        uint32_t num_lines{};
        SDL_GPUBuffer *outline_arc_buffer{};      // sdf_primitive structs (half_width = 0)
        uint32_t num_outline_arcs{};

        // Mask for inverted layers
        SDL_GPUBuffer *mask_vertex_buffer{};
        SDL_GPUBuffer *mask_index_buffer{};
        uint32_t mask_num_indices{};

        bool ready{};

        void create(gpu::device &dev, gerber_drawer const &drawer);
        void release(gpu::device &dev);
        void update_flags(gpu::device &dev, gerber_drawer const &drawer);
    };

}    // namespace gerber
