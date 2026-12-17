#pragma once

#include <core/tc_baked_lighting.h>

#include <array>

namespace {

    // The full half-step lands just below or just above z=1. Both
    // receivers must sample the same smooth ramp near z=0.75.
    struct BiasRampProbes {
        std::array<uint8_t, 12> sky{};
        std::array<float, 12 * 12> sh{};
        std::array<uint32_t, 12> roots{};

        BiasRampProbes() {
            roots.fill(255);
            roots[4] = 0x0f;
            for (int i = 4; i < 8; ++i) {
                sh[i * 12] = 0.8f;
                sh[i * 12 + 1] = 0.8f;
            }
        }

        tc_sky_visibility field(float receiver_z, float local_z) const {
            tc_sky_visibility result{
                sky.data(), 2, 2, 3, {-1, -1, receiver_z - 2 * local_z}, 2.0f, 0, nullptr, sh.data()};
            result.bsp_roots = roots.data();
            return result;
        }
    };

    // Both passes sample the second cell, between world x = -1 and +1.
    // Below the wall the sky is open, red SH ramps from 0 to 0.5 along
    // x and green SH evaluates to 0.25 for +Z. Above it everything is dark.
    struct ThinWallProbes {
        std::array<uint8_t, 12> sky{};
        std::array<float, 12 * 12> sh{};
        std::array<uint32_t, 12> roots{};
        // Cross both the atlas row boundary and the 11-bit word boundary.
        static constexpr uint32_t first = 2048 - 256;
        std::array<tc_probe_bsp_node, first + 2> nodes{};

        ThinWallProbes() {
            roots.fill(255);
            roots[1] = 256 + first + 1;
            for (int i = 0; i < 6; ++i) {
                sky[i] = 255;
                sh[i * 12] = i % 3 == 2 ? 0.5f : 0.0f;
                sh[i * 12 + 1] = 0.375f;
                sh[i * 12 + 10] = -0.125f;
            }
        }

        // Keep the receiver at local z = 0.5. Moving just the two faces
        // by a fraction of a cell should fully switch the visible probes.
        tc_sky_visibility field(float receiver_z, float wall_z) {
            nodes[first] = {{0, 0, 1, -(wall_z - 0.005f)}, 0x0f, 0};
            nodes[first + 1] = {{0, 0, 1, -(wall_z + 0.005f)}, 256 + first, 0xf0};
            tc_sky_visibility result{sky.data(), 3, 2, 2, {-3, -1, receiver_z - 1}, 2.0f, 0, nullptr, sh.data()};
            result.bsp_roots = roots.data();
            result.bsp_nodes = nodes.data();
            result.bsp_node_count = static_cast<uint32_t>(nodes.size());
            return result;
        }
    };

} // namespace
