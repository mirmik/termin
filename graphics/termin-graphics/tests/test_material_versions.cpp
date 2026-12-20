#include "guard_main.h"

#include <atomic>
#include <barrier>
#include <tgfx/tgfx_material_handle.hpp>
#include <thread>
#include <vector>

namespace {
    using termin::TcMaterial;
    using termin::TcMaterialRead;

    struct Registries {
        Registries() {
            tc_shader_init();
            tc_texture_init();
            tc_material_init();
        }
        ~Registries() {
            tc_material_shutdown();
            tc_texture_shutdown();
            tc_shader_shutdown();
        }
    };

    bool publish(
        const TcMaterial& owner, uint32_t version, tc_shader_handle shader, tc_texture_handle texture, size_t count) {
        auto draft = owner.edit_empty(version);
        if (!draft)
            return false;
        for (size_t i = 0; i < count; ++i) {
            auto* phase = draft.add_phase(shader, i ? "shadow" : "opaque", int(version + 1));
            if (!phase)
                return false;
        }
        const float value = float(version + 1);
        return tc_material_set_uniform(draft.get(), "value", TC_UNIFORM_FLOAT, &value) &&
               tc_material_set_texture(draft.get(), "sample", texture) == count && draft.commit();
    }

    bool matches(const TcMaterialRead& held, uint32_t version, size_t count) {
        if (!held || held->header.version != version || held->phase_count != count)
            return false;
        for (size_t i = 0; i < count; ++i) {
            auto* phase = held.get_phase(i);
            tc_material_handle h;
            size_t index;
            if (!phase || phase->owner_version != held.get() || !tc_material_find_phase_ref(phase, &h, &index) ||
                !tc_handle_eq(h, held->self_handle) || index != i || phase->priority != int(version))
                return false;
            auto* uniform = tc_material_phase_find_uniform(phase, "value");
            auto* binding = tc_material_phase_find_texture(phase, "sample");
            if (!uniform || uniform->data.f != float(version) || !binding || !tc_texture_is_valid(binding->texture) ||
                !tc_shader_is_valid(phase->shader))
                return false;
        }
        return true;
    }
} // namespace

TEST_CASE("shader construction keeps the record alive when a competing owner releases it") {
    Registries registries;
    tc_shader_surface_producer_desc invalid{};
    invalid.schema_version = UINT32_MAX;
    tc_shader_create_desc desc{};
    desc.uuid = "building";
    desc.language = TC_SHADER_LANGUAGE_GLSL;
    desc.sources.fragment_source = "void main() {}";
    desc.surface_producer = &invalid;
    // Pause construction deterministically inside the validation diagnostic.
    // Another executor can already find this UUID and drop its last wrapper.
    static bool survived;
    survived = false;
    tc_log_set_callback(+[](tc_log_level, const char* message) {
        if (!std::strstr(message, "unsupported schema version"))
            return;
        std::thread consumer([] {
            const auto shader = tc_shader_find("building");
            survived = tc_shader_acquire(shader) && tc_shader_release_handle(shader) && tc_shader_is_valid(shader);
        });
        consumer.join();
    });
    const auto rejected = tc_shader_from_sources_desc(&desc);
    tc_log_set_callback(nullptr);
    CHECK(tc_shader_handle_is_invalid(rejected));
    CHECK(survived);
    CHECK(!tc_shader_contains("building"));
}

TEST_CASE("material slots belong to a publication and retain each distinct dependency exactly once") {
    Registries registries;
    const auto shader = tc_shader_create("shared");
    const auto texture = tc_texture_create("shared");
    const auto inspect_only = tc_texture_create("inspector");
    const auto h = tc_material_declare("material", "primary");
    auto owner = TcMaterial::adopt(h);
    tc_material_info info{};
    REQUIRE(tc_material_get_info(h, &info));
    CHECK(info.ref_count == 1 && !info.is_loaded);
    {
        auto second = TcMaterial(tc_material_find("material"));
        auto third = TcMaterial::adopt(tc_material_declare("material", nullptr));
        auto fourth = second;
        auto moved = std::move(fourth);
        CHECK(!fourth.is_valid());
        CHECK(tc_material_get_info(h, &info) && info.ref_count == 4);
        CHECK(!tc_material_destroy(h));
    }
    REQUIRE(publish(owner, 0, shader, texture, 2));
    REQUIRE(tc_texture_release_handle(texture));
    REQUIRE(tc_shader_release_handle(shader));
    auto old = owner.read();
    REQUIRE(matches(old, 1, 2));
    {
        auto catalog = TcMaterial::adopt(tc_material_declare("material", "catalog"));
        CHECK(std::string(owner.name()) == "catalog");
        CHECK(std::string(old->header.name) == "primary");
        CHECK(catalog.version() == 1);
    }
    CHECK(tc_shader_owner_count(shader) == 1);
    CHECK(tc_texture_owner_count(texture) == 1);
    CHECK(!tc_shader_destroy(shader));
    CHECK(!tc_texture_destroy(texture));
    auto candidate = TcMaterial::adopt(tc_material_declare("temporary", "temporary"));
    REQUIRE(publish(candidate, 0, shader, texture, 1));
    {
        auto draft = candidate.edit();
        draft->texture_handles[0].texture = inspect_only;
        REQUIRE(draft.commit());
    }
    REQUIRE(tc_texture_release_handle(inspect_only));
    CHECK(tc_material_replace_content(h, 1, candidate.handle));
    CHECK(!tc_material_replace_content(h, 1, candidate.handle));
    CHECK(tc_shader_owner_count(shader) == 3);
    CHECK(tc_texture_owner_count(texture) == 3);
    CHECK(tc_texture_owner_count(inspect_only) == 2);
    candidate = {};
    auto current = owner.read();
    REQUIRE(current && current->header.version == 2 && current->phase_count == 1);
    CHECK(!current.get_phase(1));
    CHECK(tc_handle_eq(current.default_phase()->owner_material, h));
    CHECK(current.default_phase()->owner_version == current.get());
    CHECK(tc_shader_owner_count(shader) == 2);
    CHECK(tc_texture_owner_count(texture) == 2);
    CHECK(tc_texture_owner_count(inspect_only) == 1);
    CHECK(matches(old, 1, 2));
    CHECK(tc_material_unpublish(h));
    auto reissued = TcMaterial::adopt(tc_material_declare("material", "replacement"));
    owner = {};
    CHECK(!tc_material_is_valid(h));
    auto reused = TcMaterial::create("reused");
    CHECK(reused.handle.index == h.index && reused.handle.generation != h.generation);
    CHECK(tc_handle_eq(tc_material_find("material"), reissued.handle));
    current = {};
    CHECK(tc_texture_owner_count(inspect_only) == 0);
    CHECK(tc_shader_owner_count(shader) == 1);
    CHECK(tc_texture_owner_count(texture) == 1);
    reused = {};
    reissued = {};
    CHECK(tc_material_count() == 0);
    tc_material_shutdown();
    tc_material_init();
    CHECK(matches(old, 1, 2));
    CHECK(std::string(old->header.name) == "primary");
    std::thread consumer([held = std::move(old)]() mutable { held = {}; });
    consumer.join();
    CHECK(!tc_shader_is_valid(shader));
    CHECK(tc_texture_owner_count(texture) == 0);
    CHECK(!tc_texture_is_valid(texture));
    CHECK(!tc_texture_is_valid(inspect_only));
}

TEST_CASE("repeated texture assignments respect the current schema and explicit edits still publish") {
    Registries registries;
    auto material = TcMaterial::adopt(tc_material_declare("texture-repeat", "repeat"));
    const auto shader = tc_shader_create("texture-repeat");
    const auto texture = tc_texture_create("texture-repeat");
    REQUIRE(publish(material, 0, shader, texture, 2));
    REQUIRE(tc_shader_release_handle(shader));
    REQUIRE(tc_texture_release_handle(texture));
    const auto first = material.read();
    REQUIRE(material.set_texture("sample", texture) == 2);
    CHECK(material.version() == 1);
    auto explicit_edit = material.edit();
    REQUIRE(explicit_edit.commit());
    CHECK(material.version() == 2);
    auto schema = material.edit();
    REQUIRE(tc_material_phase_declare_texture_slot(schema.get_phase(1), "different"));
    REQUIRE(schema.commit());
    CHECK(material.set_texture("sample", texture) == 0);
    CHECK(material.version() == 3);
    CHECK(matches(first, 1, 2));
}

TEST_CASE("uniform writes update the current material in place across all phases") {
    Registries registries;
    const auto shader = tc_shader_create("uniforms");
    const auto texture = tc_texture_create("uniforms");
    {
        auto owner = TcMaterial::adopt(tc_material_declare("uniforms", "uniforms"));
        CHECK(!owner.set_uniform_float("value", 2.f));
        REQUIRE(publish(owner, 0, shader, texture, 2));
        REQUIRE(tc_shader_release_handle(shader));
        REQUIRE(tc_texture_release_handle(texture));
        auto held = owner.read();
        REQUIRE(matches(held, 1, 2));
        REQUIRE(owner.set_uniform_float("value", 5.f));
        REQUIRE(owner.set_uniform_srgb_color("tint", {0.5f, 0.f, 0.f, 1.f}));
        auto current = owner.read();
        CHECK(current.get() == held.get());
        CHECK(owner.version() == 1);
        for (size_t i = 0; i < 2; ++i) {
            CHECK(tc_material_phase_find_uniform(held.get_phase(i), "value")->data.f == 5.f);
            const auto* tint = tc_material_phase_find_uniform(held.get_phase(i), "tint");
            REQUIRE(tint);
            CHECK(tint->data.srgb_color.r == 0.5f);
        }
        const int v = 7;
        REQUIRE(tc_material_set_uniform_in_place(owner.handle, 1, "local", TC_UNIFORM_INT, &v));
        CHECK(!owner.set_uniform_float("local", 8.f));
        CHECK(!tc_material_phase_find_uniform(held.get_phase(0), "local"));
        CHECK(tc_material_phase_find_uniform(held.get_phase(1), "local")->data.i == v);
        REQUIRE(tc_material_unpublish(owner.handle));
        CHECK(!owner.set_uniform_float("value", 9.f));
        CHECK(tc_material_phase_find_uniform(held.get_phase(0), "value")->data.f == 5.f);
    }
    CHECK(!tc_texture_is_valid(texture));
}

TEST_CASE("failed edits cannot change working data or leak candidate dependencies") {
    Registries registries;
    auto owner = TcMaterial::adopt(tc_material_declare("mat", "original"));
    const auto shader = tc_shader_create("original");
    const auto texture = tc_texture_create("texture");
    REQUIRE(publish(owner, 0, shader, texture, 2));
    REQUIRE(tc_texture_release_handle(texture));
    REQUIRE(tc_shader_release_handle(shader));
    {
        // A pinned view may have a live handle but cannot stand in for
        // a record-following binding. Reject it before creating a draft.
        const auto pinned = termin::TcTexture(texture).pinned();
        REQUIRE(pinned.is_valid());
        REQUIRE(tc_texture_bump_version(texture));
        CHECK(owner.set_texture("sample", pinned) == 0);
        CHECK(matches(owner.read(), 1, 2));
        CHECK(tc_texture_owner_count(texture) == 1);
    }
    {
        auto draft = owner.edit();
        REQUIRE(draft);
        const auto temporary = tc_shader_create("candidate");
        REQUIRE(draft.add_phase(temporary, "depth"));
        REQUIRE(tc_shader_release_handle(temporary));
        const auto stale = tc_texture_create("stale");
        REQUIRE(tc_texture_release_handle(stale));
        draft->texture_handles[0].texture = stale;
        CHECK(!draft.commit());
        CHECK(matches(owner.read(), 1, 2));
        CHECK(tc_shader_owner_count(shader) == 1);
        CHECK(tc_texture_owner_count(texture) == 1);
    }
    CHECK(!tc_shader_contains("candidate"));
    auto late = owner.edit();
    REQUIRE(late);
    REQUIRE(publish(owner, 1, shader, texture, 1));
    CHECK(!late.commit());
    CHECK(matches(owner.read(), 2, 1));
    auto unpublished = owner.edit();
    REQUIRE(tc_material_unpublish(owner.handle));
    CHECK(!unpublished.commit());
    CHECK(matches(owner.read(), 2, 1));
}

TEST_CASE("material readers survive competing commits, growth and final release") {
    Registries registries;
    auto owner = TcMaterial::adopt(tc_material_declare("parallel", "parallel"));
    const auto h = owner.handle;
    auto shader = tc_shader_create("shader");
    auto texture = tc_texture_create("texture");
    REQUIRE(publish(owner, 0, shader, texture, 2));
    REQUIRE(tc_texture_release_handle(texture));
    REQUIRE(tc_shader_release_handle(shader));
    constexpr uint32_t rounds = 128;
    std::barrier gate(3);
    std::atomic<int> errors{0};
    auto reader = [&] {
        for (uint32_t i = 1; i <= rounds; ++i) {
            auto held = TcMaterialRead::read(h);
            gate.arrive_and_wait();
            if (!matches(held, i, 1 + i % 2))
                ++errors;
            gate.arrive_and_wait();
            auto copy = held;
            held = {};
            if (!matches(copy, i, 1 + i % 2))
                ++errors;
        }
    };
    std::thread a(reader), b(reader);
    std::vector<TcMaterial> others;
    for (uint32_t i = 1; i <= rounds; ++i) {
        gate.arrive_and_wait();
        if (i == 1)
            for (size_t j = 0; j < 256; ++j)
                others.emplace_back(TcMaterial::create("padding"));
        if (i == rounds) {
            CHECK(tc_material_unpublish(h));
            owner = {};
        } else {
            CHECK(publish(owner, i, shader, texture, 1 + (i + 1) % 2));
        }
        gate.arrive_and_wait();
    }
    a.join();
    b.join();
    CHECK(errors == 0);
    CHECK(!tc_shader_is_valid(shader));
    CHECK(tc_texture_owner_count(texture) == 0);
    others.clear();
    CHECK(tc_material_count() == 0);
}

TEST_CASE("commit_read returns the exact publication across a subsequent writer and final release") {
    Registries registries;
    auto owner = TcMaterial::create("publish and capture");
    auto draft = owner.edit();
    REQUIRE(draft.add_phase(tc_shader_handle_invalid(), "opaque", 23));
    auto stale = owner.edit();
    auto held = draft.commit_read();
    REQUIRE(held);
    CHECK(!draft);
    CHECK(!stale.commit_read());
    CHECK(stale);
    owner.clear_phases();
    CHECK(owner.phase_count() == 0);
    owner = {};
    CHECK(tc_material_count() == 0);
    CHECK(held->header.version == 2);
    REQUIRE(held.default_phase());
    CHECK(held.default_phase()->priority == 23);
}

TEST_CASE("only one material writer can commit a given revision") {
    Registries registries;
    auto owner = TcMaterial::create("writers");
    const auto shader = tc_shader_create("winner");
    const auto texture = tc_texture_create("texture");
    REQUIRE(publish(owner, 1, shader, texture, 1));
    REQUIRE(tc_texture_release_handle(texture));
    REQUIRE(tc_shader_release_handle(shader));
    bool ok[2]{};
    std::barrier gate(2);
    auto writer = [&](int id) {
        auto draft = owner.edit();
        draft->phases[0].priority = 10 + id;
        gate.arrive_and_wait();
        ok[id] = draft.commit();
    };
    std::thread a(writer, 0), b(writer, 1);
    a.join();
    b.join();
    REQUIRE(ok[0] != ok[1]);
    auto current = owner.read();
    CHECK(current->header.version == 3);
    CHECK(current.default_phase()->priority == (ok[0] ? 10 : 11));
    CHECK(tc_shader_owner_count(shader) == 1);
    CHECK(tc_texture_owner_count(texture) == 1);
}

TEST_CASE("bulk declarations stay cold and a late material loader prepares only the requested UUID") {
    Registries registries;
    std::vector<TcMaterial> materials;
    auto declare = [&] {
        std::string uuid = "cold-" + std::to_string(materials.size());
        materials.push_back(TcMaterial::adopt(tc_material_declare(uuid.c_str(), nullptr)));
    };
    for (size_t i = 0; i < 512; ++i)
        declare();

    unsigned calls = 0;
    tc_resource_load_provider provider{};
    provider.user = &calls;
    provider.prepare = [](const tc_resource_load_context* context, void* user) -> void* {
        ++*static_cast<unsigned*>(user);
        if (std::strcmp(context->uuid, "cold-17") != 0 || context->expected_version != 0)
            return nullptr;
        auto* draft = tc_material_edit_empty(context->handle, 0);
        if (draft && !tc_material_add_phase(draft, tc_shader_handle_invalid(), "opaque", 0)) {
            tc_material_edit_discard(draft);
            return nullptr;
        }
        return draft;
    };
    provider.discard = [](void* draft, void*) { tc_material_edit_discard(static_cast<tc_material*>(draft)); };
    provider.commit = [](const tc_resource_load_context*, void* draft, void*) {
        return tc_material_edit_commit(static_cast<tc_material*>(draft));
    };
    const auto token = tc_material_register_loader(provider);
    REQUIRE(token);
    for (size_t i = 0; i < 512; ++i)
        declare();
    CHECK(tc_material_count() == materials.size());
    for (const auto& owner : materials) {
        CHECK(owner.is_valid());
        CHECK(owner.version() == 0);
        CHECK(!owner.read());
    }
    CHECK(calls == 0);
    CHECK(materials[17].phase_count() == 1);
    CHECK(materials[17].phase_count() == 1);
    for (size_t i = 0; i < materials.size(); ++i) {
        CHECK(materials[i].is_loaded() == (i == 17));
        CHECK(materials[i].version() == (i == 17 ? 1u : 0u));
        CHECK(bool(materials[i].read()) == (i == 17));
    }
    CHECK(calls == 1);
    CHECK(tc_resource_load_unregister(token));
}

TEST_CASE("material loader may grow the pool, fail and retry without reviving an old declaration") {
    Registries registries;
    struct Loader {
        TcMaterial target = TcMaterial::adopt(tc_material_declare("target", "target"));
        int calls = 0;
        bool reentered = false;
    } loader;
    loader.target.set_name("pending");
    CHECK(std::string(loader.target.name()) == "pending");
    CHECK(!loader.target.edit());
    CHECK(!loader.target.is_loaded());
    tc_resource_load_provider provider{};
    provider.user = &loader;
    provider.prepare = [](const tc_resource_load_context* context, void* user) -> void* {
        auto& state = *static_cast<Loader*>(user);
        ++state.calls;
        state.reentered |= bool(state.target.read_loaded());
        std::vector<TcMaterial> growth;
        for (unsigned i = 0; i < 128; ++i)
            growth.emplace_back(TcMaterial::create("other"));
        if (state.calls == 1 || std::strcmp(context->uuid, "target"))
            return nullptr;
        auto* draft = tc_material_edit_empty(context->handle, static_cast<uint32_t>(context->expected_version));
        if (draft && !tc_material_add_phase(draft, tc_shader_handle_invalid(), "opaque", 0)) {
            tc_material_edit_discard(draft);
            return nullptr;
        }
        return draft;
    };
    provider.discard = [](void* draft, void*) { tc_material_edit_discard(static_cast<tc_material*>(draft)); };
    CHECK_FALSE(tc_material_register_loader(provider));
    provider.commit = [](const tc_resource_load_context*, void* draft, void*) {
        return tc_material_edit_commit(static_cast<tc_material*>(draft));
    };
    const auto token = tc_material_register_loader(provider);
    REQUIRE(token);
    CHECK(!loader.target.ensure_loaded());
    CHECK(!loader.target.is_loaded());
    CHECK(loader.target.ensure_loaded());
    CHECK(loader.target.ensure_loaded());
    CHECK(loader.calls == 2);
    CHECK(!loader.reentered);
    CHECK(loader.target.phase_count() == 1);
    const auto old = loader.target.handle;
    loader.target = {};
    loader.target = TcMaterial::adopt(tc_material_declare("target", "next"));
    CHECK(!tc_material_acquire(old));
    CHECK(loader.target.version() == 0);
    CHECK(loader.target.ensure_loaded());
    CHECK(loader.calls == 3);
    CHECK(tc_resource_load_unregister(token));
}

TEST_CASE("material frame reads queue once and a retained publication can be copied after retirement") {
    Registries registries;
    struct Loader {
        tc_resource_load_job* queued = nullptr;
        int calls = 0;
        int submissions = 0;
    } loader;
    tc_resource_load_provider provider{};
    provider.user = &loader;
    provider.prepare = [](const tc_resource_load_context* context, void* user) -> void* {
        ++static_cast<Loader*>(user)->calls;
        return tc_material_edit_empty(context->handle, static_cast<uint32_t>(context->expected_version));
    };
    provider.discard = [](void* draft, void*) { tc_material_edit_discard(static_cast<tc_material*>(draft)); };
    provider.commit = [](const tc_resource_load_context*, void* draft, void*) {
        return tc_material_edit_commit(static_cast<tc_material*>(draft));
    };
    provider.submit = [](tc_resource_load_job* job, void* user) {
        auto& state = *static_cast<Loader*>(user);
        ++state.submissions;
        state.queued = job;
        return true;
    };
    const auto token = tc_material_register_loader(provider);
    REQUIRE(token);
    auto material = TcMaterial::adopt(tc_material_declare("frame-material", "Original"));
    CHECK_FALSE(material.read_for_frame());
    CHECK_FALSE(TcMaterialRead::read_for_frame(material.handle));
    CHECK_FALSE(material.read_loaded());
    REQUIRE(loader.queued);
    CHECK(loader.submissions == 1);
    CHECK(loader.calls == 0);
    tc_resource_load_run(loader.queued);
    auto held = material.read_for_frame();
    REQUIRE(held);
    const auto old = material.handle;
    material = {};
    CHECK(!tc_material_is_valid(old));
    auto copy = TcMaterial::adopt(tc_material_copy_version(held.get(), nullptr));
    REQUIRE(copy.is_loaded());
    CHECK(std::string(copy.name()) == "Original_copy");
    CHECK(loader.calls == 1);
    CHECK(tc_resource_load_unregister(token));
}

GUARD_TEST_MAIN();
