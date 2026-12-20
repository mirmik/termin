#include "guard_main.h"

#include "tgfx/resources/tc_shader_registry.h"
#include "tgfx/resources/tc_texture_registry.h"
#include "tgfx/tgfx_mesh_handle.hpp"
#include "tgfx/tgfx_texture_handle.hpp"
#include "tgfx2/tc_dependency_retirements.hpp"
#include "tgfx2/i_render_device.hpp"
#include "tgfx2/tc_mesh_bridge.hpp"
#include "tgfx2/tc_mesh_buffer_cache.hpp"
#include "tgfx2/tc_mesh_transfer.hpp"
#include "tgfx2/tc_shader_bridge.hpp"
#include "tgfx2/tc_shader_cache.hpp"
#include "tgfx2/tc_texture_cache.hpp"
#include "tgfx2/tc_texture_transfer.hpp"

#include <cstdio>
#include <functional>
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
        std::vector<tgfx::TcShaderKey> retired_shaders;
        std::vector<tgfx::TcTextureKey> retired_textures;
        std::vector<tgfx::TextureDesc> created_textures;
        std::vector<tgfx::TextureHandle> destroyed_textures;
        std::vector<uint8_t> uploaded_pixels;
        std::vector<const uint8_t*> upload_sources;
        tgfx::TcTextureCache texture_cache;
        bool fail_texture = false;
        std::function<void()> before_upload;
        std::vector<tgfx::ShaderHandle> destroyed_shaders;
        tgfx::TcShaderCache shader_cache;
        tgfx::TcDependencyRetirements retirements;
        uint32_t shader_count = 0;
        bool fail_fragment = false;
        std::function<void()> before_fragment;

        bool ensure_tc_shader(const tc_shader* source,
                              tgfx::ShaderHandle* vs,
                              tgfx::ShaderHandle* fs,
                              std::shared_ptr<const tc_shader>* resolved,
                              const tgfx::PreparedShader* prepared) override {
            return shader_cache.ensure(*this, retirements, source, vs, fs, resolved, prepared);
        }
        void invalidate_tc_shader_cache(tgfx::TcShaderKey key) override {
            retired_shaders.push_back(key);
            shader_cache.invalidate(*this, key);
        }
        tgfx::TextureHandle ensure_tc_texture(const tc_texture* source) override {
            return texture_cache.ensure(*this, retirements, source);
        }
        void invalidate_tc_texture_cache(tgfx::TcTextureKey key) override {
            retired_textures.push_back(key);
            texture_cache.invalidate(*this, key);
        }

        tgfx::BackendType backend_type() const override {
            return tgfx::BackendType::Vulkan;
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
        tgfx::TextureHandle create_texture(const tgfx::TextureDesc& desc) override {
            if (fail_texture)
                return {};
            created_textures.push_back(desc);
            return tgfx::TextureHandle{static_cast<uint32_t>(created_textures.size())};
        }
        tgfx::SamplerHandle create_sampler(const tgfx::SamplerDesc&) override {
            return {};
        }
        tgfx::ShaderHandle create_shader(const tgfx::ShaderDesc& desc) override {
            if (before_fragment && desc.stage == tgfx::ShaderStage::Fragment) {
                auto callback = std::exchange(before_fragment, {});
                callback();
            }
            if (fail_fragment && desc.stage == tgfx::ShaderStage::Fragment)
                return {};
            return tgfx::ShaderHandle{++shader_count};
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
        void destroy(tgfx::TextureHandle image) override {
            destroyed_textures.push_back(image);
        }
        void destroy(tgfx::SamplerHandle) override {}
        void destroy(tgfx::ShaderHandle shader) override {
            destroyed_shaders.push_back(shader);
        }
        void destroy(tgfx::PipelineHandle) override {}
        void destroy(tgfx::ResourceSetHandle) override {}

        void upload_buffer(tgfx::BufferHandle, std::span<const uint8_t>, uint64_t = 0) override {
            ++upload_buffer_count;
        }
        void upload_texture(tgfx::TextureHandle, std::span<const uint8_t> data, uint32_t = 0) override {
            if (before_upload) {
                auto callback = std::exchange(before_upload, {});
                callback();
            }
            uploaded_pixels.push_back(data.front());
            upload_sources.push_back(data.data());
        }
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

TEST_CASE("mesh cache shares buffers across draw edits and retires them by generation and buffer version") {
    FakeRenderDevice device;
    tgfx::TcMeshBufferCache cache;
    auto owner = termin::TcMesh::adopt(tc_mesh_create("gpu-cache-reuse"));
    const tc_vertex_layout layout = tc_vertex_layout_pos();
    float vertices[] = {0, 0, 0, 1, 0, 0, 0, 1, 0};
    const uint32_t indices[] = {0, 1, 2, 2, 1, 0};
    auto publish = [&] {
        return tc_mesh_set_data(owner.handle, vertices, 3, &layout, indices, 6, nullptr);
    };
    REQUIRE(publish());
    auto original = owner.read();
    REQUIRE(original);
    const auto first_buffers = cache.ensure(device, original.get());
    REQUIRE(first_buffers.first && first_buffers.second);
    REQUIRE(owner.set_draw_mode(TC_DRAW_LINES));
    auto lines = owner.read();
    REQUIRE(lines);
    CHECK(lines->header.version != original->header.version);
    CHECK_EQ(tc_mesh_buffer_version(lines.get()), tc_mesh_buffer_version(original.get()));
    CHECK(cache.ensure(device, lines.get()) == first_buffers);

    REQUIRE_EQ(lines->submesh_count, 1u);
    auto section = lines->submeshes[0];
    section.material_slot = 2;
    section.first_index = 2;
    section.index_count = 4;
    REQUIRE(owner.set_submeshes({section}));
    auto first = owner.read();
    REQUIRE(first);
    CHECK(first->header.version != lines->header.version);
    CHECK_EQ(tc_mesh_buffer_version(first.get()), tc_mesh_buffer_version(original.get()));
    CHECK(cache.ensure(device, first.get()) == first_buffers);
    REQUIRE(owner.set_draw_mode(TC_DRAW_LINES));
    REQUIRE(owner.set_submeshes({section}));
    CHECK_EQ(owner.version(), first->header.version);

    // Neither the original publication nor the intermediate edit owns the buffers alone.
    original = {};
    lines = {};
    cache.collect(device);
    CHECK(device.destroyed.empty());
    CHECK(cache.ensure(device, first.get()) == first_buffers);
    CHECK_EQ(device.create_buffer_count, 2);
    CHECK_EQ(device.upload_buffer_count, 2);

    vertices[0] = 2;
    REQUIRE(publish());
    auto second = owner.read();
    REQUIRE(second);
    CHECK(tc_mesh_buffer_version(second.get()) != tc_mesh_buffer_version(first.get()));
    const auto second_buffers = cache.ensure(device, second.get());
    REQUIRE(second_buffers.first != first_buffers.first);
    REQUIRE(second_buffers.second != first_buffers.second);
    CHECK(cache.ensure(device, first.get()) == first_buffers);

    owner = {};
    owner = termin::TcMesh::adopt(tc_mesh_create("gpu-cache-reuse"));
    REQUIRE_EQ(owner.handle.index, first->handle.index);
    REQUIRE(owner.handle.generation != first->handle.generation);
    vertices[0] = 3;
    REQUIRE(publish());
    auto replacement = owner.read();
    REQUIRE(replacement);
    REQUIRE_EQ(tc_mesh_buffer_version(replacement.get()), tc_mesh_buffer_version(first.get()));
    const auto replacement_buffers = cache.ensure(device, replacement.get());
    REQUIRE(replacement_buffers.first != first_buffers.first);
    REQUIRE(replacement_buffers.second != first_buffers.second);
    CHECK(cache.ensure(device, first.get()) == first_buffers);
    CHECK(cache.ensure(device, second.get()) == second_buffers);
    CHECK_EQ(device.create_buffer_count, 6);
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

namespace {
    termin::TcMesh upload_triangle() {
        auto owner = termin::TcMesh::adopt(tc_mesh_create("batched-triangle"));
        const auto layout = tc_vertex_layout_pos();
        const float vertices[] = {0, 0, 0, 1, 0, 0, 0, 1, 0};
        const uint32_t indices[] = {0, 1, 2};
        if (!tc_mesh_set_data(owner.handle, vertices, 3, &layout, indices, 3, nullptr))
            return {};
        return owner;
    }
} // namespace

TEST_CASE("Mesh batches split both buffers and publish only after every completion") {
    using Batch = tgfx::TcMeshUploadBatch;
    using Status = tgfx::TcMeshTransferStatus;
    FakeRenderDevice device;
    tgfx::TcMeshBufferCache cache;
    auto owner = upload_triangle();
    auto read = owner.read();
    REQUIRE(read);
    auto upload = cache.begin_upload(device, read.get());
    REQUIRE(upload.status() == Status::Recording);
    CHECK_FALSE(cache.publish(upload).first);
    CHECK_EQ(device.upload_buffer_count, 0);

    // The limit allows 16 whole bytes per interior copy. Only eight
    // index bytes fit after the last four vertex bytes in this slot.
    Batch first(device, 46, 17);
    for (int i = 0; i < 4; ++i)
        REQUIRE(first.append(upload) == Batch::Result::Recorded);
    CHECK(first.append(upload) == Batch::Result::Full);
    CHECK_EQ(first.size_bytes(), 44u);
    REQUIRE_EQ(first.count(), 4u);
    const auto vbo = first.copy(0).destination;
    const auto ibo = first.copy(3).destination;
    REQUIRE(vbo && ibo && vbo != ibo);
    for (size_t i = 0; i < 3; ++i) {
        const auto copy = first.copy(i);
        CHECK(copy.destination == vbo);
        CHECK_EQ(copy.offset, i * 16);
        CHECK_EQ(copy.destination_offset, i * 16);
        CHECK_EQ(copy.bytes.size(), i == 2 ? 4u : 16u);
        CHECK(copy.bytes.data() == static_cast<const uint8_t*>(read->vertices) + i * 16);
    }
    const auto* indices = reinterpret_cast<const uint8_t*>(read->indices);
    CHECK_EQ(first.copy(3).offset, 36u);
    CHECK_EQ(first.copy(3).destination_offset, 0u);
    CHECK_EQ(first.copy(3).bytes.size(), 8u);
    CHECK(first.copy(3).bytes.data() == indices);

    Batch second(device, 16);
    REQUIRE(second.append(upload) == Batch::Result::Recorded);
    CHECK(second.copy(0).destination == ibo);
    CHECK_EQ(second.copy(0).offset, 0u);
    CHECK_EQ(second.copy(0).destination_offset, 8u);
    CHECK_EQ(second.copy(0).bytes.size(), 4u);
    CHECK(second.copy(0).bytes.data() == indices + 8);
    REQUIRE(upload.status() == Status::Waiting);
    second.finish(true);
    CHECK(upload.status() == Status::Waiting);
    CHECK_FALSE(cache.publish(upload).first);
    first.finish(true);
    REQUIRE(upload.status() == Status::Complete);
    const auto pair = cache.publish(upload);
    CHECK(pair.first == vbo && pair.second == ibo);

    auto section = read->submeshes[0];
    section.material_slot = 3;
    REQUIRE(owner.set_submeshes({section}));
    auto edited = owner.read();
    REQUIRE(edited);
    auto hit = cache.begin_upload(device, edited.get());
    REQUIRE(hit.status() == Status::Complete);
    CHECK(cache.publish(hit) == pair);
    CHECK(cache.ensure(device, edited.get()) == pair);
    CHECK_EQ(device.create_buffer_count, 2);
    CHECK_EQ(device.upload_buffer_count, 0);
    hit = {};
    read = {};
    edited = {};
    owner = {};
    cache.collect(device);
    CHECK(device.destroyed.empty());
    upload = {};
    cache.collect(device);
    cache.clear(device);
    REQUIRE_EQ(device.destroyed.size(), 2u);
    CHECK(device.destroyed[0] == vbo && device.destroyed[1] == ibo);
}

TEST_CASE("Failed and cancelled mesh batches never expose a partial pair") {
    using Batch = tgfx::TcMeshUploadBatch;
    using Status = tgfx::TcMeshTransferStatus;
    FakeRenderDevice device;
    tgfx::TcMeshBufferCache cache;
    auto owner = upload_triangle();
    auto read = owner.read();
    REQUIRE(read);
    device.fail_buffer_number = 2;
    CHECK(cache.begin_upload(device, read.get()).status() == Status::Failed);
    REQUIRE_EQ(device.destroyed.size(), 1u);
    CHECK_EQ(device.destroyed.front().id, 101u);

    Batch vertices(device, 36), indices(device, 12);
    auto failed = cache.begin_upload(device, read.get());
    REQUIRE(vertices.append(failed) == Batch::Result::Recorded);
    REQUIRE(indices.append(failed) == Batch::Result::Recorded);
    indices.finish(false);
    CHECK(failed.status() == Status::Failed);
    CHECK_FALSE(cache.publish(failed).first);
    CHECK_EQ(device.destroyed.size(), 1u);
    vertices.finish(true);
    CHECK_EQ(device.destroyed.size(), 3u);
    CHECK(failed.status() == Status::Failed);
    failed = {};

    auto cancelled = cache.begin_upload(device, read.get());
    REQUIRE(vertices.append(cancelled) == Batch::Result::Recorded);
    REQUIRE(indices.append(cancelled) == Batch::Result::Recorded);
    cancelled = {};
    vertices.finish(true);
    CHECK_EQ(device.destroyed.size(), 3u);
    indices.finish(true);
    CHECK_EQ(device.destroyed.size(), 5u);
    auto abandoned = cache.begin_upload(device, read.get());
    {
        Batch dropped(device, 48);
        REQUIRE(dropped.append(abandoned) == Batch::Result::Recorded);
    }
    CHECK(abandoned.status() == Status::Failed);
    abandoned = {};
    CHECK_EQ(device.destroyed.size(), 7u);
    auto pair = cache.ensure(device, read.get());
    CHECK(pair.first && pair.second);
    CHECK_EQ(device.upload_buffer_count, 2);
    cache.clear(device);
    CHECK_EQ(device.destroyed.size(), 9u);
}

TEST_CASE("Mesh copies respect vertex tails, staging alignment and the owning device") {
    using Batch = tgfx::TcMeshUploadBatch;
    using Status = tgfx::TcMeshTransferStatus;
    FakeRenderDevice device, other;
    tgfx::TcMeshBufferCache cache, foreign;
    auto owner = termin::TcMesh::adopt(tc_mesh_create("odd-stride"));
    auto layout = tc_vertex_layout_pos();
    layout.stride = 13;
    const uint32_t indices[] = {0, 1, 2};
    REQUIRE(tc_mesh_set_data(owner.handle, nullptr, 3, &layout, indices, 3, nullptr));
    auto read = owner.read();
    REQUIRE(read);
    auto upload = cache.begin_upload(device, read.get());
    Batch wrong(other, 52);
    CHECK(wrong.append(upload) == Batch::Result::Failed);
    CHECK_EQ(wrong.count(), 0u);
    Batch batch(device, 56);
    CHECK(batch.append(upload, SIZE_MAX) == Batch::Result::Full);
    CHECK(batch.append(upload, 55) == Batch::Result::Full);
    CHECK_EQ(batch.size_bytes(), 0u);
    REQUIRE(batch.append(upload, 3) == Batch::Result::Recorded);
    REQUIRE(batch.append(upload) == Batch::Result::Recorded);
    CHECK_EQ(batch.copy(0).offset, 4u);
    CHECK_EQ(batch.copy(0).bytes.size(), 39u);
    CHECK_EQ(batch.copy(1).offset, 44u);
    CHECK_EQ(batch.copy(1).destination_offset, 0u);
    CHECK_EQ(batch.copy(1).bytes.size(), 12u);
    CHECK_EQ(batch.size_bytes(), 56u);
    batch.finish(true);
    REQUIRE(upload.status() == Status::Complete);
    CHECK_FALSE(foreign.publish(upload).first);
    CHECK(cache.publish(upload).first);
    cache.clear(device);
    CHECK_FALSE(cache.publish(upload).first);
    CHECK(upload.status() == Status::Failed);
    CHECK_EQ(device.destroyed.size(), 2u);
    CHECK(other.destroyed.empty());
}

TEST_CASE("Synchronous mesh ensure can win while both private copies await completion") {
    using Batch = tgfx::TcMeshUploadBatch;
    FakeRenderDevice device;
    tgfx::TcMeshBufferCache cache;
    auto owner = upload_triangle();
    auto read = owner.read();
    REQUIRE(read);
    auto upload = cache.begin_upload(device, read.get());
    Batch batch(device, 48);
    REQUIRE(batch.append(upload) == Batch::Result::Recorded);
    REQUIRE(batch.append(upload) == Batch::Result::Recorded);
    const auto vbo = batch.copy(0).destination;
    const auto ibo = batch.copy(1).destination;
    const auto winner = cache.ensure(device, read.get());
    REQUIRE(winner.first && winner.second);
    CHECK(winner.first != vbo && winner.second != ibo);
    CHECK(device.destroyed.empty());
    batch.finish(true);
    CHECK(cache.publish(upload) == winner);
    CHECK(cache.ensure(device, read.get()) == winner);
    REQUIRE_EQ(device.destroyed.size(), 2u);
    CHECK(device.destroyed[0] == vbo && device.destroyed[1] == ibo);
    cache.clear(device);
    REQUIRE_EQ(device.destroyed.size(), 4u);
    CHECK(device.destroyed[2] == winner.first && device.destroyed[3] == winner.second);
}

TEST_CASE("An in-flight mesh read survives slot reuse and retires only its own buffers") {
    using Batch = tgfx::TcMeshUploadBatch;
    FakeRenderDevice device;
    tgfx::TcMeshBufferCache cache;
    auto owner = upload_triangle();
    auto original = owner.read();
    REQUIRE(original);
    const auto key = tgfx::describe_mesh_buffers(original.get()).key;
    auto upload = cache.begin_upload(device, original.get());
    Batch batch(device, 48);
    REQUIRE(batch.append(upload) == Batch::Result::Recorded);
    original = {};
    owner = {};
    owner = upload_triangle();
    auto next = owner.read();
    REQUIRE(next);
    const auto next_key = tgfx::describe_mesh_buffers(next.get()).key;
    REQUIRE_EQ(next_key.index, key.index);
    REQUIRE(next_key.generation != key.generation);
    REQUIRE_EQ(next_key.version, key.version);
    const auto replacement = cache.ensure(device, next.get());
    REQUIRE(batch.append(upload) == Batch::Result::Recorded);
    batch.finish(true);
    const auto old = cache.publish(upload);
    REQUIRE(old.first && old.second);
    CHECK(old.first != replacement.first && old.second != replacement.second);
    cache.collect(device);
    CHECK(device.destroyed.empty());
    upload = {};
    cache.collect(device);
    REQUIRE_EQ(device.destroyed.size(), 2u);
    CHECK(device.destroyed[0] == old.first && device.destroyed[1] == old.second);
    CHECK(cache.ensure(device, next.get()) == replacement);
    cache.clear(device);
    CHECK_EQ(device.destroyed.size(), 4u);
}

TEST_CASE("Dependency retirement defers GPU calls and does not evict a reused slot twice") {
    FakeRenderDevice device;
    tgfx::TcDependencyRetirements retirements;
    auto shader = tc_shader_create(nullptr);
    auto texture = tc_texture_create(nullptr);
    REQUIRE(tc_shader_is_valid(shader));
    REQUIRE(tc_texture_is_valid(texture));
    {
        auto source = termin::TcShaderRead::read(shader);
        REQUIRE(source);
        retirements.observe(*source);
    }
    {
        const uint8_t byte = 17;
        const tc_texture_pixel_data pixel{&byte, 1, 1, 1, 1};
        REQUIRE(tc_texture_set_data(texture, &pixel, nullptr, nullptr));
        auto image = termin::TcTextureRead::read(texture);
        REQUIRE(image);
        retirements.observe(*image.get());
    }

    bool released = false;
    auto release = [&]() {
        released = tc_shader_release_handle(shader) && tc_texture_release_handle(texture);
    };
    std::thread(release).join();
    REQUIRE(released);
    CHECK(device.retired_shaders.empty());
    CHECK(device.retired_textures.empty());

    const auto old_shader = shader;
    const auto old_texture = texture;
    shader = tc_shader_create(nullptr);
    texture = tc_texture_create(nullptr);
    REQUIRE(tc_shader_is_valid(shader));
    REQUIRE(tc_texture_is_valid(texture));
    REQUIRE_EQ(shader.index, old_shader.index);
    REQUIRE_EQ(texture.index, old_texture.index);
    REQUIRE(shader.generation != old_shader.generation);
    REQUIRE(texture.generation != old_texture.generation);

    {
        auto source = termin::TcShaderRead::read(shader);
        REQUIRE(source);
        retirements.observe(*source);
    }
    {
        const uint8_t byte = 17;
        const tc_texture_pixel_data pixel{&byte, 1, 1, 1, 1};
        REQUIRE(tc_texture_set_data(texture, &pixel, nullptr, nullptr));
        auto image = termin::TcTextureRead::read(texture);
        REQUIRE(image);
        retirements.observe(*image.get());
    }
    // Earlier generations no longer occupy the same cache entry.
    CHECK(device.retired_shaders.empty());
    CHECK(device.retired_textures.empty());
    retirements.collect(device);
    REQUIRE_EQ(device.retired_shaders.size(), 1u);
    CHECK_EQ(device.retired_shaders.front().index, old_shader.index);
    CHECK_EQ(device.retired_shaders.front().generation, old_shader.generation);
    REQUIRE_EQ(device.retired_textures.size(), 1u);
    CHECK_EQ(device.retired_textures.front().index, old_texture.index);
    CHECK_EQ(device.retired_textures.front().generation, old_texture.generation);

    std::thread(release).join();
    REQUIRE(released);
    CHECK_EQ(device.retired_shaders.size(), 1u);
    CHECK_EQ(device.retired_textures.size(), 1u);
    retirements.collect(device);
    retirements.collect(device);
    CHECK_EQ(device.retired_shaders.size(), 2u);
    CHECK_EQ(device.retired_textures.size(), 2u);
}

TEST_CASE("Texture cache keeps old images until every sampler revision is retired, even after slot reuse") {
    FakeRenderDevice device;
    auto owner = termin::TcTexture::adopt(tc_texture_create("cache-sampled-image"));
    const uint8_t bytes[] = {17, 81, 209};
    REQUIRE(owner.set_data({bytes, 1, 1, 1, 1}));
    auto old = owner.read();
    REQUIRE(old);
    // A copy of the public struct cannot claim an existing cache key.
    tc_texture detached = *old.get();
    CHECK_FALSE(device.ensure_tc_texture(&detached));
    CHECK(device.created_textures.empty());
    const auto original = device.ensure_tc_texture(old.get());
    REQUIRE(original);
    auto sampler = old->sampler;
    sampler.min_filter = TC_SAMPLER_FILTER_NEAREST;
    REQUIRE(owner.set_sampler(sampler));
    auto resampled = owner.read();
    REQUIRE(resampled);
    CHECK(resampled->revision != old->revision);
    CHECK_EQ(resampled->version, old->version);
    CHECK(device.ensure_tc_texture(resampled.get()) == original);
    CHECK_EQ(device.uploaded_pixels.size(), 1u);

    REQUIRE(owner.set_data({bytes + 1, 1, 1, 1, 1}));
    auto current = owner.read();
    REQUIRE(current);
    device.fail_texture = true;
    CHECK_FALSE(device.ensure_tc_texture(current.get()));
    CHECK(device.ensure_tc_texture(old.get()) == original);
    device.fail_texture = false;
    const auto replacement = device.ensure_tc_texture(current.get());
    REQUIRE(replacement);
    CHECK(replacement != original);
    const auto previous = owner.handle;
    REQUIRE(tc_texture_unpublish(previous));
    owner = {};
    REQUIRE(!tc_texture_is_valid(previous));
    auto reused = termin::TcTexture::adopt(tc_texture_create("cache-sampled-image"));
    REQUIRE_EQ(reused.handle.index, previous.index);
    REQUIRE(reused.handle.generation != previous.generation);
    REQUIRE(reused.set_data({bytes + 2, 1, 1, 1, 1}));
    auto latest = reused.read();
    REQUIRE(latest);
    CHECK_EQ(latest->version, old->version);
    const auto next = device.ensure_tc_texture(latest.get());
    REQUIRE(next);
    CHECK(next != original);
    CHECK(next != replacement);
    CHECK(device.ensure_tc_texture(old.get()) == original);
    CHECK(device.ensure_tc_texture(current.get()) == replacement);
    CHECK(device.uploaded_pixels == std::vector<uint8_t>({17, 81, 209}));
    old = {};
    device.retirements.collect(device);
    CHECK(device.destroyed_textures.empty());

    std::thread([read = std::move(resampled)]() mutable { read = {}; }).join();
    CHECK(device.destroyed_textures.empty());
    device.retirements.collect(device);
    REQUIRE_EQ(device.destroyed_textures.size(), 1u);
    CHECK(device.destroyed_textures[0] == original);
    REQUIRE_EQ(device.retired_textures.size(), 1u);
    CHECK_EQ(device.retired_textures[0].generation, previous.generation);
    CHECK_EQ(device.retired_textures[0].version, latest->version);
    current = {};
    device.retirements.collect(device);
    REQUIRE_EQ(device.destroyed_textures.size(), 2u);
    CHECK(device.destroyed_textures[1] == replacement);
    CHECK(device.ensure_tc_texture(latest.get()) == next);
    device.texture_cache.clear(device);
    latest = {};
    reused = {};
    device.retirements.collect(device);
    REQUIRE_EQ(device.destroyed_textures.size(), 3u);
    CHECK(device.destroyed_textures[2] == next);
}

TEST_CASE("Texture cache publishes only a completed upload and discards a duplicate from reentrant device work") {
    FakeRenderDevice device;
    auto owner = termin::TcTexture::adopt(tc_texture_create(nullptr));
    const uint8_t byte = 71;
    REQUIRE(owner.set_data({&byte, 1, 1, 1, 1}));
    auto read = owner.read();
    REQUIRE(read);
    tgfx::TextureHandle nested;
    device.before_upload = [&] { nested = device.ensure_tc_texture(read.get()); };
    auto image = device.ensure_tc_texture(read.get());
    REQUIRE(image);
    CHECK(image == nested);
    CHECK_EQ(device.created_textures.size(), 2u);
    REQUIRE_EQ(device.destroyed_textures.size(), 1u);
    CHECK(device.destroyed_textures[0] != image);
    CHECK(device.ensure_tc_texture(read.get()) == image);
    device.texture_cache.clear(device);
    REQUIRE_EQ(device.destroyed_textures.size(), 2u);
    CHECK(device.destroyed_textures[1] == image);
}

TEST_CASE("Texture batches borrow odd RGB mip levels and publish only after every completion") {
    using Batch = tgfx::TcTextureUploadBatch;
    using Status = tgfx::TcTextureTransferStatus;
    FakeRenderDevice device;
    auto owner = termin::TcTexture::adopt(tc_texture_create(nullptr));
    uint8_t rgb[7 * 5 * 3]{};
    for (size_t i = 0; i < sizeof(rgb); ++i)
        rgb[i] = uint8_t(i);
    REQUIRE(owner.set_data({rgb, sizeof(rgb), 7, 5, 3}));
    REQUIRE(tc_texture_set_encoding(owner.handle, TC_TEXTURE_ENCODING_SRGB));
    REQUIRE(owner.set_mipmap(true));
    auto read = owner.read();
    const auto* levels = tc_texture_get_upload(read.get());
    REQUIRE(levels && levels->count == 3);
    auto& cache = device.texture_cache;
    auto upload = cache.begin_upload(device, read.get());
    REQUIRE(upload.status() == Status::Recording);
    REQUIRE_EQ(device.created_textures.size(), 1u);
    CHECK(device.created_textures[0].format == tgfx::PixelFormat::RGBA8_sRGB);
    CHECK_EQ(device.created_textures[0].mip_levels, 3u);
    CHECK_FALSE(cache.publish(device.retirements, upload));

    // Two rows per strip, 28 bytes per row. The second strip starts at
    // offset 64. A full batch must not consume the last row.
    Batch first(device, 120, 16, 56);
    REQUIRE(first.append(upload) == Batch::Result::Recorded);
    REQUIRE(first.append(upload) == Batch::Result::Recorded);
    CHECK(first.append(upload) == Batch::Result::Full);
    REQUIRE_EQ(first.count(), 2u);
    CHECK_EQ(first.size_bytes(), 120u);
    CHECK_EQ(first.copy(0).offset, 0u);
    CHECK_EQ(first.copy(1).offset, 64u);
    CHECK_EQ(first.copy(1).row, 2u);
    CHECK_EQ(first.copy(1).width, 7u);
    CHECK_EQ(first.copy(1).height, 2u);
    CHECK(first.copy(0).bytes.data() == levels->levels[0].data);
    CHECK(first.copy(1).bytes.data() == levels->levels[0].data + 56);
    const auto image = first.copy(0).destination;
    Batch second(device, 120, 16, 56);
    for (int i = 0; i < 3; ++i)
        REQUIRE(second.append(upload) == Batch::Result::Recorded);
    REQUIRE(upload.status() == Status::Waiting);
    CHECK_EQ(second.size_bytes(), 68u);
    CHECK_EQ(second.copy(0).row, 4u);
    CHECK_EQ(second.copy(0).height, 1u);
    CHECK(second.copy(0).bytes.data() == levels->levels[0].data + 112);
    for (uint32_t m = 1; m < 3; ++m) {
        const auto copy = second.copy(m);
        CHECK(copy.destination == image);
        CHECK_EQ(copy.mip, m);
        CHECK_EQ(copy.row, 0u);
        CHECK_EQ(copy.width, 7u >> m);
        CHECK_EQ(copy.height, 5u >> m);
        CHECK_EQ(copy.offset, 32u * m);
        CHECK(copy.bytes.data() == levels->levels[m].data);
        CHECK_EQ(copy.bytes.size(), levels->levels[m].size);
    }
    // Simulate an executor polling the later fence first.
    second.finish(true);
    CHECK(upload.status() == Status::Waiting);
    CHECK_FALSE(cache.publish(device.retirements, upload));
    first.finish(true);
    REQUIRE(upload.status() == Status::Complete);
    CHECK(cache.publish(device.retirements, upload) == image);
    CHECK(device.ensure_tc_texture(read.get()) == image);
    CHECK(device.uploaded_pixels.empty());

    auto sampler = read->sampler;
    sampler.min_filter = TC_SAMPLER_FILTER_NEAREST;
    REQUIRE(owner.set_sampler(sampler));
    auto resampled = owner.read();
    auto hit = cache.begin_upload(device, resampled.get());
    REQUIRE(hit.status() == Status::Complete);
    CHECK(cache.publish(device.retirements, hit) == image);
    CHECK_EQ(device.created_textures.size(), 1u);
    CHECK(device.uploaded_pixels.empty());
    cache.clear(device);
}

TEST_CASE("Cancelled texture transfer keeps outstanding copies alive and never enters the cache") {
    using Batch = tgfx::TcTextureUploadBatch;
    FakeRenderDevice device;
    auto owner = termin::TcTexture::adopt(tc_texture_create(nullptr));
    const uint8_t pixels[] = {17, 81, 209};
    REQUIRE(owner.set_data({pixels, sizeof(pixels), 1, 3, 1}));
    auto read = owner.read();
    auto upload = device.texture_cache.begin_upload(device, read.get());
    Batch first(device, 1, 4), second(device, 1, 4);
    REQUIRE(first.append(upload) == Batch::Result::Recorded);
    REQUIRE(second.append(upload) == Batch::Result::Recorded);
    const auto abandoned = first.copy(0).destination;
    upload = {};
    auto ready = device.ensure_tc_texture(read.get());
    REQUIRE(ready && ready != abandoned);
    CHECK_EQ(device.created_textures.size(), 2u);
    REQUIRE(owner.set_data({pixels + 2, 1, 1, 1, 1}));
    read = {};
    first.finish(true);
    device.retirements.collect(device);
    CHECK(device.destroyed_textures.empty());
    CHECK_EQ(second.copy(0).bytes.front(), 81u);
    second.finish(true);
    REQUIRE_EQ(device.destroyed_textures.size(), 1u);
    CHECK(device.destroyed_textures[0] == abandoned);
    device.retirements.collect(device);
    CHECK_EQ(device.destroyed_textures.size(), 2u);
}

TEST_CASE("Texture transfer rejects invalid input, insufficient space and a failed batch, then retries") {
    using Batch = tgfx::TcTextureUploadBatch;
    using Status = tgfx::TcTextureTransferStatus;
    FakeRenderDevice device;
    auto& cache = device.texture_cache;
    auto owner = termin::TcTexture::adopt(tc_texture_create(nullptr));
    const uint8_t bytes[] = {1, 2, 3, 4, 5, 6};
    REQUIRE(owner.set_data({bytes, sizeof(bytes), 3, 2, 1}));
    auto read = owner.read();
    REQUIRE(read);
    tc_texture detached = *read.get();
    CHECK(cache.begin_upload(device, &detached).status() == Status::Failed);
    device.fail_texture = true;
    CHECK(cache.begin_upload(device, read.get()).status() == Status::Failed);
    device.fail_texture = false;
    CHECK(device.created_textures.empty());
    {
        auto upload = cache.begin_upload(device, read.get());
        Batch small(device, 2, 4);
        CHECK(small.append(upload) == Batch::Result::Failed);
        CHECK(upload.status() == Status::Failed);
        CHECK_EQ(small.count(), 0u);
    }
    CHECK_EQ(device.destroyed_textures.size(), 1u);
    auto upload = cache.begin_upload(device, read.get());
    Batch first(device, 6, 4), second(device, 6, 4);
    REQUIRE(first.append(upload) == Batch::Result::Recorded);
    first.finish(false);
    CHECK(upload.status() == Status::Failed);
    CHECK_FALSE(cache.publish(device.retirements, upload));
    upload = cache.begin_upload(device, read.get());
    {
        Batch discarded(device, 8, 4);
        REQUIRE(discarded.append(upload) == Batch::Result::Recorded);
    }
    CHECK(upload.status() == Status::Failed);
    upload = cache.begin_upload(device, read.get());
    REQUIRE(second.append(upload) == Batch::Result::Recorded);
    CHECK(upload.status() == Status::Waiting);
    second.finish(true);
    REQUIRE(cache.publish(device.retirements, upload));
    CHECK_EQ(device.destroyed_textures.size(), 3u);
    cache.clear(device);
    CHECK_EQ(device.destroyed_textures.size(), 4u);
}

TEST_CASE("A synchronous cache winner survives delayed upload and an independent replacement version") {
    using Batch = tgfx::TcTextureUploadBatch;
    FakeRenderDevice device, other;
    auto owner = termin::TcTexture::adopt(tc_texture_create(nullptr));
    const uint8_t bytes[] = {17, 81, 82, 83, 84};
    REQUIRE(owner.set_data({bytes, 1, 1, 1, 1}));
    auto read = owner.read();
    auto& cache = device.texture_cache;
    auto old = cache.begin_upload(device, read.get());
    Batch wrong(other, 8, 4);
    CHECK(wrong.append(old) == Batch::Result::Failed);
    Batch batch(device, 16, 3);
    REQUIRE(batch.append(old) == Batch::Result::Recorded);
    const auto loser = batch.copy(0).destination;
    const auto winner = device.ensure_tc_texture(read.get());
    REQUIRE(winner && winner != loser);
    REQUIRE(owner.set_data({bytes + 1, 4, 1, 1, 4}));
    auto current = owner.read();
    auto next = cache.begin_upload(device, current.get());
    REQUIRE(batch.append(next) == Batch::Result::Recorded);
    // Both the three-byte staging alignment and the RGBA texel size apply.
    CHECK_EQ(batch.copy(1).offset, 12u);
    CHECK_EQ(batch.size_bytes(), 16u);
    const auto replacement = batch.copy(1).destination;
    CHECK_EQ(batch.copy(1).bytes.front(), 81u);
    CHECK(device.destroyed_textures.empty());
    batch.finish(true);
    CHECK_FALSE(other.texture_cache.publish(other.retirements, old));
    CHECK(cache.publish(device.retirements, old) == winner);
    REQUIRE_EQ(device.destroyed_textures.size(), 1u);
    CHECK(device.destroyed_textures[0] == loser);
    CHECK(cache.publish(device.retirements, next) == replacement);
    CHECK(device.ensure_tc_texture(current.get()) == replacement);
    CHECK(device.ensure_tc_texture(read.get()) == winner);
    CHECK_EQ(device.uploaded_pixels.size(), 1u);
    cache.clear(device);
}

TEST_CASE("device caches borrow the same normalized mip levels from a CPU image") {
    FakeRenderDevice a, b;
    auto owner = termin::TcTexture::adopt(tc_texture_create(nullptr));
    const uint8_t rgb[] = {0, 0, 0, 255, 255, 255, 0, 0, 0, 255, 255, 255};
    REQUIRE(owner.set_data({rgb, sizeof(rgb), 4, 1, 3}));
    REQUIRE(tc_texture_set_encoding(owner.handle, TC_TEXTURE_ENCODING_SRGB));
    REQUIRE(owner.set_mipmap(true));
    auto read = owner.read();
    const auto* upload = tc_texture_get_upload(read.get());
    REQUIRE(upload && upload->count == 3);
    CHECK_EQ(upload->extra_bytes, 16u + 8u + 4u);
    CHECK_EQ(upload->levels[0].data[3], 255u);
    CHECK_EQ(upload->levels[1].data[0], 188u);
    CHECK_EQ(upload->levels[2].data[3], 255u);
    for (auto* device : {&a, &b}) {
        REQUIRE(device->ensure_tc_texture(read.get()));
        REQUIRE_EQ(device->created_textures.size(), 1u);
        CHECK(device->created_textures[0].format == tgfx::PixelFormat::RGBA8_sRGB);
        CHECK_EQ(device->created_textures[0].mip_levels, 3u);
        REQUIRE_EQ(device->upload_sources.size(), 3u);
        for (size_t i = 0; i < 3; ++i)
            CHECK(device->upload_sources[i] == upload->levels[i].data);
    }
}

TEST_CASE("GPU-first texture versions allocate disjoint attachments without CPU uploads") {
    FakeRenderDevice device;
    auto target = termin::TcTexture::adopt(tc_texture_create_transient());
    const uint32_t usage = TC_TEXTURE_USAGE_SAMPLED | TC_TEXTURE_USAGE_COLOR_ATTACHMENT | TC_TEXTURE_USAGE_COPY_SRC;
    REQUIRE(tc_texture_configure_target(target.handle, 21, 14, TC_TEXTURE_RGBA8, TC_TEXTURE_ENCODING_LINEAR, usage));
    auto before = target.read();
    REQUIRE(before);
    CHECK(tc_texture_get_upload(before.get()) == nullptr);
    CHECK(device.texture_cache.begin_upload(device, before.get()).status() == tgfx::TcTextureTransferStatus::Failed);
    auto first = device.ensure_tc_texture(before.get());
    REQUIRE(first);
    REQUIRE(tc_texture_configure_target(target.handle, 42, 28, TC_TEXTURE_RGBA8, TC_TEXTURE_ENCODING_SRGB, usage));
    auto after = target.read();
    REQUIRE(after);
    auto second = device.ensure_tc_texture(after.get());
    REQUIRE(second);
    CHECK(second != first);
    CHECK(device.ensure_tc_texture(before.get()) == first);
    CHECK(device.uploaded_pixels.empty());
    REQUIRE_EQ(device.created_textures.size(), 2u);
    CHECK_EQ(device.created_textures.front().width, 21u);
    CHECK_EQ(device.created_textures.back().width, 42u);
    CHECK(device.created_textures.front().format == tgfx::PixelFormat::RGBA8_UNorm);
    CHECK(device.created_textures.back().format == tgfx::PixelFormat::RGBA8_sRGB);
    CHECK(device.created_textures.front().usage ==
          (tgfx::TextureUsage::Sampled | tgfx::TextureUsage::ColorAttachment |
           tgfx::TextureUsage::CopySrc | tgfx::TextureUsage::CopyDst));
    target = {};
    after = {};
    device.retirements.collect(device);
    REQUIRE_EQ(device.destroyed_textures.size(), 1u);
    CHECK(device.destroyed_textures[0] == second);
    before = {};
    device.retirements.collect(device);
    REQUIRE_EQ(device.destroyed_textures.size(), 2u);
    CHECK(device.destroyed_textures[1] == first);
}

TEST_CASE("Shader device cache keeps both stages and reflection across equivalent parameter writes") {
    FakeRenderDevice device;
    termin::TcShaderCreateInfo info;
    info.uuid = "gpu-shader-equivalent-parameters";
    info.language = TC_SHADER_LANGUAGE_GLSL;
    info.artifact_policy = TC_SHADER_ARTIFACT_OPTIONAL;
    info.sources.vertex = "#version 450\nvoid main() { gl_Position = vec4(0.0, 0.0, 0.0, 1.0); }\n";
    info.sources.fragment = "#version 450\n"
                            "layout(std140, binding = 0) uniform material { float roughness; };\n"
                            "layout(location = 0) out vec4 color;\n"
                            "void main() { color = vec4(roughness); }\n";
    auto owner = termin::TcShader::from_sources(info);
    REQUIRE(owner.is_valid());
    const tc_material_ubo_entry entry{"roughness", "Float", 0, 4};
    tc_shader_resource_field field{"roughness", "Float", 0, 4};
    tc_shader_resource_binding binding{};
    std::snprintf(binding.name, sizeof(binding.name), "material");
    binding.kind = TC_SHADER_RESOURCE_CONSTANT_BUFFER;
    binding.scope = TC_SHADER_RESOURCE_SCOPE_MATERIAL;
    binding.stage_mask = TC_SHADER_STAGE_FRAGMENT;
    binding.size = 16;
    binding.fields = &field;
    binding.field_count = 1;
    REQUIRE(owner.set_material_ubo_layout(&entry, 1, 16));
    REQUIRE(owner.set_resource_layout(&binding, 1));

    auto resolve = [&](termin::Tgfx2ShaderView& view) {
        auto source = owner.read();
        return termin::tc_shader_resolve_tgfx2(source.get(), &device, &view);
    };
    auto check_reuse = [&](const termin::Tgfx2ShaderView& expected) {
        termin::Tgfx2ShaderView again;
        REQUIRE(resolve(again));
        CHECK(again.source.get() == expected.source.get());
        CHECK(again.resolved_shader == expected.resolved_shader);
        CHECK(again.vertex_shader == expected.vertex_shader);
        CHECK(again.fragment_shader == expected.fragment_shader);
    };
    termin::Tgfx2ShaderView original;
    REQUIRE(resolve(original));
    REQUIRE_EQ(device.shader_count, 2u);
    CHECK_EQ(tc_shader_material_ubo_entry_count(original.source.get()), 1u);
    REQUIRE(original.resolved_shader);
    CHECK(tc_shader_find_resource_binding(original.resolved_shader.get(), "material") != nullptr);

    REQUIRE(owner.set_features(TC_SHADER_FEATURE_NONE));
    REQUIRE(owner.clear_feature(TC_SHADER_FEATURE_LIGHTING_UBO));
    CHECK_FALSE(owner.set_language(TC_SHADER_LANGUAGE_GLSL));
    CHECK_FALSE(owner.set_artifact_policy(TC_SHADER_ARTIFACT_OPTIONAL));
    REQUIRE(owner.set_material_ubo_layout(&entry, 1, 16));
    REQUIRE(owner.set_resource_layout(&binding, 1));
    check_reuse(original);
    CHECK_EQ(device.shader_count, 2u);

    REQUIRE(owner.set_feature(TC_SHADER_FEATURE_LIGHTING_UBO));
    termin::Tgfx2ShaderView current;
    REQUIRE(resolve(current));
    CHECK_EQ(current.source_version, original.source_version + 1);
    CHECK_EQ(original.source->features, 0u);
    CHECK_EQ(current.source->features, static_cast<uint32_t>(TC_SHADER_FEATURE_LIGHTING_UBO));
    CHECK(current.vertex_shader != original.vertex_shader);
    CHECK(current.fragment_shader != original.fragment_shader);
    REQUIRE(owner.set_feature(TC_SHADER_FEATURE_LIGHTING_UBO));
    REQUIRE(owner.set_features(TC_SHADER_FEATURE_LIGHTING_UBO));
    check_reuse(current);
    CHECK_EQ(device.shader_count, 4u);

    device.retirements.collect(device);
    CHECK(device.destroyed_shaders.empty());
    original = {};
    device.retirements.collect(device);
    CHECK_EQ(device.destroyed_shaders.size(), 2u);
    check_reuse(current);
    CHECK_EQ(device.shader_count, 4u);
    owner = {};
    current = {};
    device.retirements.collect(device);
    CHECK_EQ(device.destroyed_shaders.size(), 4u);
}

TEST_CASE("Prepared stages carry reflection into the matching device cache without a second artifact read") {
    FakeRenderDevice device;
    int reads = 0;
    termin::ShaderArtifactResolver settings("memory", {}, {}, false, false,
        [&](std::string_view path, std::vector<uint8_t>& out) {
            ++reads;
            if (path.ends_with(".layout.json")) {
                constexpr std::string_view layout =
                    R"({"resources":[{"name":"from_worker","kind":"constant_buffer","set":0,"binding":0,"stage_mask":1,"size":16}]})";
                out.assign(layout.begin(), layout.end());
                return true;
            }
            if (!path.ends_with(".spv")) return false;
            out = {1, 2, 3, 4};
            return true;
        });
    device.configure_shader_artifacts(settings);
    termin::TcShaderCreateInfo info;
    info.uuid = "prepared-device-program";
    info.language = TC_SHADER_LANGUAGE_SLANG;
    info.artifact_policy = TC_SHADER_ARTIFACT_REQUIRED;
    info.sources.vertex = "vertex A";
    info.sources.fragment = "fragment A";
    auto owner = termin::TcShader::from_sources(info);
    auto source = owner.read();
    REQUIRE(source);
    const auto target = tgfx::ShaderPreparationTarget::capture(device);
    // Test the handoff on the owner. Applications with a read callback need
    // not allow running their callback on a loader thread.
    auto program = tgfx::prepare_shader_artifacts(settings, target, source.get());
    REQUIRE(program);
    const int prepared_reads = reads;
    CHECK(prepared_reads > 0);
    CHECK_EQ(device.shader_count, 0u);
    CHECK_FALSE(tc_shader_has_resource_layout(source.get()));
    termin::Tgfx2ShaderView view;
    FakeRenderDevice other;
    other.configure_shader_artifacts(settings);
    CHECK_FALSE(termin::tc_shader_resolve_tgfx2(source.get(), &other, &view, program.get()));
    CHECK_EQ(other.shader_count, 0u);
    device.fail_fragment = true;
    CHECK_FALSE(termin::tc_shader_resolve_tgfx2(source.get(), &device, &view, program.get()));
    CHECK_FALSE(view.resolved_shader);
    REQUIRE_EQ(device.destroyed_shaders.size(), 1u);
    device.fail_fragment = false;
    REQUIRE(termin::tc_shader_resolve_tgfx2(source.get(), &device, &view, program.get()));
    CHECK(tc_shader_has_contract(view.resolved_shader.get()));
    CHECK(tc_shader_find_resource_binding(view.resolved_shader.get(), "from_worker") != nullptr);
    termin::Tgfx2ShaderView hit;
    REQUIRE(termin::tc_shader_resolve_tgfx2(source.get(), &device, &hit));
    CHECK(hit.resolved_shader == view.resolved_shader);
    CHECK_EQ(device.shader_count, 3u);
    REQUIRE(owner.set_sources("vertex B", "fragment B"));
    auto changed = owner.read();
    CHECK_FALSE(termin::tc_shader_resolve_tgfx2(changed.get(), &device, &hit, program.get()));
    device.configure_shader_artifacts(settings);
    CHECK_FALSE(termin::tc_shader_resolve_tgfx2(source.get(), &device, &hit, program.get()));
    CHECK_EQ(reads, prepared_reads);
    CHECK_EQ(device.shader_count, 3u);
    source = {};
    view = {};
    device.retirements.collect(device);
    CHECK_EQ(device.destroyed_shaders.size(), 3u); // Keeping program alive cannot pin the registry version.
}

TEST_CASE("Shader device cache retains old frames through failed and successful reload and slot reuse") {
    FakeRenderDevice device;
    std::string binding = "old_draw";
    termin::ShaderArtifactResolver resolver(
        "memory", {}, {}, false, false,
        [&](std::string_view path, std::vector<uint8_t>& out) {
            if (path.ends_with(".layout.json")) {
                std::string json = R"({"resources":[{"name":")" + binding +
                    R"(","kind":"constant_buffer","set":0,"binding":0,"stage_mask":1,"size":16}]})";
                out.assign(json.begin(), json.end());
                return true;
            }
            if (!path.ends_with(".spv"))
                return false;
            out = {1, 2, 3, 4};
            return true;
        });
    device.configure_shader_artifacts(resolver);
    termin::TcShaderCreateInfo info;
    info.uuid = "gpu-shader-reload";
    info.language = TC_SHADER_LANGUAGE_SLANG;
    info.artifact_policy = TC_SHADER_ARTIFACT_REQUIRED;
    info.sources.vertex = "vertex A";
    info.sources.fragment = "fragment A";
    auto owner = termin::TcShader::from_sources(info);
    REQUIRE(owner.is_valid());
    const auto old_handle = owner.handle;
    termin::Tgfx2ShaderView old;
    {
        auto source = owner.read();
        REQUIRE(termin::tc_shader_resolve_tgfx2(source.get(), &device, &old));
        REQUIRE(old.resolved_shader);
        CHECK_FALSE(tc_shader_has_resource_layout(source.get()));
        CHECK_FALSE(tc_shader_has_contract(source.get()));
        CHECK(tc_shader_has_contract(old.resolved_shader.get()));
        CHECK(tc_shader_find_resource_binding(old.resolved_shader.get(), "old_draw") != nullptr);
    }

    binding = "new_draw";
    REQUIRE(owner.set_sources("vertex B", "fragment B"));
    device.fail_fragment = true;
    {
        auto source = owner.read();
        termin::Tgfx2ShaderView failed;
        CHECK_FALSE(termin::tc_shader_resolve_tgfx2(source.get(), &device, &failed));
        CHECK_FALSE(failed.resolved_shader);
        CHECK_FALSE(tc_shader_has_resource_layout(source.get()));
    }
    REQUIRE_EQ(device.destroyed_shaders.size(), 1u);
    CHECK(device.destroyed_shaders[0] != old.vertex_shader);
    CHECK(device.destroyed_shaders[0] != old.fragment_shader);
    device.fail_fragment = false;
    REQUIRE(owner.set_sources("vertex C", "fragment C"));
    termin::Tgfx2ShaderView current;
    {
        auto source = owner.read();
        REQUIRE(termin::tc_shader_resolve_tgfx2(source.get(), &device, &current));
        CHECK(current.vertex_shader != old.vertex_shader);
        CHECK(current.fragment_shader != old.fragment_shader);
        CHECK(tc_shader_find_resource_binding(current.resolved_shader.get(), "new_draw") != nullptr);
        CHECK(tc_shader_find_resource_binding(current.resolved_shader.get(), "old_draw") == nullptr);
    }
    owner = {};
    REQUIRE_FALSE(tc_shader_is_valid(old_handle));
    auto replacement = termin::TcShader::from_sources(info);
    REQUIRE_EQ(replacement.handle.index, old_handle.index);
    REQUIRE(replacement.handle.generation != old_handle.generation);
    auto source = replacement.read();
    termin::Tgfx2ShaderView next;
    REQUIRE(termin::tc_shader_resolve_tgfx2(source.get(), &device, &next));
    CHECK(next.vertex_shader != old.vertex_shader);
    device.retirements.collect(device);
    CHECK_EQ(device.destroyed_shaders.size(), 1u);
    {
        termin::Tgfx2ShaderView again;
        REQUIRE(termin::tc_shader_resolve_tgfx2(old.source.get(), &device, &again));
        CHECK(again.vertex_shader == old.vertex_shader);
        CHECK(again.fragment_shader == old.fragment_shader);
        CHECK(again.resolved_shader == old.resolved_shader);
        CHECK(tc_shader_find_resource_binding(again.resolved_shader.get(), "old_draw") != nullptr);
    }
    auto layout = old.resolved_shader;
    const auto old_vs = old.vertex_shader;
    const auto old_fs = old.fragment_shader;
    std::thread([&] { old = {}; }).join();
    CHECK_EQ(device.destroyed_shaders.size(), 1u);
    device.retirements.collect(device);
    REQUIRE_EQ(device.destroyed_shaders.size(), 3u);
    CHECK(device.destroyed_shaders[1] == old_vs);
    CHECK(device.destroyed_shaders[2] == old_fs);
    CHECK(tc_shader_find_resource_binding(layout.get(), "old_draw") != nullptr);
    current = {};
    device.retirements.collect(device);
    CHECK_EQ(device.destroyed_shaders.size(), 5u);
    device.shader_cache.clear(device);
    CHECK_EQ(device.destroyed_shaders.size(), 7u);
}

TEST_CASE("Shader device cache rejects unpublished inputs and obsolete resolver work") {
    FakeRenderDevice device;
    termin::ShaderArtifactResolver resolver(
        "memory", {}, {}, false, false,
        [](std::string_view path, std::vector<uint8_t>& out) {
            if (!path.ends_with(".spv"))
                return false;
            out = {1, 2, 3, 4};
            return true;
        });
    device.configure_shader_artifacts(resolver);
    termin::TcShaderCreateInfo info;
    info.uuid = "gpu-shader-revision";
    info.language = TC_SHADER_LANGUAGE_SLANG;
    info.artifact_policy = TC_SHADER_ARTIFACT_REQUIRED;
    info.sources.vertex = "vertex";
    info.sources.fragment = "fragment";
    auto owner = termin::TcShader::from_sources(info);
    auto source = owner.read();
    REQUIRE(source);
    auto edit = owner.edit();
    REQUIRE(edit);
    tgfx::ShaderHandle vs, fs;
    CHECK_FALSE(termin::tc_shader_ensure_tgfx2(edit.get(), &device, &vs, &fs));
    CHECK_EQ(device.shader_count, 0u);
    termin::Tgfx2ShaderView inner;
    bool resolved = false;
    device.before_fragment = [&] {
        device.configure_shader_artifacts(resolver);
        resolved = termin::tc_shader_resolve_tgfx2(source.get(), &device, &inner);
    };
    termin::Tgfx2ShaderView obsolete;
    CHECK_FALSE(termin::tc_shader_resolve_tgfx2(source.get(), &device, &obsolete));
    CHECK_FALSE(obsolete.resolved_shader);
    REQUIRE(resolved);
    REQUIRE_EQ(device.destroyed_shaders.size(), 2u);
    for (const auto retired : device.destroyed_shaders) {
        CHECK(retired != inner.vertex_shader);
        CHECK(retired != inner.fragment_shader);
    }
    REQUIRE(termin::tc_shader_ensure_tgfx2(source.get(), &device, &vs, &fs));
    CHECK(vs == inner.vertex_shader);
    CHECK(fs == inner.fragment_shader);
    CHECK_EQ(device.shader_count, 4u);
    CHECK_FALSE(termin::tc_shader_ensure_tgfx2(inner.resolved_shader.get(), &device, &vs, &fs));
    device.shader_cache.clear(device);
}

TEST_CASE("Shader read-only resolver skips stale dev outputs and pairs fallback bytecode with its own sidecar") {
    termin::TcShaderCreateInfo info;
    info.uuid = "gpu-shader-artifact";
    info.language = TC_SHADER_LANGUAGE_SLANG;
    info.artifact_policy = TC_SHADER_ARTIFACT_REQUIRED;
    info.sources.fragment = "fragment";
    auto owner = termin::TcShader::from_sources(info);
    auto source = owner.read();
    REQUIRE(source);
    std::string stamp = "incomplete\n";
    termin::ShaderArtifactResolver resolver(
        "writable", {}, {}, false, false,
        [&](std::string_view path, std::vector<uint8_t>& out) {
            const bool primary = path.starts_with("writable");
            std::string text;
            if (path.ends_with(".artifact")) {
                if (!primary)
                    return false;
                text = stamp;
            } else if (path.ends_with(".layout.json")) {
                text = primary ? "incomplete layout" : R"({"resources":[]})";
            } else {
                text = primary ? "PARTIAL" : "INSTALLED";
            }
            out.assign(text.begin(), text.end());
            return true;
        }, {"installed"});
    for (int attempt = 0; attempt < 2; ++attempt) {
        std::unique_ptr<tc_shader, decltype(&tc_shader_free_clone)> copy(tc_shader_clone(source.get()),
                                                                         tc_shader_free_clone);
        REQUIRE(copy);
        std::vector<uint8_t> bytes;
        std::string layout;
        REQUIRE(termin::tgfx2_load_or_compile_shader_artifact_for_target(
            resolver, copy.get(), tgfx::ShaderArtifactTarget::Vulkan, tgfx::ShaderStage::Fragment, bytes, nullptr,
            &layout));
        CHECK(std::string(bytes.begin(), bytes.end()) == "INSTALLED");
        CHECK(layout == R"({"resources":[]})");
        CHECK(tc_shader_has_resource_layout(copy.get()));
        CHECK_FALSE(tc_shader_has_resource_layout(source.get()));
        stamp = std::string("source_hash=") + source->source_hash +
                "\nlanguage=slang\ntarget=vulkan\nstage=fragment\nentry=main\nshader_uuid=" + source->uuid +
                "\nshader_version=" + std::to_string(source->version + 1) + "\n";
    }
}
