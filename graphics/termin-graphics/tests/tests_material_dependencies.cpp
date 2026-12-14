#include "guard_main.h"

#include "tgfx/tgfx_shader_handle.hpp"
#include "tgfx/tgfx_texture_handle.hpp"

#include <barrier>
#include <thread>
#include <vector>

namespace {
    struct Registries {
        Registries() {
            tc_shader_init();
            tc_texture_init();
        }
        ~Registries() {
            tc_texture_shutdown();
            tc_shader_shutdown();
        }
    };
} // namespace

TEST_CASE("Material dependency pins survive concurrent wrapper copies and registry growth") {
    Registries registries;
    const auto shader = tc_shader_create("owned-shader");
    const auto texture = tc_texture_create("owned-texture");
    REQUIRE(tc_texture_acquire(texture));
    const auto program = termin::TcShaderRead::read(shader);
    auto* image = tc_texture_get(texture);
    REQUIRE(program);
    REQUIRE(image);
    REQUIRE(tc_texture_set_encoding(image, TC_TEXTURE_ENCODING_SRGB));
    CHECK_FALSE(tc_shader_destroy(shader));
    CHECK_FALSE(tc_texture_destroy(texture));

    constexpr int count = 256;
    std::barrier step(2);
    bool reader_ok = true;
    std::thread reader([&] {
        for (int i = 0; i < count; ++i) {
            termin::TcShader a(shader);
            termin::TcTexture b(texture);
            step.arrive_and_wait();
            termin::TcShader c(a);
            termin::TcTexture d(b);
            tc_texture_encoding encoding{};
            const auto shader_version = c.read();
            if (shader_version.get() != program.get() || d.get() != image || !tc_texture_get_encoding(texture, &encoding) ||
                encoding != TC_TEXTURE_ENCODING_SRGB)
                reader_ok = false;
            step.arrive_and_wait();
        }
    });
    std::vector<tc_shader_handle> shaders;
    std::vector<tc_texture_handle> textures;
    for (int i = 0; i < count; ++i) {
        step.arrive_and_wait();
        shaders.push_back(tc_shader_create(nullptr));
        textures.push_back(tc_texture_create(nullptr));
        termin::TcShader a(shader);
        termin::TcTexture b(texture);
        step.arrive_and_wait();
    }
    reader.join();
    CHECK(reader_ok);
    CHECK_EQ(tc_shader_count(), count + 1u);
    CHECK_EQ(tc_texture_count(), count + 1u);
    CHECK_EQ(tc_shader_owner_count(shader), 1u);
    CHECK_EQ(image->header.ref_count, 1u);
    for (const auto h : shaders)
        CHECK(tc_shader_release_handle(h));
    for (const auto h : textures)
        CHECK(tc_texture_destroy(h));

    REQUIRE(tc_shader_release_handle(shader));
    CHECK_FALSE(tc_shader_is_valid(shader));
    CHECK_EQ(std::strcmp(program->uuid, "owned-shader"), 0);
    REQUIRE(tc_texture_release_handle(texture));
    CHECK(tc_texture_is_valid(texture));
    CHECK(tc_texture_destroy(texture));
}

TEST_CASE("Stale dependency owners cannot release a replacement after slot reuse or restart") {
    Registries registries;
    auto shader = tc_shader_create("shader");
    auto texture = tc_texture_create("texture");
    REQUIRE(tc_texture_acquire(texture));
    for (bool restart : {false, true}) {
        if (restart) {
            tc_texture_shutdown();
            tc_shader_shutdown();
            tc_shader_init();
            tc_texture_init();
        } else {
            CHECK(tc_shader_release_handle(shader));
            CHECK(tc_texture_release_handle(texture));
            CHECK(tc_texture_destroy(texture));
        }
        const auto current_shader = tc_shader_create("shader");
        const auto current_texture = tc_texture_create("texture");
        REQUIRE(tc_texture_acquire(current_texture));
        REQUIRE_EQ(shader.index, current_shader.index);
        REQUIRE_EQ(texture.index, current_texture.index);
        CHECK_FALSE(tc_shader_acquire(shader));
        CHECK_FALSE(tc_texture_acquire(texture));
        CHECK_FALSE(tc_shader_release_handle(shader));
        CHECK_FALSE(tc_texture_release_handle(texture));
        tc_texture_encoding encoding{};
        CHECK_FALSE(tc_texture_get_encoding(texture, &encoding));
        CHECK_EQ(tc_shader_owner_count(current_shader), 1u);
        CHECK_EQ(tc_texture_get(current_texture)->header.ref_count, 1u);
        shader = current_shader;
        texture = current_texture;
    }
    CHECK(tc_shader_release_handle(shader));
    CHECK(tc_texture_release_handle(texture));
    CHECK(tc_texture_destroy(texture));
}
