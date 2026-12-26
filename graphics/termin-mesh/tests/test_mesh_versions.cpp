#include "guard_main.h"
#include <atomic>
#include <barrier>
#include <climits>
#include <cmath>
#include <optional>
#include <tgfx/resources/tc_primitive_mesh.h>
#include <tgfx/tgfx_mesh_handle.hpp>
#include <thread>

namespace {
    using termin::TcMesh;
    using termin::TcMeshRead;

    bool publish(tc_mesh_handle h, uint32_t version, float x) {
        const auto layout = tc_vertex_layout_pos();
        tc_mesh_data_builder builder{};
        if (!tc_mesh_data_builder_allocate(&builder, 3, &layout, 3, 0))
            return false;
        const float vertices[] = {x, 0, 0, x + 1, 0, 0, x, 1, 0};
        std::memcpy(builder.vertices, vertices, sizeof(vertices));
        builder.indices[1] = 1;
        builder.indices[2] = 2;
        bool ok = tc_mesh_data_builder_commit(h, version, &builder, "ship");
        tc_mesh_data_builder_discard(&builder);
        return ok;
    }

    bool matches(const TcMeshRead& read, uint32_t version, float x) {
        tc_aabb bounds{};
        return read && read->header.version == version && read->vertex_count == 3 && read->index_count == 3 &&
               read->submesh_count == 1 && read->submeshes[0].index_count == 3 && read->indices[2] == 2 &&
               static_cast<const float*>(read->vertices)[0] == x &&
               tc_mesh_get_submesh_bounds(read.get(), 0, &bounds) && bounds.min_point.x == x &&
               bounds.max_point.x == x + 1;
    }
} // namespace

TEST_CASE("record acquisition, adoption, aliases and version ownership are independent") {
    tc_mesh_init();
    const auto h = tc_mesh_declare("ship", "ship");
    tc_mesh_info info{};
    auto owner = TcMesh::adopt(h);
    REQUIRE(tc_mesh_get_info(h, &info));
    CHECK(info.ref_count == 1);
    REQUIRE(tc_mesh_register_uuid_alias("old-ship", h));
    {
        auto alias = TcMesh::adopt(tc_mesh_declare("old-ship", "historical"));
        auto second = TcMesh(tc_mesh_find("old-ship"));
        auto third = second;
        auto moved = std::move(third);
        CHECK(!third.is_valid());
        CHECK(tc_mesh_get_info(h, &info));
        CHECK(info.ref_count == 4);
        CHECK(std::string(info.name) == "ship");
        CHECK(!tc_mesh_destroy(h));
    }
    REQUIRE(tc_mesh_get_info(h, &info));
    CHECK(info.ref_count == 1);
    REQUIRE(publish(h, 0, 10));
    auto old = owner.read();
    REQUIRE(publish(h, 1, 20));
    CHECK(!publish(h, 1, 30));
    CHECK(matches(owner.read(), 2, 20));
    REQUIRE(tc_mesh_unpublish(h));
    CHECK(!tc_mesh_contains("old-ship"));
    CHECK(!tc_mesh_register_uuid_alias("late", h));
    CHECK(!publish(h, 2, 40));
    CHECK(matches(owner.read(), 2, 20));
    auto replacement = TcMesh::get_or_create("ship");
    REQUIRE(tc_mesh_register_uuid_alias("old-ship", replacement.handle));
    owner = {};
    CHECK(!TcMesh(h).is_valid());
    CHECK(tc_mesh_handle_eq(tc_mesh_find("old-ship"), replacement.handle));
    auto reused = TcMesh::adopt(tc_mesh_create("reused"));
    CHECK(reused.handle.index == h.index);
    CHECK(reused.handle.generation != h.generation);
    REQUIRE(publish(reused.handle, 0, 100));
    CHECK(matches(reused.read(), 1, 100));
    CHECK(matches(old, 1, 10));
    reused = {};
    replacement = {};
    CHECK(tc_mesh_count() == 0);
    tc_mesh_shutdown();
    tc_mesh_init();
    CHECK(matches(old, 1, 10));
    CHECK(!tc_mesh_is_valid(h));
    old = {};
    tc_mesh_shutdown();
}

TEST_CASE("mesh batch retains every builder on rejection and transfers all buffers together") {
    tc_mesh_init();
    auto body = TcMesh::get_or_create("batch-body");
    auto tail = TcMesh::get_or_create("batch-tail");
    REQUIRE(publish(body.handle, 0, 1));
    REQUIRE(publish(tail.handle, 0, 2));
    auto held = body.read();
    const auto layout = tc_vertex_layout_pos();
    const float vertices[] = {7, 0, 0, 8, 0, 0, 7, 1, 0};
    const uint32_t indices[] = {0, 1, 2};
    termin::TcMeshCreateInfo info;
    info.data = {vertices, 3, indices, 3, &layout};
    auto a = termin::TcMeshDraft::from_interleaved(info);
    auto b = termin::TcMeshDraft::from_interleaved(info);
    tc_mesh_publication items[] = {{body.handle, 1, &a.data, "new-body"}, {tail.handle, 1, &b.data, "new-tail"}};
    const auto first = a.data.vertices;
    const auto second = b.data.vertices;
    REQUIRE(first && second);
    items[1].builder = &a.data;
    REQUIRE_FALSE(tc_mesh_data_builder_commit_batch(items, 2));
    CHECK(a.data.vertices == first);
    items[1].builder = &b.data;
    REQUIRE(publish(tail.handle, 1, 3));
    CHECK_FALSE(tc_mesh_data_builder_commit_batch(items, 2));
    CHECK(matches(body.read(), 1, 1));
    CHECK(matches(tail.read(), 2, 3));
    CHECK(a.data.vertices == first && b.data.vertices == second);
    items[1].expected_version = 2;
    REQUIRE(tc_mesh_data_builder_commit_batch(items, 2));
    CHECK(!a.data.vertices && !b.data.vertices);
    const auto new_body = body.read();
    const auto new_tail = tail.read();
    REQUIRE(new_body && new_tail);
    CHECK(new_body->vertices == first && new_tail->vertices == second);
    CHECK(matches(new_body, 2, 7));
    CHECK(matches(new_tail, 3, 7));
    CHECK(matches(held, 1, 1));
}

TEST_CASE("morph storage follows immutable mesh buffers through rejection, metadata edits and replacement") {
    tc_mesh_init();
    auto face = TcMesh::get_or_create("morph-face");
    const auto layout = tc_vertex_layout_pos_normal();
    termin::TcMeshDraft draft;
    auto& b = draft.data;
    REQUIRE(tc_mesh_data_builder_allocate(&b, 3, &layout, 3, 0));
    REQUIRE_FALSE(tc_mesh_data_builder_allocate_morphs(&b, SIZE_MAX));
    REQUIRE(tc_mesh_data_builder_allocate_morphs(&b, 2));
    CHECK_FALSE(tc_mesh_data_builder_allocate_morphs(&b, 1));
    CHECK(b.morph_positions[0].x == 0 && b.morph_normals[5].z == 0 && b.morph_weights[1] == 0);
    b.morph_target_count = 1;
    CHECK_FALSE(tc_mesh_data_builder_commit(face.handle, 0, &b, nullptr));
    b.morph_target_count = 2;
    b.vertex_count = 2;
    CHECK_FALSE(tc_mesh_data_builder_commit(face.handle, 0, &b, nullptr));
    b.vertex_count = 3;
    b.morph_normals[5].z = NAN;
    CHECK_FALSE(tc_mesh_data_builder_commit(face.handle, 0, &b, nullptr));
    b.morph_normals[5].z = -0.5f;
    b.morph_positions[1].x = 0.125f;
    b.morph_weights[1] = INFINITY;
    CHECK_FALSE(tc_mesh_data_builder_commit(face.handle, 0, &b, nullptr));
    b.morph_weights[1] = 0.75f;
    auto* positions = b.morph_positions;
    REQUIRE(tc_mesh_data_builder_commit(face.handle, 0, &b, nullptr));
    CHECK(!b.morph_positions && !b.morph_normals && !b.morph_weights);
    tc_mesh_info info{};
    REQUIRE(tc_mesh_get_info(face.handle, &info));
    CHECK(info.memory_bytes == 3 * layout.stride + 3 * sizeof(uint32_t) + sizeof(tc_submesh) +
                               12 * sizeof(tc_vec3f) + 2 * sizeof(float));
    REQUIRE(tc_mesh_set_draw_mode(face.handle, TC_DRAW_LINES));
    auto held = face.read();
    REQUIRE(held && held->morph_target_count == 2);
    CHECK(held->morph_positions == positions);
    auto copy = TcMesh::get_or_create("morph-face-copy");
    REQUIRE(tc_mesh_replace_content(copy.handle, 0, held.get()));
    REQUIRE(publish(face.handle, 2, 1));
    auto replacement = face.read();
    REQUIRE(replacement && replacement->morph_target_count == 0 && !replacement->morph_positions);
    CHECK(held->morph_positions[1].x == 0.125f);
    auto copied = copy.read();
    REQUIRE(copied && copied->morph_target_count == 2);
    CHECK(copied->morph_positions != positions);
    held = {};
    CHECK(copied->morph_positions[1].x == 0.125f);
    CHECK(copied->morph_normals[5].z == -0.5f);
    CHECK(copied->morph_weights[1] == 0.75f);
}

TEST_CASE("mesh restart distinguishes stale owner release from a stale read") {
    auto old = TcMesh::get_or_create("restart");
    const auto stale = old.handle;
    REQUIRE(publish(stale, 0, 10));
    std::optional<TcMesh> discarded(old);
    tc_mesh_shutdown();

    auto current = TcMesh::get_or_create("restart");
    const auto h = current.handle;
    REQUIRE(h.index == stale.index && h.generation != stale.generation);
    REQUIRE(publish(h, 0, 20));
    tc_mesh_info info{};
    static int errors;
    static int stale_reads;
    errors = stale_reads = 0;
    tc_log_set_callback([](tc_log_level level, const char* message) {
        if (level != TC_LOG_ERROR)
            return;
        ++errors;
        if (std::strstr(message, "stale resource handle dereference: type=tc_mesh "))
            ++stale_reads;
    });
    CHECK(!old.is_valid());
    discarded.reset();
    CHECK(errors == 0);
    CHECK(tc_mesh_get_info(h, &info) && info.ref_count == 1);
    old = current;
    CHECK(errors == 0);
    CHECK(tc_mesh_get_info(h, &info) && info.ref_count == 2);
    old = {};
    CHECK(tc_mesh_get_info(h, &info) && info.ref_count == 1);
    CHECK(!TcMeshRead::read(stale));
    tc_log_set_callback(nullptr);
    CHECK(errors == 1 && stale_reads == 1);
    CHECK(matches(current.read(), 1, 20));
    current = {};
    CHECK(!tc_mesh_is_valid(h));
    CHECK(tc_mesh_count() == 0);
    tc_mesh_shutdown();
}

TEST_CASE("two cold bounds readers race publication, pool growth and last owner release") {
    tc_mesh_init();
    auto owner = TcMesh::get_or_create("race");
    const auto h = owner.handle;
    REQUIRE(publish(h, 0, 1));
    std::barrier phase(3);
    std::atomic<int> errors{0};
    constexpr uint32_t rounds = 128;
    auto read = [&] {
        for (uint32_t i = 1; i <= rounds; ++i) {
            auto held = TcMeshRead::read(h);
            phase.arrive_and_wait();
            if (!matches(held, i, float(i)))
                ++errors;
            phase.arrive_and_wait();
            auto copy = held;
            held = {};
            if (!matches(copy, i, float(i)))
                ++errors;
            if (i == rounds && tc_mesh_is_valid(h))
                ++errors;
        }
    };
    std::thread a(read), b(read);
    std::vector<TcMesh> others;
    for (uint32_t i = 1; i <= rounds; ++i) {
        phase.arrive_and_wait();
        if (i == 1) {
            for (int j = 0; j < 256; ++j)
                others.emplace_back(TcMesh::adopt(tc_mesh_create(nullptr)));
        }
        if (i == rounds) {
            CHECK(tc_mesh_unpublish(h));
            owner = {};
        } else {
            CHECK(publish(h, i, float(i + 1)));
        }
        phase.arrive_and_wait();
    }
    a.join();
    b.join();
    CHECK(errors.load() == 0);
    others.clear();
    CHECK(tc_mesh_count() == 0);
    tc_mesh_shutdown();
}

TEST_CASE("two builders prepared from the same version cannot overwrite each other") {
    tc_mesh_init();
    const auto h = tc_mesh_declare("writers", "writers");
    REQUIRE(publish(h, 0, 0));
    const auto old = TcMeshRead::read(h);
    std::barrier ready(2);
    bool successes[2]{};
    auto writer = [&](int id) {
        const auto expected = tc_mesh_version(h);
        ready.arrive_and_wait();
        successes[id] = publish(h, expected, float(id + 1));
    };
    std::thread a(writer, 0), b(writer, 1);
    a.join();
    b.join();
    CHECK(successes[0] != successes[1]);
    CHECK(matches(old, 1, 0));
    CHECK(matches(TcMeshRead::read(h), 2, successes[0] ? 1 : 2));
    CHECK(tc_mesh_release(h));
    tc_mesh_shutdown();
}

TEST_CASE("readers of distinct draw modes share cold bounds while the next range is published") {
    tc_mesh_init();
    auto owner = TcMesh::adopt(tc_mesh_create("shared bounds"));
    const auto h = owner.handle;
    const auto layout = tc_vertex_layout_pos();
    const float vertices[] = {0, 0, 0, 1, 0, 0, 2, 0, 0, 20, 0, 0, 21, 0, 0, 22, 0, 0};
    const uint32_t indices[] = {0, 1, 2, 2, 1, 0, 3, 4, 5, 5, 4, 3};
    REQUIRE(tc_mesh_set_data(h, vertices, 6, &layout, indices, 12, "shared bounds"));
    const auto original = owner.read();
    REQUIRE(original);
    auto mode = [](uint32_t i) { return i % 2 ? TC_DRAW_LINES : TC_DRAW_TRIANGLES; };
    auto publish_range = [&](uint32_t i) {
        const tc_submesh section{6 * (i % 2), 6, 0, i, static_cast<uint8_t>(mode(i)), "part"};
        return tc_mesh_set_submeshes(h, &section, 1);
    };
    REQUIRE(publish_range(0));
    auto matches_range = [&](const TcMeshRead& read, uint32_t i, bool after_mode_change) {
        const auto expected_mode = mode(i + after_mode_change);
        const int x = i % 2 ? 20 : 0;
        tc_aabb bounds{};
        return read && read->header.version == 2 + 2 * i + after_mode_change &&
               read->vertices == original->vertices && read->indices == original->indices &&
               tc_mesh_buffer_version(read.get()) == tc_mesh_buffer_version(original.get()) &&
               read->draw_mode == expected_mode && read->submesh_count == 1 &&
               read->submeshes[0].draw_mode == expected_mode && read->submeshes[0].material_slot == i &&
               tc_mesh_get_submesh_bounds(read.get(), 0, &bounds) && bounds.min_point.x == x &&
               bounds.max_point.x == x + 2;
    };
    std::barrier phase(3);
    std::atomic<int> errors{0};
    constexpr uint32_t rounds = 128;
    auto reader = [&](bool use_new_mode) {
        for (uint32_t i = 0; i < rounds; ++i) {
            const auto before = TcMeshRead::read(h);
            phase.arrive_and_wait();
            phase.arrive_and_wait();
            const auto after = TcMeshRead::read(h);
            if (!before || !after || before->_cache != after->_cache)
                ++errors;
            // Both versions are pinned before the writer can replace their shared cold cache.
            phase.arrive_and_wait();
            if (!matches_range(use_new_mode ? after : before, i, use_new_mode))
                ++errors;
            phase.arrive_and_wait();
            if (!matches_range(before, i, false) || !matches_range(after, i, true))
                ++errors;
        }
    };
    std::thread a(reader, false), b(reader, true);
    for (uint32_t i = 0; i < rounds; ++i) {
        phase.arrive_and_wait();
        CHECK(owner.set_draw_mode(mode(i + 1)));
        phase.arrive_and_wait();
        phase.arrive_and_wait();
        CHECK(publish_range(i + 1));
        phase.arrive_and_wait();
    }
    a.join();
    b.join();
    CHECK(errors.load() == 0);
    CHECK(matches_range(owner.read(), rounds, false));
    owner = {};
    tc_mesh_shutdown();
}

TEST_CASE("draw mode and material slot edits retain the original large buffers without republishing equal values") {
    tc_mesh_init();
    auto owner = TcMesh::adopt(tc_mesh_create("large"));
    const auto h = owner.handle;
    constexpr uint32_t vertex_count = 100000;
    constexpr uint32_t index_count = 300000;
    const auto layout = tc_vertex_layout_pos();
    termin::TcMeshDraft draft;
    REQUIRE(tc_mesh_data_builder_allocate(&draft.data, vertex_count, &layout, index_count, 0));
    auto* positions = static_cast<float*>(draft.data.vertices);
    for (uint32_t i = 0; i < vertex_count; ++i)
        positions[3 * i] = float(i);
    for (uint32_t i = 0; i < index_count; ++i)
        draft.data.indices[i] = i % vertex_count;
    REQUIRE(tc_mesh_data_builder_commit(h, 0, &draft.data, "large"));
    auto triangles = owner.read();
    REQUIRE(triangles && triangles->submesh_count == 1);
    tc_aabb bounds{};
    REQUIRE(tc_mesh_get_submesh_bounds(triangles.get(), 0, &bounds));
    REQUIRE(owner.set_draw_mode(TC_DRAW_LINES));
    auto lines = owner.read();
    REQUIRE(lines && lines->submesh_count == 1);
    REQUIRE(owner.set_draw_mode(TC_DRAW_LINES));
    auto same_lines = owner.read();
    CHECK(same_lines.get() == lines.get());

    tc_submesh section = lines->submeshes[0];
    section.material_slot = 7;
    REQUIRE(tc_mesh_set_submeshes(h, &section, 1));
    auto edited = owner.read();
    REQUIRE(edited && edited->submesh_count == 1);
    REQUIRE(tc_mesh_set_submeshes(h, edited->submeshes, edited->submesh_count));
    // Neither padding nor the bytes after a name's terminator are part of the section.
    tc_submesh equal;
    std::memset(&equal, 0x5a, sizeof(equal));
    equal.first_index = 0;
    equal.index_count = index_count;
    equal.vertex_offset = 0;
    equal.material_slot = 7;
    equal.draw_mode = TC_DRAW_LINES;
    std::memcpy(equal.name, "large", sizeof("large"));
    REQUIRE(tc_mesh_set_submeshes(h, &equal, 1));
    equal.name[0] = '\0'; // The default name is the mesh label.
    REQUIRE(tc_mesh_set_submeshes(h, &equal, 1));
    auto same_section = owner.read();
    CHECK(same_section.get() == edited.get());
    CHECK(triangles->header.version == 1 && lines->header.version == 2 && edited->header.version == 3);
    CHECK(triangles->draw_mode == TC_DRAW_TRIANGLES && triangles->submeshes[0].draw_mode == TC_DRAW_TRIANGLES);
    CHECK(lines->draw_mode == TC_DRAW_LINES && lines->submeshes[0].draw_mode == TC_DRAW_LINES);
    CHECK(lines->submeshes[0].material_slot == 0 && edited->submeshes[0].material_slot == 7);
    for (const auto* mesh : {triangles.get(), lines.get(), edited.get()}) {
        CHECK(mesh->vertices == triangles->vertices && mesh->indices == triangles->indices);
        CHECK(mesh->_cache == triangles->_cache);
        CHECK(tc_mesh_buffer_version(mesh) == 1);
    }

    REQUIRE(publish(h, 3, 42));
    const auto replacement = owner.read();
    REQUIRE(matches(replacement, 4, 42));
    CHECK(tc_mesh_buffer_version(replacement.get()) != tc_mesh_buffer_version(edited.get()));
    triangles = {};
    lines = {};
    same_lines = {};
    same_section = {};
    owner = {};
    tc_mesh_shutdown();
    // The last metadata publication must be sufficient to retain the bytes.
    CHECK(edited->indices[index_count - 1] == vertex_count - 1);
    CHECK(static_cast<const float*>(edited->vertices)[3 * (vertex_count - 1)] == vertex_count - 1);
    REQUIRE(tc_mesh_get_submesh_bounds(edited.get(), 0, &bounds));
    CHECK(bounds.min_point.x == 0 && bounds.max_point.x == vertex_count - 1);
}

TEST_CASE("section edits keep independent bounds and preserve per-section draw modes") {
    tc_mesh_init();
    auto owner = TcMesh::adopt(tc_mesh_create("parts"));
    const auto h = owner.handle;
    const auto layout = tc_vertex_layout_pos();
    const float vertices[] = {0, 0, 0, 1, 0, 0, 2, 0, 0, 20, 0, 0, 21, 0, 0, 22, 0, 0};
    const uint32_t indices[] = {0, 1, 2, 3, 4, 5};
    REQUIRE(tc_mesh_set_data(h, vertices, 6, &layout, indices, 6, "parts"));
    const auto full = owner.read();
    tc_aabb bounds{};
    REQUIRE(tc_mesh_get_submesh_bounds(full.get(), 0, &bounds));
    CHECK(bounds.min_point.x == 0 && bounds.max_point.x == 22);
    tc_submesh sections[] = {{0, 3, 0, 1, TC_DRAW_TRIANGLES, "left"}, {3, 3, 0, 2, TC_DRAW_LINES, "right"}};
    REQUIRE(tc_mesh_set_submeshes(h, sections, 2));
    const auto split = owner.read();
    REQUIRE(split && split->submesh_count == 2);
    CHECK(split->_cache != full->_cache);
    REQUIRE(tc_mesh_get_submesh_bounds(split.get(), 0, &bounds));
    CHECK(bounds.min_point.x == 0 && bounds.max_point.x == 2);
    REQUIRE(owner.set_draw_mode(TC_DRAW_LINES));
    const auto mixed = owner.read();
    REQUIRE(mixed && mixed->submesh_count == 2);
    CHECK(mixed->_cache == split->_cache);
    CHECK(mixed->draw_mode == TC_DRAW_LINES && split->draw_mode == TC_DRAW_TRIANGLES);
    CHECK(mixed->submeshes[0].draw_mode == TC_DRAW_TRIANGLES && mixed->submeshes[1].draw_mode == TC_DRAW_LINES);
    REQUIRE(tc_mesh_set_submeshes(h, mixed->submeshes, 2));
    CHECK(owner.version() == mixed->header.version);
    sections[1].first_index = UINT32_MAX;
    CHECK(!tc_mesh_set_submeshes(h, sections, 2));
    CHECK(!tc_mesh_set_submeshes(h, nullptr, 1));
    CHECK(owner.version() == mixed->header.version);

    REQUIRE(tc_mesh_set_submeshes(h, mixed->submeshes + 1, 1));
    const auto right = owner.read();
    REQUIRE(right && right->submesh_count == 1);
    REQUIRE(tc_mesh_get_submesh_bounds(right.get(), 0, &bounds));
    CHECK(bounds.min_point.x == 20 && bounds.max_point.x == 22);
    auto shifted = right->submeshes[0];
    shifted.vertex_offset = -3;
    REQUIRE(tc_mesh_set_submeshes(h, &shifted, 1));
    const auto left = owner.read();
    REQUIRE(tc_mesh_get_submesh_bounds(left.get(), 0, &bounds));
    CHECK(left->_cache != right->_cache);
    CHECK(bounds.min_point.x == 0 && bounds.max_point.x == 2);
    REQUIRE(tc_mesh_set_submeshes(h, nullptr, 0));
    const auto reset = owner.read();
    REQUIRE(reset && reset->submesh_count == 1);
    CHECK(reset->submeshes[0].draw_mode == TC_DRAW_LINES && reset->submeshes[0].index_count == 6);
    REQUIRE(tc_mesh_set_submeshes(h, nullptr, 0));
    CHECK(owner.version() == reset->header.version);
    owner = {};
    CHECK(!tc_mesh_is_valid(h));
    for (const auto* mesh : {split.get(), mixed.get(), right.get(), left.get(), reset.get()}) {
        CHECK(mesh->vertices == full->vertices && mesh->indices == full->indices);
        CHECK(tc_mesh_buffer_version(mesh) == tc_mesh_buffer_version(full.get()));
    }
    REQUIRE(tc_mesh_get_submesh_bounds(right.get(), 0, &bounds));
    CHECK(bounds.min_point.x == 20 && bounds.max_point.x == 22);
    REQUIRE(tc_mesh_get_submesh_bounds(reset.get(), 0, &bounds));
    CHECK(bounds.min_point.x == 0 && bounds.max_point.x == 22);
    tc_mesh_shutdown();
}

TEST_CASE("a version disposer can recursively release a different mesh") {
    tc_mesh_init();
    struct State {
        tc_mesh_handle other;
        unsigned calls = 0;
    } state{tc_mesh_create("other")};
    const auto first = tc_mesh_create("first");
    REQUIRE(publish(first, 0, 0));
    REQUIRE(publish(state.other, 0, 1));
    auto hook = +[](tc_mesh_handle handle, uint32_t, void* context) {
        auto& current = *static_cast<State*>(context);
        ++current.calls;
        if (!tc_handle_eq(current.other, handle))
            tc_mesh_release(current.other);
    };
    REQUIRE(tc_mesh_registry_add_destroy_hook(hook, &state));
    CHECK(tc_mesh_release(first));
    tc_mesh_registry_remove_destroy_hook(hook, &state);
    CHECK(state.calls == 2);
    CHECK(tc_mesh_count() == 0);
    tc_mesh_shutdown();
}

TEST_CASE("identical buffers with different interpretation have distinct generated identities") {
    tc_mesh_init();
    {
        const float vertices[9]{};
        const uint32_t indices[] = {0, 1, 2};
        auto layout = tc_vertex_layout_pos();
        termin::TcMeshCreateInfo info;
        info.data = {vertices, 3, indices, 3, &layout};
        auto first = TcMesh::from_interleaved(info);
        auto identical = TcMesh::from_interleaved(info);
        CHECK(tc_handle_eq(first.handle, identical.handle));
        info.draw_mode = TC_DRAW_LINES;
        auto lines = TcMesh::from_interleaved(info);
        CHECK(lines.draw_mode() == TC_DRAW_LINES);
        CHECK(first.draw_mode() == TC_DRAW_TRIANGLES);
        info.draw_mode = TC_DRAW_TRIANGLES;
        layout.attribs[0].location = 1;
        auto other_layout = TcMesh::from_interleaved(info);
        CHECK(!tc_handle_eq(first.handle, other_layout.handle));
        tc_submesh section{};
        section.material_slot = 3;
        section.index_count = 3;
        info.submeshes = &section;
        info.submesh_count = 1;
        auto sections = TcMesh::from_interleaved(info);
        auto read = sections.read();
        REQUIRE(read);
        CHECK(read->submeshes[0].material_slot == 3);
        CHECK(tc_mesh_count() == 4);
    }
    CHECK(tc_mesh_count() == 0);
    tc_mesh_shutdown();
}

TEST_CASE("a queued frame miss owns one mesh, publishes the original buffers and survives stop without a frame") {
    struct Queue {
        int submitted = 0, prepared = 0, released = 0;
        tc_resource_load_job* job = nullptr;
        const void* vertices = nullptr;
    } queue;
    auto prepare = [](const tc_resource_load_context* context, tc_mesh_data_builder* builder, void* user) {
        auto& q = *static_cast<Queue*>(user);
        ++q.prepared;
        auto layout = tc_vertex_layout_pos();
        if (context->expected_version || std::strcmp(context->uuid, "queued") ||
            !tc_mesh_data_builder_allocate(builder, 3, &layout, 3, 0))
            return false;
        q.vertices = builder->vertices;
        builder->indices[1] = 1;
        builder->indices[2] = 2;
        return true;
    };
    auto submit = [](tc_resource_load_job* job, void* user) {
        auto& q = *static_cast<Queue*>(user);
        ++q.submitted;
        q.job = job;
        return true;
    };
    auto release = [](void* user) { ++static_cast<Queue*>(user)->released; };
    REQUIRE(tc_mesh_register_loader({prepare, submit, release, &queue}));
    auto h = tc_mesh_declare("queued", "From catalog");
    tc_resource_load_ticket *first = nullptr, *second = nullptr;
    CHECK(tc_mesh_enqueue_load(h, &first) == TC_LOAD_PENDING);
    CHECK(tc_mesh_request_load(h, TC_LOAD_ENSURE, nullptr, &second) == TC_LOAD_PENDING);
    CHECK(!TcMeshRead::for_frame(h));
    CHECK(queue.submitted == 1 && queue.prepared == 0);
    REQUIRE(queue.job);
    tc_resource_load_run(queue.job);
    CHECK(tc_resource_load_poll(first) == TC_LOAD_LOADED);
    CHECK(tc_resource_load_poll(second) == TC_LOAD_LOADED);
    tc_resource_load_release(first);
    tc_resource_load_release(second);
    auto geometry = TcMeshRead::for_frame(h);
    REQUIRE(geometry);
    CHECK(geometry->vertices == queue.vertices);
    CHECK(std::strcmp(geometry->header.name, "From catalog") == 0);
    auto retained = TcMeshRead::retain(geometry.get());
    CHECK(tc_mesh_release(h));
    CHECK(!tc_mesh_is_valid(h));
    CHECK(retained && retained->vertices == queue.vertices);

    auto next = tc_mesh_declare("queued", "Next");
    CHECK(next.index == h.index && next.generation != h.generation);
    REQUIRE(tc_mesh_enqueue_load(next, &first) == TC_LOAD_PENDING);
    tc_resource_load_stop();
    CHECK(tc_resource_load_wait(first) == TC_LOAD_CANCELLED);
    CHECK(queue.released == 0);
    tc_resource_load_run(queue.job);
    CHECK(queue.released == 1 && queue.prepared == 1 && queue.submitted == 2);
    CHECK(!tc_mesh_is_loaded(next));
    tc_resource_load_release(first);
    CHECK(tc_mesh_release(next));
    CHECK(tc_resource_load_start());
    tc_mesh_shutdown();
}

TEST_CASE("loader disposal cannot rebootstrap a mesh store before its generation epoch advances") {
    auto old = tc_mesh_declare("bootstrap", "Before");
    auto during = old;
    auto prepare = [](const tc_resource_load_context*, tc_mesh_data_builder*, void*) { return false; };
    auto release = [](void* user) {
        *static_cast<tc_mesh_handle*>(user) = tc_mesh_declare("bootstrap", "During");
    };
    REQUIRE(tc_mesh_register_loader({prepare, nullptr, release, &during}));
    tc_mesh_shutdown();
    CHECK(tc_mesh_handle_is_invalid(during));
    auto next = tc_mesh_declare("bootstrap", "After");
    CHECK(tc_mesh_is_valid(next));
    CHECK(!tc_mesh_is_valid(old));
    CHECK(next.index == old.index && next.generation != old.generation);
    CHECK(tc_mesh_release(next));
    tc_mesh_shutdown();
}

TEST_CASE("primitive factories transfer one independent mesh with complete geometry") {
    tc_mesh_init();
    const auto layout = tc_vertex_layout_pos_normal_uv_tangent();
    const auto verify = [&](tc_mesh_handle h, size_t vertices, size_t indices, tc_vec3f extent) {
        auto owner = TcMesh::adopt(h);
        tc_mesh_info info{};
        REQUIRE(tc_mesh_get_info(h, &info));
        CHECK(info.ref_count == 1);
        CHECK(info.is_loaded && info.version == 1);
        const auto read = owner.read();
        REQUIRE(read);
        CHECK(tc_mesh_handle_eq(read->handle, h));
        CHECK(read->vertex_count == vertices);
        CHECK(read->index_count == indices);
        CHECK(read->layout.stride == layout.stride);
        CHECK(read->layout.attrib_count == layout.attrib_count);
        CHECK(read->draw_mode == TC_DRAW_TRIANGLES);
        REQUIRE(read->submesh_count == 1);
        CHECK(read->submeshes[0].index_count == indices);
        for (size_t i = 0; i < read->index_count; ++i)
            REQUIRE(read->indices[i] < vertices);
        tc_aabb bounds{};
        REQUIRE(tc_mesh_get_submesh_bounds(read.get(), 0, &bounds));
        CHECK(std::abs(bounds.min_point.x + extent.x) < 1e-5f);
        CHECK(std::abs(bounds.min_point.y + extent.y) < 1e-5f);
        CHECK(std::abs(bounds.min_point.z + extent.z) < 1e-5f);
        CHECK(std::abs(bounds.max_point.x - extent.x) < 1e-5f);
        CHECK(std::abs(bounds.max_point.y - extent.y) < 1e-5f);
        CHECK(std::abs(bounds.max_point.z - extent.z) < 1e-5f);
    };
    verify(tc_primitive_create_cube(2, 4, 6), 24, 36, {1, 2, 3});
    verify(tc_primitive_create_sphere(2, 8, 4), 40, 192, {2, 2, 2});
    verify(tc_primitive_create_cylinder(2, 6, 8), 34, 96, {2, 3, 2});
    verify(tc_primitive_create_cone(2, 6, 8), 18, 48, {2, 3, 2});
    verify(tc_primitive_create_plane(2, 4, 3, 2), 12, 36, {1, 2, 0});
    CHECK(tc_mesh_count() == 0);
    CHECK(tc_mesh_handle_is_invalid(tc_primitive_create_plane(1, 1, INT_MAX, INT_MAX)));
    CHECK(tc_mesh_handle_is_invalid(tc_primitive_create_sphere(1, INT_MAX, INT_MAX)));
    CHECK(tc_mesh_handle_is_invalid(tc_primitive_create_cone(1, 0, 3)));
    CHECK(tc_mesh_count() == 0);
    const auto a = tc_primitive_create_cube(1, 1, 1);
    const auto b = tc_primitive_create_cube(1, 1, 1);
    REQUIRE(tc_mesh_is_valid(a));
    REQUIRE(tc_mesh_is_valid(b));
    CHECK(!tc_mesh_handle_eq(a, b));
    CHECK(tc_mesh_release(a));
    CHECK(!tc_mesh_is_valid(a));
    CHECK(tc_mesh_is_valid(b));
    CHECK(tc_mesh_release(b));
    CHECK(tc_mesh_count() == 0);
    tc_mesh_shutdown();
}

TEST_CASE("concurrent unit primitive callers borrow a single owner per registry lifetime") {
    tc_mesh_init();
    const auto factories = {tc_primitive_unit_cube, tc_primitive_unit_sphere, tc_primitive_unit_cylinder,
                            tc_primitive_unit_cone, tc_primitive_unit_plane};
    for (auto unit : factories) {
        std::barrier start(2);
        tc_mesh_handle other{};
        std::thread worker([&] {
            start.arrive_and_wait();
            other = unit();
        });
        start.arrive_and_wait();
        const auto h = unit();
        worker.join();
        REQUIRE(tc_mesh_handle_eq(h, other));
        CHECK(tc_mesh_handle_eq(h, unit()));
        tc_mesh_info info{};
        REQUIRE(tc_mesh_get_info(h, &info));
        CHECK(info.is_loaded && info.ref_count == 1 && info.version == 1);
    }
    CHECK(tc_mesh_count() == factories.size());
    const auto previous = tc_primitive_unit_cube();
    tc_mesh_shutdown();
    tc_mesh_init();
    const auto next = tc_primitive_unit_cube();
    CHECK(tc_mesh_is_valid(next));
    CHECK(!tc_mesh_is_valid(previous));
    CHECK(tc_mesh_count() == 1);
    tc_mesh_shutdown();
}

GUARD_TEST_MAIN();
