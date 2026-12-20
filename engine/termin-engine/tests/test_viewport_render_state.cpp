#include "guard_main.h"

#include "texture_test_device.hpp"
#include <termin/render/viewport_render_state.hpp>

TEST_CASE("ViewportRenderState recreates and releases its textures exactly once") {
    TextureTestDevice first_device;
    TextureTestDevice second_device;

    termin::ViewportRenderState state;
    state.ensure_output_textures(first_device, 640, 480);
    REQUIRE(state.has_output());
    REQUIRE_EQ(first_device.created_descriptions.size(), 2u);
    CHECK_EQ(first_device.created_descriptions[0].width, 640u);
    CHECK_EQ(first_device.created_descriptions[1].height, 480u);

    state.ensure_output_textures(first_device, 640, 480);
    CHECK_EQ(first_device.created_descriptions.size(), 2u);

    state.ensure_output_textures(first_device, 800, 600);
    REQUIRE_EQ(first_device.destroyed_textures.size(), 2u);
    REQUIRE_EQ(first_device.created_descriptions.size(), 4u);

    termin::ViewportRenderState moved = std::move(state);
    CHECK_FALSE(state.has_output());
    moved.ensure_output_textures(second_device, 800, 600);
    CHECK_EQ(first_device.destroyed_textures.size(), 4u);
    CHECK_EQ(second_device.created_descriptions.size(), 2u);

    moved.clear_all();
    CHECK_EQ(second_device.destroyed_textures.size(), 2u);
    CHECK_FALSE(moved.has_output());
}

TEST_CASE("ViewportRenderState safely transitions from a zero-sized output") {
    TextureTestDevice device;

    {
        termin::ViewportRenderState state;
        state.ensure_output_textures(device, 0, 0);
        REQUIRE(state.has_output());
        REQUIRE_EQ(device.created_descriptions.size(), 2u);
        CHECK_EQ(device.created_descriptions[0].width, 0u);
        CHECK_EQ(device.created_descriptions[1].height, 0u);

        state.ensure_output_textures(device, 320, 240);
        CHECK_EQ(device.destroyed_textures.size(), 2u);
    }

    CHECK_EQ(device.destroyed_textures.size(), 4u);
}

GUARD_TEST_MAIN();
