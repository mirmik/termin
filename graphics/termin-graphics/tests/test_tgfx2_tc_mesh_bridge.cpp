#include "guard_main.h"

#include "tgfx/resources/tc_shader_registry.h"
#include "tgfx/resources/tc_texture_registry.h"
#include "tgfx/tgfx_mesh_handle.hpp"
#include "tgfx2/tc_dependency_retirements.hpp"
#include "tgfx2/i_render_device.hpp"
#include "tgfx2/tc_mesh_bridge.hpp"
#include "tgfx2/tc_mesh_buffer_cache.hpp"

#include <memory>
#include <thread>
#include <vector>

namespace {

    class FakeRenderDevice final : public tgfx::IRenderDevice {
    public:
        int create_buffer_count = 0;
        int upload_buffer_count = 0;
        int ensure_mesh_count = 0;
        int fail_buffer_number = 0;
        std::vector<tgfx::BufferHandle> destroyed;
        std::vector<uint32_t> retired_shaders;
        std::vector<uint32_t> retired_textures;

        void invalidate_tc_shader_cache(uint32_t index) override {
            retired_shaders.push_back(index);
        }
        void invalidate_tc_texture_cache(uint32_t index) override {
            retired_textures.push_back(index);
        }

        tgfx::BackendType backend_type() const override {
            return tgfx::BackendType::Null;
        }
        tgfx::BackendCapabilities capabilities() const override {
            return {};
        }
        void wait_idle() override {}

        tgfx::BufferHandle create_buffer(const tgfx::BufferDesc&) override {
            ++create_buffer_count;
            if (create_buffer_count == fail_buffer_number)
                return {};
            return tgfx::BufferHandle{100u + static_cast<uint32_t>(create_buffer_count)};
        }
        tgfx::TextureHandle create_texture(const tgfx::TextureDesc&) override {
            return {};
        }
        tgfx::SamplerHandle create_sampler(const tgfx::SamplerDesc&) override {
            return {};
        }
        tgfx::ShaderHandle create_shader(const tgfx::ShaderDesc&) override {
            return {};
        }
        tgfx::PipelineHandle create_pipeline(const tgfx::PipelineDesc&) override {
            return {};
        }
        tgfx::ResourceSetHandle create_bound_resource_set(const tgfx::BoundResourceSetDesc&) override {
            return {};
        }

        void destroy(tgfx::BufferHandle buffer) override {
            destroyed.push_back(buffer);
        }
        void destroy(tgfx::TextureHandle) override {}
        void destroy(tgfx::SamplerHandle) override {}
        void destroy(tgfx::ShaderHandle) override {}
        void destroy(tgfx::PipelineHandle) override {}
        void destroy(tgfx::ResourceSetHandle) override {}

        void upload_buffer(tgfx::BufferHandle, std::span<const uint8_t>, uint64_t = 0) override {
            ++upload_buffer_count;
        }
        void upload_texture(tgfx::TextureHandle, std::span<const uint8_t>, uint32_t = 0) override {}
        void upload_texture_region(tgfx::TextureHandle,
                                   uint32_t,
                                   uint32_t,
                                   uint32_t,
                                   uint32_t,
                                   std::span<const uint8_t>,
                                   uint32_t = 0) override {}
        void read_buffer(tgfx::BufferHandle, std::span<uint8_t>, uint64_t = 0) override {}
        tgfx::TextureDesc texture_desc(tgfx::TextureHandle) const override {
            return {};
        }

        std::unique_ptr<tgfx::ICommandList> create_command_list(tgfx::QueueType = tgfx::QueueType::Graphics) override {
            return {};
        }
        void submit(tgfx::ICommandList&) override {}
        void present() override {}

        std::pair<tgfx::BufferHandle, tgfx::BufferHandle> ensure_tc_mesh(const tc_mesh*) override {
            ++ensure_mesh_count;
            return {tgfx::BufferHandle{1}, tgfx::BufferHandle{2}};
        }
    };

} // namespace

TEST_CASE("filter vertex layout by semantic names") {
    tgfx::VertexLayoutDesc layout;
    layout.stride = 80;
    layout.attribute_count = 4;
    layout.attributes[0] = {0, tgfx::VertexFormat::Float3, 0, tgfx::intern_vertex_semantic("position")};
    layout.attributes[1] = {1, tgfx::VertexFormat::Float3, 12, tgfx::intern_vertex_semantic("normal")};
    layout.attributes[2] = {4, tgfx::VertexFormat::Float4, 48, tgfx::intern_vertex_semantic("joints")};
    layout.attributes[3] = {5, tgfx::VertexFormat::Float4, 64, tgfx::intern_vertex_semantic("weights")};

    tgfx::VertexLayoutDesc filtered =
        tgfx::filter_vertex_layout_to_semantics(layout, {"position", "joints", "weights"}, true);

    CHECK_EQ(filtered.stride, 80u);
    CHECK(filtered.use_shader_input_locations);
    REQUIRE_EQ(filtered.attribute_count, 3u);
    CHECK_EQ(filtered.attributes[0].semantic, tgfx::intern_vertex_semantic("position"));
    CHECK_EQ(filtered.attributes[1].semantic, tgfx::intern_vertex_semantic("joints"));
    CHECK_EQ(filtered.attributes[2].semantic, tgfx::intern_vertex_semantic("weights"));
}

TEST_CASE("compact shader locations follow the requested semantics even for reordered storage") {
    tgfx::VertexLayoutDesc layout;
    layout.stride = 32;
    layout.attribute_count = 3;
    layout.attributes[0] = {2, tgfx::VertexFormat::Float2, 0, nullptr};
    layout.attributes[1] = {0, tgfx::VertexFormat::Float3, 8, nullptr};
    layout.attributes[2] = {1, tgfx::VertexFormat::Float3, 20, nullptr};
    const auto filtered = tgfx::filter_vertex_layout_to_semantics(layout, {"position", "uv"}, true);
    REQUIRE_EQ(filtered.attribute_count, 2u);
    CHECK_EQ(filtered.attributes[0].offset, 8u);
    CHECK_EQ(filtered.attributes[1].offset, 0u);
    CHECK_EQ(filtered.attributes[1].location, 1u);
    CHECK_EQ(tgfx::vertex_attribute_semantic(filtered.attributes[1]), "uv");
}

TEST_CASE("semantic filter falls back to standard locations") {
    tgfx::VertexLayoutDesc layout;
    layout.stride = 24;
    layout.attribute_count = 2;
    layout.attributes[0] = {0, tgfx::VertexFormat::Float3, 0, nullptr};
    layout.attributes[1] = {1, tgfx::VertexFormat::Float3, 12, nullptr};

    tgfx::VertexLayoutDesc filtered = tgfx::filter_vertex_layout_to_semantics(layout, {"position", "normal"});

    REQUIRE_EQ(filtered.attribute_count, 2u);
    CHECK_EQ(filtered.attributes[0].location, 0u);
    CHECK_EQ(filtered.attributes[1].location, 1u);
}

TEST_CASE("semantic filter rejects a layout missing a required attribute") {
    tgfx::VertexLayoutDesc layout;
    layout.stride = 12;
    layout.attribute_count = 1;
    layout.attributes[0] = {0, tgfx::VertexFormat::Float3, 0, tgfx::intern_vertex_semantic("position")};

    tgfx::VertexLayoutDesc filtered;
    CHECK_FALSE(tgfx::try_filter_vertex_layout_to_semantics(layout, {"position", "normal"}, filtered));
    CHECK_EQ(filtered.stride, 12u);
    REQUIRE_EQ(filtered.attribute_count, 1u);
    CHECK_EQ(filtered.attributes[0].semantic, tgfx::intern_vertex_semantic("position"));
}

TEST_CASE("vertex semantic helpers prefer explicit names over standard locations") {
    tgfx::VertexAttributeDesc position{0, tgfx::VertexFormat::Float3, 0, nullptr};
    tgfx::VertexAttributeDesc custom{0, tgfx::VertexFormat::Float3, 0, tgfx::intern_vertex_semantic("custom_position")};

    CHECK_EQ(tgfx::standard_vertex_semantic_for_location(0), "position");
    CHECK_EQ(tgfx::vertex_attribute_semantic(position), "position");
    CHECK_EQ(tgfx::vertex_attribute_semantic(custom), "custom_position");

    tgfx::VertexLayoutDesc layout;
    layout.attribute_count = 2;
    layout.attributes[0] = position;
    layout.attributes[1] = {2, tgfx::VertexFormat::Float2, 12, nullptr};

    CHECK(tgfx::vertex_layout_has_semantic(layout, "position"));
    CHECK(tgfx::vertex_layout_has_semantic(layout, "uv"));
    CHECK_FALSE(tgfx::vertex_layout_has_semantic(layout, "normal"));
}

TEST_CASE("wrap mesh keeps canonical layout without per-draw augmentation") {
    tc_mesh mesh{};
    mesh.layout = tc_vertex_layout_pos_normal_uv();
    mesh.index_count = 3;
    mesh.draw_mode = TC_DRAW_TRIANGLES;
    mesh.header.name = const_cast<char*>("bridge-test");

    FakeRenderDevice device;
    tgfx::Tgfx2MeshBinding binding = tgfx::wrap_mesh_as_tgfx2(device, &mesh);

    CHECK_EQ(device.ensure_mesh_count, 1);
    CHECK_EQ(device.create_buffer_count, 0);
    CHECK_EQ(device.upload_buffer_count, 0);
    CHECK(binding.vertex_buffer);
    CHECK(binding.index_buffer);
    CHECK_FALSE(binding.destroy_vertex_buffer);
    CHECK_EQ(binding.layout_desc.stride, mesh.layout.stride);
    REQUIRE_EQ(binding.layout_desc.attribute_count, 3u);
    CHECK_EQ(binding.layout_desc.attributes[0].semantic, tgfx::intern_vertex_semantic("position"));
    CHECK_EQ(binding.layout_desc.attributes[1].semantic, tgfx::intern_vertex_semantic("normal"));
    CHECK_EQ(binding.layout_desc.attributes[2].semantic, tgfx::intern_vertex_semantic("uv"));
    CHECK(tgfx::vertex_layout_has_semantic(binding.layout_desc, "position"));
    CHECK(tgfx::vertex_layout_has_semantic(binding.layout_desc, "normal"));
    CHECK(tgfx::vertex_layout_has_semantic(binding.layout_desc, "uv"));
    CHECK_FALSE(tgfx::vertex_layout_has_semantic(binding.layout_desc, "tangent"));
}

TEST_CASE("mesh cache retains distinct generations and retires only the released version") {
    FakeRenderDevice device;
    tgfx::TcMeshBufferCache cache;
    auto owner = termin::TcMesh::adopt(tc_mesh_create("gpu-cache-reuse"));
    const tc_vertex_layout layout = tc_vertex_layout_pos();
    float vertices[] = {0, 0, 0, 1, 0, 0, 0, 1, 0};
    const uint32_t indices[] = {0, 1, 2};
    auto publish = [&] {
        return tc_mesh_set_data(owner.handle, vertices, 3, &layout, indices, 3, nullptr);
    };
    REQUIRE(publish());
    auto first = owner.read();
    REQUIRE(first);
    const auto first_buffers = cache.ensure(device, first.get());
    REQUIRE(first_buffers.first && first_buffers.second);
    vertices[0] = 2;
    REQUIRE(publish());
    auto second = owner.read();
    REQUIRE(second);
    const auto second_buffers = cache.ensure(device, second.get());
    REQUIRE(second_buffers.first != first_buffers.first);
    CHECK(cache.ensure(device, first.get()) == first_buffers);

    owner = {};
    owner = termin::TcMesh::adopt(tc_mesh_create("gpu-cache-reuse"));
    REQUIRE_EQ(owner.handle.index, first->handle.index);
    REQUIRE(owner.handle.generation != first->handle.generation);
    vertices[0] = 3;
    REQUIRE(publish());
    auto replacement = owner.read();
    REQUIRE(replacement);
    REQUIRE_EQ(replacement->header.version, first->header.version);
    const auto replacement_buffers = cache.ensure(device, replacement.get());
    REQUIRE(replacement_buffers.first != first_buffers.first);
    CHECK(cache.ensure(device, first.get()) == first_buffers);
    CHECK(cache.ensure(device, second.get()) == second_buffers);
    CHECK_EQ(device.upload_buffer_count, 6);
    CHECK(device.destroyed.empty());

    std::thread release([held = std::move(first)]() mutable { held = {}; });
    release.join();
    CHECK(device.destroyed.empty());
    cache.collect(device);
    REQUIRE_EQ(device.destroyed.size(), 2u);
    CHECK(device.destroyed[0] == first_buffers.first);
    CHECK(device.destroyed[1] == first_buffers.second);
    CHECK(cache.ensure(device, replacement.get()) == replacement_buffers);
    CHECK(cache.ensure(device, second.get()) == second_buffers);

    second = {};
    cache.collect(device);
    REQUIRE_EQ(device.destroyed.size(), 4u);
    CHECK(device.destroyed[2] == second_buffers.first);
    CHECK(device.destroyed[3] == second_buffers.second);
    cache.clear(device);
    REQUIRE_EQ(device.destroyed.size(), 6u);
    CHECK(device.destroyed[4] == replacement_buffers.first);
    CHECK(device.destroyed[5] == replacement_buffers.second);
    owner = {};
    replacement = {};
    cache.collect(device);
    CHECK_EQ(device.destroyed.size(), 6u);
}

TEST_CASE("mesh cache retries a failed index upload without leaking the vertex buffer") {
    FakeRenderDevice device;
    tgfx::TcMeshBufferCache cache;
    auto owner = termin::TcMesh::adopt(tc_mesh_create("gpu-cache-retry"));
    const tc_vertex_layout layout = tc_vertex_layout_pos();
    const float vertices[] = {0, 0, 0, 1, 0, 0, 0, 1, 0};
    const uint32_t indices[] = {0, 1, 2};
    REQUIRE(tc_mesh_set_data(owner.handle, vertices, 3, &layout, indices, 3, nullptr));
    auto held = owner.read();
    REQUIRE(held);
    device.fail_buffer_number = 2;
    CHECK_FALSE(cache.ensure(device, held.get()).first);
    REQUIRE_EQ(device.destroyed.size(), 1u);
    CHECK_EQ(device.destroyed[0].id, 101u);
    const auto buffers = cache.ensure(device, held.get());
    REQUIRE(buffers.first && buffers.second);
    CHECK(cache.ensure(device, held.get()) == buffers);
    cache.clear(device);
    CHECK_EQ(device.destroyed.size(), 3u);
}

TEST_CASE("Dependency retirement defers GPU calls and does not evict a reused slot twice") {
    FakeRenderDevice device;
    tgfx::TcDependencyRetirements retirements;
    auto shader = tc_shader_create(nullptr);
    auto texture = tc_texture_create(nullptr);
    REQUIRE(tc_shader_acquire(shader));
    REQUIRE(tc_texture_is_valid(texture));
    retirements.observe(device, *tc_shader_get(shader));
    retirements.observe(device, *tc_texture_get(texture));

    bool released = false;
    auto release = [&]() {
        released = tc_shader_release_handle(shader) && tc_texture_destroy(texture);
    };
    std::thread(release).join();
    REQUIRE(released);
    CHECK(device.retired_shaders.empty());
    CHECK(device.retired_textures.empty());

    const auto old_shader = shader;
    const auto old_texture = texture;
    shader = tc_shader_create(nullptr);
    texture = tc_texture_create(nullptr);
    REQUIRE(tc_shader_acquire(shader));
    REQUIRE(tc_texture_is_valid(texture));
    REQUIRE_EQ(shader.index, old_shader.index);
    REQUIRE_EQ(texture.index, old_texture.index);
    REQUIRE(shader.generation != old_shader.generation);
    REQUIRE(texture.generation != old_texture.generation);

    retirements.observe(device, *tc_shader_get(shader));
    retirements.observe(device, *tc_texture_get(texture));
    REQUIRE_EQ(device.retired_shaders.size(), 1u);
    REQUIRE_EQ(device.retired_textures.size(), 1u);
    CHECK_EQ(device.retired_shaders.front(), shader.index);
    CHECK_EQ(device.retired_textures.front(), texture.index);
    retirements.collect(device);
    CHECK_EQ(device.retired_shaders.size(), 1u);
    CHECK_EQ(device.retired_textures.size(), 1u);

    std::thread(release).join();
    REQUIRE(released);
    CHECK_EQ(device.retired_shaders.size(), 1u);
    CHECK_EQ(device.retired_textures.size(), 1u);
    retirements.collect(device);
    retirements.collect(device);
    CHECK_EQ(device.retired_shaders.size(), 2u);
    CHECK_EQ(device.retired_textures.size(), 2u);
}
