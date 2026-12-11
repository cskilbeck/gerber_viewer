#pragma once

#include <cstdint>
#include "gerber_enums.h"

namespace gerber_lib
{
    //////////////////////////////////////////////////////////////////////

    struct gerber_net;
    struct gerber_level;
    struct gerber_net_state;

    struct gerber_state
    {
        int64_t current_x{};
        int64_t current_y{};

        int64_t previous_x{};
        int64_t previous_y{};

        int64_t center_x{};
        int64_t center_y{};

        int current_aperture{};

        bool changed_state{ false };

        void changed(bool changed = true)
        {
            // LOG_CONTEXT("state", debug);
            // LOG_DEBUG("Change to {}", changed);
            changed_state = changed;
        }

        gerber_aperture_state aperture_state{ aperture_state_off };
        gerber_interpolation interpolation{ interpolation_linear };
        gerber_interpolation previous_interpolation{ interpolation_linear };

        bool is_region_fill{ false };
        bool is_multi_quadrant{ false };

        // these are borrowed
        gerber_net *region_start_node{ nullptr };
        gerber_level *level{ nullptr };
        gerber_net_state *net_state{ nullptr }; 

        gerber_state() = default;
    };
}    // namespace gerber_lib
