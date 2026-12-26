#include "guard_main.h"
#include "runtime_package_fixture.hpp"

#include <bit>
#include <tgfx/tgfx_mesh_handle.hpp>

using namespace runtime_package_fixture;

namespace {
    constexpr char path[] = "meshes/rig.tmesh";
    constexpr char rig_uuid[] = "runtime-binary-rig";
    constexpr char header[] = R"({
        "uuid":"runtime-binary-rig","name":"Rig","draw_mode":"triangles",
        "vertex_count":4,"stride":44,"index_count":5,"use_shader_input_locations":true,
        "layout":[
            {"name":"position","components":3,"location":0,"type":"float32"},
            {"name":"joints","components":4,"location":5,"type":"float32"},
            {"name":"weights","components":4,"location":4,"type":"float32"}
        ],
        "submeshes":[
            {"first_index":0,"index_count":3,"material_slot":1,"name":"Body","draw_mode":"triangles"},
            {"first_index":3,"index_count":2,"material_slot":7,"name":"Edge","draw_mode":"lines","vertex_offset":-1}
        ]
    })";

    std::vector<uint8_t> binary_mesh(std::string metadata = header, bool morphs = false) {
        std::vector<uint8_t> bytes{'T', 'M', 'S', '1'};
        auto append = [&](uint32_t word) {
            for (int shift = 0; shift < 32; shift += 8)
                bytes.push_back(static_cast<uint8_t>(word >> shift));
        };
        // Force an unaligned vertex buffer.
        if (metadata.size() % 4 == 0)
            metadata += ' ';
        append(static_cast<uint32_t>(metadata.size()));
        bytes.insert(bytes.end(), metadata.begin(), metadata.end());
        for (float x : {0.f, 1.f, 2.f, 3.f}) {
            for (float value : {x, -0.5f, 0.f, 3.f, 5.f, 0.f, 0.f, 0.125f, 0.875f, 0.f, 0.f})
                append(std::bit_cast<uint32_t>(value));
        }
        for (uint32_t index : {0u, 1u, 2u, 3u, 4u})
            append(index);
        if (morphs) {
            append(std::bit_cast<uint32_t>(-0.25f));
            append(std::bit_cast<uint32_t>(0.75f));
            for (int i = 0; i < 2 * 2 * 4 * 3; ++i)
                append(std::bit_cast<uint32_t>(static_cast<float>(i)));
        }
        return bytes;
    }

    std::filesystem::path mesh_package() {
        const auto root = make_package_root();
        write_text(root / "manifest.json", with_entity_classification(R"({
  "version": 4,
  "world_controller": null,
  "entry_scene": "Main.scene",
  "scenes": [{"identity":"Main.scene","path":"scene.json"}],
  "resources": [{"type":"mesh","uuid":"runtime-binary-rig","name":"Rig","path":"meshes/rig.tmesh"}]
})"));
        write_text(root / "scene.json", R"({"uuid":"rig-scene","entities":[]})");
        return root;
    }
} // namespace

TEST_CASE("RuntimePackageLoader reads TMS1 sections and skin attributes eagerly and on demand") {
    const auto root = mesh_package();
    write_binary(root / path, binary_mesh());
    for (bool lazy : {false, true}) {
        auto reader = std::make_shared<CountingReader>(root);
        auto package = lazy ? open_on_demand(reader) : termin::runtime::RuntimePackageLoader{}.load(reader);
        REQUIRE(package.ok);
        const auto handle = tc_mesh_find(rig_uuid);
        REQUIRE(tc_mesh_is_valid(handle));
        CHECK_EQ(reader->count(path), lazy ? 0u : 1u);
        CHECK_EQ(tc_mesh_is_loaded(handle), !lazy);
        REQUIRE(tc_mesh_ensure_loaded(handle));
        CHECK_EQ(reader->count(path), 1u);
        const auto mesh = termin::TcMeshRead::read_loaded(handle);
        REQUIRE(mesh);
        REQUIRE(mesh->vertex_count == 4 && mesh->layout.stride == 44);
        CHECK_EQ(mesh->layout.use_shader_input_locations, 1);
        CHECK_EQ(mesh->layout.attribs[1].location, 5);
        CHECK_EQ(mesh->layout.attribs[2].offset, 28u);
        const auto* vertex = static_cast<const float*>(mesh->vertices) + 33;
        CHECK_EQ(vertex[0], 3.f);
        CHECK_EQ(vertex[4], 5.f);
        CHECK_EQ(vertex[8], 0.875f);
        REQUIRE(mesh->index_count == 5);
        CHECK_EQ(mesh->indices[4], 4u);
        REQUIRE(mesh->submesh_count == 2);
        const auto& edge = mesh->submeshes[1];
        CHECK_EQ(std::string(edge.name), "Edge");
        CHECK_EQ(edge.vertex_offset, -1);
        CHECK_EQ(edge.material_slot, 7u);
        CHECK_EQ(edge.draw_mode, TC_DRAW_LINES);
        package.destroy();
    }
}

TEST_CASE("RuntimePackageLoader restores target-major morph arrays on a skinned mesh") {
    const auto root = mesh_package();
    const auto meta = replace_once(header, R"("index_count":5)", R"("index_count":5,"morph_target_count":2)");
    write_binary(root / path, binary_mesh(meta, true));
    auto package = open_on_demand(std::make_shared<CountingReader>(root));
    REQUIRE(package.ok);
    auto mesh = termin::TcMeshRead::read_loaded(tc_mesh_find(rig_uuid));
    REQUIRE(mesh);
    REQUIRE(mesh->morph_target_count == 2);
    CHECK_EQ(mesh->morph_weights[0], -0.25f);
    CHECK_EQ(mesh->morph_weights[1], 0.75f);
    CHECK_EQ(mesh->morph_positions[4].y, 13.f);
    CHECK_EQ(mesh->morph_normals[7].z, 47.f);
    package.destroy();
}

TEST_CASE("RuntimePackageLoader rejects damaged binary meshes before publication") {
    const auto root = mesh_package();
    auto reject = [&](std::vector<uint8_t> bytes, const char* reason) {
        write_binary(root / path, bytes);
        auto result = termin::runtime::load_runtime_package(root.string());
        CHECK_FALSE(result.ok);
        CHECK(result.message.find(reason) != std::string::npos);
        CHECK_FALSE(tc_mesh_contains(rig_uuid));
    };
    reject({'T', 'M', 'S', '2', 0, 0, 0, 0}, "version");
    reject({'T', 'M', 'S', '1', 255, 255, 255, 255}, "metadata size");
    reject(binary_mesh(replace_once(header, rig_uuid, "other")), "uuid mismatch");
    reject(binary_mesh(replace_once(header, "float32", "float64")), "unsupported vertex layout");
    reject(binary_mesh(replace_once(header, "triangles", "points")), "draw mode");
    reject(binary_mesh(replace_once(header, "44", "48")), "payload size");
    reject(binary_mesh(replace_once(header, R"("index_count":5)", R"("index_count":5,"morph_target_count":1)")),
           "payload size");
    reject(binary_mesh(replace_once(header, R"("vertex_count":4)", R"("vertex_count":4294967295)")), "payload size");
    reject(binary_mesh(replace_once(header, R"("first_index":3)", R"("first_index":4)")), "submesh range");
    auto bytes = binary_mesh();
    bytes.push_back(0);
    reject(bytes, "payload size");
    bytes.resize(bytes.size() - 2);
    reject(bytes, "payload size");
    bytes = binary_mesh();
    bytes.back() = 1;
    reject(bytes, "out-of-range vertex index");

    auto reader = std::make_shared<CountingReader>(root);
    auto package = open_on_demand(reader);
    REQUIRE(package.ok);
    const auto handle = tc_mesh_find(rig_uuid);
    REQUIRE(tc_mesh_is_valid(handle));
    CHECK_FALSE(tc_mesh_ensure_loaded(handle));
    CHECK_FALSE(tc_mesh_is_loaded(handle));
    package.destroy();
}
