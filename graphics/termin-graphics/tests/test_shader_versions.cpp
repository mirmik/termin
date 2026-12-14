#include "guard_main.h"

#include <atomic>
#include <barrier>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <tgfx/tgfx_shader_handle.hpp>
#include <tgfx/tgfx_shader_program_edit.hpp>

namespace {
    using namespace termin;
    struct Registries {
        Registries() {
            tc_shader_init();
            tc_shader_program_init();
        }
        ~Registries() {
            tc_shader_program_shutdown();
            tc_shader_shutdown();
        }
    };
    tc_shader_create_desc sources(const char* code) {
        tc_shader_create_desc desc{};
        desc.language = TC_SHADER_LANGUAGE_GLSL;
        desc.sources = {"vertex", code, nullptr, "shader", "file.shader"};
        return desc;
    }
    bool configure(tc_shader* d, uint32_t id) {
        std::string text = std::to_string(id);
        auto desc = sources(text.c_str());
        tc_shader_resource_field field{"tint", "Vec4", id, 16};
        tc_shader_resource_binding binding{};
        std::strcpy(binding.name, "Material");
        binding.kind = TC_SHADER_RESOURCE_CONSTANT_BUFFER;
        binding.scope = TC_SHADER_RESOURCE_SCOPE_MATERIAL;
        binding.stage_mask = TC_SHADER_STAGE_FRAGMENT;
        binding.binding = id;
        binding.fields = &field;
        binding.field_count = 1;
        tc_shader_contract_desc contract{};
        contract.debug_name = text.c_str();
        contract.source_kind = TC_SHADER_CONTRACT_SOURCE_DECLARED;
        tc_shader_resource_requirement requirement{};
        std::strcpy(requirement.name, "Material");
        requirement.kind = binding.kind;
        requirement.fields = &field;
        requirement.field_count = 1;
        contract.resources = &requirement;
        contract.resource_count = 1;
        desc.declared_contract = &contract;
        tc_material_ubo_entry field_meta{"tint", "Vec4", id, 16};
        return tc_shader_edit_set_desc(d, &desc) && tc_shader_set_material_ubo_layout(d, &field_meta, 1, id + 16) &&
               tc_shader_set_resource_layout(d, &binding, 1);
    }
    bool matches(const tc_shader* d, uint32_t id) {
        auto text = std::to_string(id);
        return d && d->fragment_source && text == d->fragment_source && d->name &&
               std::strcmp(d->name, "shader") == 0 && d->has_contract && text == d->contract.debug_name &&
               d->contract.resource_count == 1 && d->contract.resources[0].fields[0].offset == id &&
               d->resource_binding_count == 1 && d->resource_bindings[0].binding == id &&
               d->resource_bindings[0].fields[0].offset == id && d->material_ubo_entry_count == 1 &&
               d->material_ubo_entries[0].offset == id;
    }
    TcShaderProgramEdit prepare(const TcShaderProgram& program, uint32_t id) {
        const tc_shader_program_phase_desc phases[] = {{"opaque", 0, tc_render_state_opaque()},
                                                       {"shadow", 1, tc_render_state_opaque()}};
        tc_shader_program_payload_desc desc{};
        desc.name = "program";
        desc.language = "glsl";
        desc.features = id;
        desc.phases = phases;
        desc.phase_count = 2;
        TcShaderProgramEdit edit(program, program.version(), desc, {"opaque", "shadow"});
        if (edit && (!configure(edit.phase(0), id) || !configure(edit.phase(1), id))) {
            throw std::runtime_error("test shader configuration failed");
        }
        return edit;
    }
    bool coherent(const TcShaderProgramRead& read) {
        return read && read->phase_count == 2 && matches(read->phases[0].shader_version, read->features) &&
               matches(read->phases[1].shader_version, read->features);
    }
} // namespace

TEST_CASE("a shader read owns every array, survives record reuse and retires once on the final reader") {
    Registries registries;
    auto owner = TcShader::declare("resource");
    auto first = owner.edit_empty(0);
    REQUIRE(configure(first.get(), 1));
    auto old = first.commit_read();
    REQUIRE(old);
    const auto h = owner.handle;
    auto fixed = TcShader::snapshot(old.get());
    REQUIRE(tc_shader_owner_count(h) == 1);
    struct Monitor {
        tc_handle handle;
        std::atomic<int> calls{0};
        std::thread::id thread;
    } monitor{h};
    auto notify = +[](uint32_t index, uint32_t generation, uint32_t version, void* context) {
        auto& m = *static_cast<Monitor*>(context);
        if (index == m.handle.index && generation == m.handle.generation && version == 1) {
            (void)tc_shader_count(); // registry reentry from the final release
            m.thread = std::this_thread::get_id();
            ++m.calls;
        }
    };
    REQUIRE(tc_shader_registry_add_destroy_hook(notify, &monitor));
    std::vector<TcShader> growth;
    for (unsigned i = 0; i < 512; ++i)
        growth.push_back(TcShader::adopt(tc_shader_create(nullptr)));
    auto stale = owner.edit();
    auto next = owner.edit_empty(1);
    REQUIRE(configure(next.get(), 2));
    REQUIRE(next.commit());
    CHECK(!stale.commit());
    auto current = owner.read();
    REQUIRE(matches(old.get(), 1));
    REQUIRE(matches(current.get(), 2));
    std::unique_ptr<tc_shader, decltype(&tc_shader_free_clone)> reflection(tc_shader_clone(old.get()),
                                                                           tc_shader_free_clone);
    REQUIRE(matches(reflection.get(), 1));
    reflection->resource_bindings[0].fields[0].offset = 99;
    reflection->contract.resources[0].fields[0].offset = 99;
    auto rejected = owner.edit();
    REQUIRE(tc_shader_unpublish(h));
    CHECK(!rejected.commit());
    owner = {};
    CHECK(!tc_shader_is_valid(h));
    auto replacement = TcShader::get_or_create("resource");
    CHECK(replacement.handle.index == h.index);
    CHECK(replacement.handle.generation != h.generation);
    CHECK(!tc_shader_acquire(h));
    CHECK(fixed.fragment_source() == "1");
    CHECK(matches(old.get(), 1));
    fixed = {};
    CHECK(monitor.calls == 0);
    std::thread reader([held = std::move(old)]() mutable { held = {}; });
    const auto id = reader.get_id();
    reader.join();
    CHECK(monitor.thread == id);
    CHECK(monitor.calls == 1);
    tc_shader_registry_remove_destroy_hook(notify, &monitor);
}

TEST_CASE("equivalent shader edits still require a writable publication and respect the full feature mask") {
    Registries registries;
    auto shader = TcShader::declare("flags");
    REQUIRE(!shader.read());
    REQUIRE(tc_shader_set_features(shader.handle, 0));
    REQUIRE(shader.version() == 1);
    REQUIRE(tc_shader_update_features(shader.handle, 0b101, 0b111));
    CHECK(shader.features() == 0b101);
    REQUIRE(tc_shader_update_features(shader.handle, 0b011, 0b011));
    CHECK(shader.features() == 0b111);
    REQUIRE(shader.clear_feature(TC_SHADER_FEATURE_LIGHTING_UBO));
    REQUIRE(shader.clear_feature(TC_SHADER_FEATURE_LIGHTING_UBO));
    REQUIRE(tc_shader_update_features(shader.handle, 0b011, 0b010));
    CHECK(shader.features() == 0b110);
    CHECK(shader.version() == 4);

    auto pinned = shader.pinned();
    CHECK(!pinned.set_features(0b110));
    CHECK(!pinned.set_resource_layout(nullptr, 0));
    CHECK(!pinned.set_material_ubo_layout(nullptr, 0, 0));
    REQUIRE(tc_shader_unpublish(shader.handle));
    CHECK(!shader.set_features(0b110));
    CHECK(!shader.set_features(0));
    CHECK(!shader.set_resource_layout(nullptr, 0));
    CHECK(!shader.set_material_ubo_layout(nullptr, 0, 0));
    CHECK(shader.version() == 4);
    CHECK(shader.features() == 0b110);
}

TEST_CASE("clearing a known empty shader layout publishes exactly once") {
    Registries registries;
    auto shader = TcShader::get_or_create("layout");
    auto edit = shader.edit();
    REQUIRE(edit);
    tc_shader_mark_resource_layout_known(edit.get());
    auto known = edit.commit_read();
    REQUIRE(known);
    REQUIRE(shader.set_resource_layout(nullptr, 0));
    REQUIRE(shader.set_resource_layout(nullptr, 0));
    auto current = shader.read();
    REQUIRE(current);
    CHECK(current->version == known->version + 1);
    CHECK(!tc_shader_has_resource_layout(current.get()));
    CHECK(tc_shader_has_resource_layout(known.get()));
    CHECK(known->resource_binding_count == 0);
}

TEST_CASE("interface edits compare semantic fields and leave the program's selected phase intact") {
    Registries registries;
    auto program = TcShaderProgram::declare("program", "program");
    REQUIRE(prepare(program, 16).commit());
    auto selected = program.read();
    REQUIRE(coherent(selected));
    const auto* original = selected->phases[0].shader_version;
    TcShader shader(selected->phases[0].shader);
    auto entry = original->material_ubo_entries[0];
    entry.name[5] = entry.property_type[5] = 'x';
    REQUIRE(shader.set_material_ubo_layout(&entry, 1, 32));
    CHECK(shader.version() == original->version);
    std::strcpy(entry.property_type, "LinearColor");
    REQUIRE(shader.set_material_ubo_layout(&entry, 1, 32));
    REQUIRE(shader.set_material_ubo_layout(&entry, 1, 48));
    entry.offset = 0;
    REQUIRE(shader.set_material_ubo_layout(&entry, 1, 48));
    std::memset(entry.name, 'x', sizeof(entry.name));
    CHECK(!shader.set_material_ubo_layout(&entry, 1, 48));
    CHECK(shader.version() == original->version + 3);

    tc_shader_resource_binding bindings[2] = {original->resource_bindings[0], {}};
    auto field = bindings[0].fields[0];
    bindings[0].fields = &field;
    bindings[0].has_webgpu_placement = 1;
    auto& texture = bindings[1];
    std::strcpy(texture.name, "albedo");
    texture.kind = TC_SHADER_RESOURCE_TEXTURE;
    texture.scope = TC_SHADER_RESOURCE_SCOPE_MATERIAL;
    texture.has_d3d11_placement = texture.has_webgpu_placement = 1;
    texture.d3d11 = {TC_SHADER_D3D11_REGISTER_T, 1};
    texture.d3d11_sampler_mode = TC_SHADER_D3D11_SAMPLER_EXPLICIT;
    texture.webgpu = {0, 1, 2, 1, {}};
    REQUIRE(shader.set_resource_layout(bindings, 2));
    auto previous = shader.read();
    REQUIRE(previous);
    field.name[5] = field.type[5] = texture.name[7] = 'x';
    texture.webgpu._reserved[0] = 1;
    const tc_shader_resource_binding reversed[] = {texture, bindings[0]};
    REQUIRE(shader.set_resource_layout(reversed, 2));
    CHECK(shader.version() == previous->version);
    ++texture.d3d11.register_index;
    REQUIRE(shader.set_resource_layout(bindings, 2));
    ++texture.d3d11_sampler_register_index;
    REQUIRE(shader.set_resource_layout(bindings, 2));
    ++texture.webgpu.sampler_binding;
    REQUIRE(shader.set_resource_layout(bindings, 2));
    field.offset = 0;
    REQUIRE(shader.set_resource_layout(bindings, 2));
    texture.webgpu.binding = bindings[0].webgpu.binding;
    CHECK(!shader.set_resource_layout(bindings, 2));
    texture.webgpu.binding = 1;
    bindings[0].fields = nullptr;
    CHECK(!shader.set_resource_layout(bindings, 2));
    auto current = shader.read();
    REQUIRE(current);
    CHECK(current->version == previous->version + 4);
    REQUIRE(current->resource_binding_count == 2);
    REQUIRE(previous->resource_binding_count == 2);
    REQUIRE(current->resource_bindings[0].field_count == 1);
    REQUIRE(previous->resource_bindings[0].field_count == 1);
    CHECK(current->resource_bindings[0].fields[0].offset == 0);
    CHECK(previous->resource_bindings[0].fields[0].offset == 16);
    CHECK(coherent(selected));
    CHECK(coherent(program.read()));
}

TEST_CASE("stale phase and invalid ABI cannot partially replace a shader program") {
    Registries registries;
    auto program = TcShaderProgram::declare("program", "program");
    REQUIRE(prepare(program, 1).commit());
    auto previous = program.read();
    REQUIRE(coherent(previous));
    auto staged = prepare(program, 2);
    auto shader = TcShader(previous->phases[1].shader);
    auto external = shader.edit_empty(shader.version());
    REQUIRE(configure(external.get(), 3));
    REQUIRE(external.commit());
    CHECK(!staged.commit());
    auto after = program.read();
    CHECK(after.get() == previous.get());
    auto first = TcShaderRead::read(previous->phases[0].shader);
    auto second = shader.read();
    CHECK(matches(first.get(), 1));
    CHECK(matches(second.get(), 3));
    auto invalid = shader.edit();
    auto desc = sources("invalid");
    tc_shader_contract_desc contract{};
    contract.schema_version = UINT32_MAX;
    desc.declared_contract = &contract;
    CHECK(!invalid.set_desc(desc));
    CHECK(matches(invalid.get(), 3));
    REQUIRE(prepare(program, 4).commit());
    auto fresh = program.read();
    CHECK(coherent(fresh));
    CHECK(fresh->features == 4);
    CHECK(coherent(previous));
    CHECK(previous->features == 1);
}

TEST_CASE("two retained program readers see consistent phase sets across reimport and rebootstrap") {
    Registries registries;
    auto program = TcShaderProgram::declare("program", "program");
    REQUIRE(prepare(program, 1).commit());
    auto first = program.pinned();
    const auto h = program.handle;
    constexpr int rounds = 64;
    std::barrier gate(3);
    std::atomic<int> errors{0};
    auto reader = [&] {
        for (int i = 1; i <= rounds; ++i) {
            auto held = TcShaderProgramRead::read(h);
            gate.arrive_and_wait();
            auto concurrent = TcShaderProgramRead::read(h);
            if (!coherent(concurrent))
                ++errors;
            gate.arrive_and_wait();
            if (!coherent(held) || held->features != unsigned(i))
                ++errors;
        }
    };
    std::thread a(reader), b(reader);
    for (int i = 1; i <= rounds; ++i) {
        auto staged = prepare(program, i + 1);
        gate.arrive_and_wait();
        if (!staged.commit())
            ++errors;
        gate.arrive_and_wait();
    }
    a.join();
    b.join();
    CHECK(errors == 0);
    program = {};
    CHECK(!tc_shader_program_is_valid(h));
    tc_shader_program_shutdown();
    tc_shader_shutdown();
    auto next = TcShaderProgram::declare("program", "program");
    REQUIRE(prepare(next, 5).commit());
    CHECK(!tc_shader_program_acquire(h));
    auto retained = first.read();
    CHECK(coherent(retained));
    CHECK(retained->features == 1);
    CHECK(std::string(retained->language) == "glsl");
    auto latest = next.read();
    CHECK(latest->features == 5);
    CHECK(coherent(latest));
}

TEST_CASE("late variant assembly keeps artifact identity without overwriting the current variant") {
    Registries registries;
    auto base = TcShader::declare("base");
    auto variant = TcShader::declare("shv_shared");
    auto initial = base.edit_empty(0);
    REQUIRE(configure(initial.get(), 1));
    auto old = initial.commit_read();
    REQUIRE(old);
    auto late = variant.edit_empty(0);
    REQUIRE(configure(late.get(), 1));
    tc_shader_set_variant_from_read(late.get(), old.get(), TC_SHADER_VARIANT_SKINNING);
    auto next = base.edit_empty(1);
    REQUIRE(configure(next.get(), 2));
    auto current = next.commit_read();
    REQUIRE(current);
    auto winner = variant.edit_empty(0);
    REQUIRE(configure(winner.get(), 2));
    tc_shader_set_variant_from_read(winner.get(), current.get(), TC_SHADER_VARIANT_SKINNING);
    auto live = winner.commit_variant(current.get());
    auto detached = late.commit_variant(old.get());
    REQUIRE(matches(detached.get(), 1));
    REQUIRE(matches(live.get(), 2));
    CHECK(detached->original_version == 1);
    CHECK(live->original_version == 2);
    CHECK(std::strcmp(live->uuid, detached->uuid) == 0);
    CHECK(!tc_handle_eq(live.handle(), detached.handle()));
    CHECK(!tc_shader_is_valid(detached.handle()));
    auto selected = variant.read();
    CHECK(selected.get() == live.get());
}

TEST_CASE("a static registration cannot pin an unrelated anonymous shader or retain its old label") {
    Registries registries;
    auto desc = sources("fragment");
    auto shader = TcShader::adopt(tc_shader_from_sources_desc(&desc));
    REQUIRE(shader.is_valid());
    CHECK(tc_shader_handle_is_invalid(tc_shader_register_static_desc(&desc)));
    CHECK(tc_shader_owner_count(shader.handle) == 1);
    REQUIRE(tc_handle_eq(tc_shader_find_by_name("shader"), shader.handle));
    desc.sources.name = nullptr;
    auto edit = shader.edit_empty(shader.version());
    REQUIRE(edit.set_desc(desc));
    REQUIRE(edit.commit());
    CHECK(tc_shader_handle_is_invalid(tc_shader_find_by_name("shader")));
    auto read = shader.read();
    CHECK(read->name == nullptr);
    shader = {};
    CHECK(tc_shader_count() == 0);
}

GUARD_TEST_MAIN();
