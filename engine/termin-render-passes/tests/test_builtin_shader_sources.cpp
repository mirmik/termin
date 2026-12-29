#include "guard_main.h"

GUARD_TEST_MAIN();

#include "termin/materials/slang_vertex_inputs.hpp"
#include "termin/render/bloom_pass.hpp"
#include "termin/render/builtin_passes.hpp"
#include "termin/render/color_pass.hpp"
#include "termin/render/cloud_shadow_pass.hpp"
#include "termin/render/geometry_pass_base.hpp"
#include "termin/render/homogeneous_fog_pass.hpp"
#include "termin/render/atmosphere_pass.hpp"
#include "termin/render/sunlit_atmosphere_pass.hpp"
#include "termin/render/skybox_pass.hpp"
#include "termin/render_passes/bootstrap.hpp"
#include "tgfx2/builtin_shader_sources.hpp"
#include "tgfx2/tc_shader_bridge.hpp"

#include <tcbase/trent/json.h>

#include <algorithm>
#include <barrier>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

extern "C" {
#include <tgfx/resources/tc_shader_registry.h>
}

namespace {

    void ensure_render_passes() {
        static std::once_flag init;
        std::call_once(init, [] {
            termin::register_builtin_render_pass_types();
            termin::GeometryPassBase::register_type();
            termin::register_builtin_render_passes();
        });
    }

    struct ShaderRegistry {
        ShaderRegistry() { tc_shader_init(); }
        ~ShaderRegistry() {
            tgfx::set_builtin_shader_read_callback({});
            tc_shader_shutdown();
        }
    };

    struct ShaderFiles {
        std::filesystem::path root;
        const std::string previous_root = tgfx::get_builtin_shader_root();
        const std::string previous_artifacts = termin::tgfx2_get_shader_artifact_root();
        const bool previous_compile = termin::tgfx2_get_shader_dev_compile_enabled();

        ShaderFiles() {
            do {
                const auto unique = std::chrono::steady_clock::now().time_since_epoch().count();
                root = std::filesystem::temp_directory_path() / ("termin-test-shaders-" + std::to_string(unique));
            } while (!std::filesystem::create_directory(root));
            tgfx::set_builtin_shader_root(root.string().c_str());
        }

        ~ShaderFiles() {
            tgfx::set_builtin_shader_root(previous_root.c_str());
            termin::tgfx2_set_shader_artifact_root(previous_artifacts.c_str());
            termin::tgfx2_set_shader_dev_compile_enabled(previous_compile);
            std::error_code error;
            std::filesystem::remove_all(root, error);
            if (error)
                std::fprintf(stderr, "Cannot remove %s: %s\n", root.string().c_str(), error.message().c_str());
        }
    };

    std::filesystem::path repo_root_from_test_file() {
        return TERMIN_RENDER_PASSES_REPOSITORY_ROOT;
    }

    std::string read_text(const std::filesystem::path& path) {
        std::ifstream in(path, std::ios::binary);
        REQUIRE(in.good());
        return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }

    void write_text(const std::filesystem::path& path, const char* text) {
        std::filesystem::create_directories(path.parent_path());
        std::ofstream out(path, std::ios::binary);
        REQUIRE(out.good());
        out << text;
    }

    const tc_shader_resource_requirement& check_resource(const tc_shader_contract_view& contract, const char* name,
                                                          uint32_t kind, uint32_t scope) {
        const auto* end = contract.resources + contract.resource_count;
        const auto* item = std::find_if(contract.resources, end, [&](const auto& r) {
            return std::strcmp(r.name, name) == 0;
        });
        if (item == end)
            FAIL(std::string("Missing reflected resource: ") + name);
        CHECK(item->kind == kind);
        CHECK(item->scope == scope);
        return *item;
    }

    tc_shader_contract_view load_fragment_layout(tc_shader* shader, const std::filesystem::path& root,
                                                 const char* layout) {
        REQUIRE(shader != nullptr);
        REQUIRE(shader->fragment_source != nullptr);
        tc_shader_contract_view contract{};
        CHECK(!tc_shader_get_contract_view(shader, &contract));
        CHECK(!tc_shader_has_resource_layout(shader));

        const auto artifact = root / "shaders" / "opengl" / (std::string(shader->uuid) + ".frag.glsl");
        write_text(artifact, "#version 450 core\nvoid main() {}\n");
        write_text(artifact.string() + ".layout.json", layout);
        termin::tgfx2_set_shader_artifact_root(root.string().c_str());
        termin::tgfx2_set_shader_dev_compile_enabled(false);
        std::vector<uint8_t> bytes;
        REQUIRE(termin::tgfx2_load_or_compile_shader_artifact_for_backend(
            shader, tgfx::BackendType::OpenGL, tgfx::ShaderStage::Fragment, bytes));
        REQUIRE(!bytes.empty());
        CHECK(tc_shader_has_resource_layout(shader));
        REQUIRE(tc_shader_get_contract_view(shader, &contract));
        CHECK(contract.source_kind == TC_SHADER_CONTRACT_SOURCE_REFLECTION);
        CHECK_EQ(contract.vertex_input_count, 0u);
        REQUIRE(contract.resources != nullptr);
        return contract;
    }

} // namespace

TEST_CASE("default scene background replaces disabled skybox without gray fallback") {
    ensure_render_passes();
    tc_scene_skybox authored{};
    authored.type = TC_SKYBOX_NONE;
    authored.color = tc_srgb_color{0.8f, 0.7f, 0.6f, 1.0f};
    authored.top_color = tc_srgb_color{0.4f, 0.5f, 0.6f, 1.0f};
    const tc_srgb_color background{0.012f, 0.027f, 0.035f, 1.0f};

    const tc_scene_skybox resolved = termin::resolve_skybox_for_render(authored, background);
    CHECK(resolved.type == TC_SKYBOX_SOLID);
    CHECK(resolved.color.r == background.r);
    CHECK(resolved.color.g == background.g);
    CHECK(resolved.color.b == background.b);
    CHECK(resolved.top_color.r == authored.top_color.r);

    authored.type = TC_SKYBOX_GRADIENT;
    const tc_scene_skybox gradient = termin::resolve_skybox_for_render(authored, background);
    CHECK(gradient.type == TC_SKYBOX_GRADIENT);
    CHECK(gradient.color.r == authored.color.r);

    termin::SkyBoxPass skybox_pass;
    const auto skybox_specs = skybox_pass.get_resource_specs();
    REQUIRE(skybox_specs.size() == 1);
    REQUIRE(skybox_specs.front().clear_color.has_value());
    CHECK(skybox_specs.front().clear_color->r == 0.0f);
    CHECK(skybox_specs.front().clear_color->g == 0.0f);
    CHECK(skybox_specs.front().clear_color->b == 0.0f);
}

TEST_CASE("ColorPass only requests depth clears in its own raster pass") {
    ensure_render_passes();
    termin::ColorPass color_pass;
    termin::ExecuteContext ctx;
    ctx.tex2_writes[color_pass.output_res] = tgfx::TextureHandle{1};
    ctx.tex2_depth_writes[color_pass.output_res] = tgfx::TextureHandle{2};
    tc_raster_pass_contract contract{};
    CHECK(color_pass.get_resource_specs().empty());
    REQUIRE(color_pass.get_raster_contract(ctx, contract));
    CHECK(contract.color_load == TC_RASTER_LOAD);
    CHECK(contract.depth_load == TC_RASTER_LOAD);

    color_pass.clear_depth = true;
    CHECK(color_pass.get_resource_specs().empty());
    REQUIRE(color_pass.get_raster_contract(ctx, contract));
    CHECK(contract.color_load == TC_RASTER_LOAD);
    CHECK(contract.depth_load == TC_RASTER_CLEAR);
}

TEST_CASE("shadow shader uses explicit matrix rows and level-zero comparison sampling") {
    const auto root = repo_root_from_test_file() / "graphics/termin-graphics/resources/builtin_shaders";
    const std::string data = read_text(root / "termin_shadow_data.slang");
    const std::string source = read_text(root / "termin_shadows.slang");
    CHECK(data.find("float4 u_light_space_matrix[MAX_SHADOW_MAPS * 4]") != std::string::npos);
    CHECK(source.find("SampleCmpLevelZero") != std::string::npos);
    CHECK(source.find(".SampleCmp(") == std::string::npos);
}

TEST_CASE("direct built-in registration reads each stage from its own file") {
    const ShaderFiles files;
    const ShaderRegistry registry;
    constexpr auto vertex = "void main() { gl_Position = vec4(1.0); }";
    constexpr auto fragment = "layout(location = 0) out vec4 color; void main() { color = vec4(1.0); }";
    write_text(files.root / "example.vert", vertex);
    write_text(files.root / "example.frag", fragment);

    const auto fs = termin::TcShaderRead::read(
        tgfx::register_builtin_fragment_shader("example.frag", "Fragment", "test-builtin-fs"));
    REQUIRE(fs && fs->fragment_source);
    CHECK(fs->vertex_source == nullptr);
    CHECK_EQ(std::string(fs->fragment_source), fragment);

    const auto pair = termin::TcShaderRead::read(tgfx::register_builtin_vertex_fragment_shader(
        "example.vert", "example.frag", "Pair", "test-builtin-vsfs"));
    REQUIRE(pair && pair->vertex_source && pair->fragment_source);
    CHECK_EQ(std::string(pair->vertex_source), vertex);
    CHECK_EQ(std::string(pair->fragment_source), fragment);
}

TEST_CASE("catalog registration fills a declaration once and retains a single owner") {
    const ShaderFiles files;
    const ShaderRegistry registry;
    write_text(files.root / "engine-shader-catalog.json", R"({"version":1,"shaders":[
        {"uuid":"test-catalog-fragment","name":"Fragment","language":"glsl",
         "stages":{"fragment":{"path":"fragment.glsl","entry":"main"}}}
    ]})");
    constexpr auto fragment = "void main() {}";
    write_text(files.root / "fragment.glsl", fragment);

    constexpr auto uuid = "test-catalog-fragment";
    auto declaration = termin::TcShader::declare(uuid);
    REQUIRE(declaration.is_valid());
    REQUIRE_FALSE(declaration.read());
    const auto handle = tgfx::register_builtin_shader_from_catalog(uuid);
    REQUIRE(tc_shader_handle_eq(declaration.handle, handle));
    declaration = {};
    CHECK_EQ(tc_shader_owner_count(handle), 1u);
    CHECK(tc_shader_handle_eq(tgfx::register_builtin_shader_from_catalog(uuid), handle));
    CHECK_EQ(tc_shader_owner_count(handle), 1u);

    const auto shader = termin::TcShaderRead::read(handle);
    REQUIRE(shader && shader->fragment_source);
    CHECK(shader->vertex_source == nullptr);
    CHECK_EQ(std::string(shader->fragment_source), fragment);
    CHECK_EQ(tgfx::load_builtin_shader_stage_source_from_catalog(uuid, "fragment"), fragment);
}

TEST_CASE("catalog registration maps distinct files to their declared stages") {
    const ShaderFiles files;
    const ShaderRegistry registry;
    write_text(files.root / "engine-shader-catalog.json", R"({"version":1,"shaders":[
        {"uuid":"test-catalog-vsfs","name":"Pair","language":"glsl","stages":{
            "vertex":{"path":"first.glsl","entry":"main"},
            "fragment":{"path":"second.glsl","entry":"main"}
        }}
    ]})");
    constexpr auto vertex = "void main() { gl_Position = vec4(1.0); }";
    constexpr auto fragment = "void main() {}";
    write_text(files.root / "first.glsl", vertex);
    write_text(files.root / "second.glsl", fragment);

    constexpr auto uuid = "test-catalog-vsfs";
    const auto shader = termin::TcShaderRead::read(tgfx::register_builtin_shader_from_catalog(uuid));
    REQUIRE(shader && shader->vertex_source && shader->fragment_source);
    CHECK_EQ(std::string(shader->vertex_source), vertex);
    CHECK_EQ(std::string(shader->fragment_source), fragment);
    CHECK_EQ(tgfx::load_builtin_shader_stage_source_from_catalog(uuid, "vertex"), vertex);
}

TEST_CASE("concurrent artifact-only catalog loads share the initial mesh contract") {
    const ShaderRegistry registry;
    std::barrier both_loading(2);
    tgfx::set_builtin_shader_read_callback([&](std::string_view path, std::string& text) {
        if (!path.ends_with("engine-shader-catalog.json"))
            return false;
        // Both readers have missed the registry before either can publish.
        both_loading.arrive_and_wait();
        text = R"({"version":1,"shaders":[{
            "uuid":"catalog-no-source","name":"NoSource","language":"slang",
            "stages":{
                "vertex":{"path":"absent.vert.slang","entry":"vs",
                          "inputs":[{"semantic":"position","type":"float3"}]},
                "fragment":{"path":"absent.frag.slang","entry":"fs"}
            }
        }]})";
        return true;
    });
    const auto load = [] { return tgfx::register_builtin_shader_from_catalog("catalog-no-source"); };
    tc_shader_handle first{};
    std::thread worker([&] { first = load(); });
    const auto second = load();
    worker.join();
    tgfx::set_builtin_shader_read_callback({});

    REQUIRE(!tc_shader_handle_is_invalid(first));
    REQUIRE(tc_shader_handle_eq(first, second));
    const auto shader = termin::TcShaderRead::read(first);
    REQUIRE(shader.get() != nullptr);
    CHECK(shader->version == 1);
    tc_shader_contract_view contract{};
    REQUIRE(tc_shader_get_contract_view(shader.get(), &contract));
    REQUIRE(contract.vertex_input_count == 1);
    CHECK(std::strcmp(contract.vertex_inputs[0].semantic, "position") == 0);
}

TEST_CASE("shader layout sidecar attaches reflected constant buffer fields") {
    const ShaderFiles files;
    const ShaderRegistry registry;
    write_text(files.root / "engine-shader-catalog.json", R"({"version":1,"shaders":[
        {"uuid":"test-sidecar-fragment","name":"TestSidecarFragmentFS","language":"slang",
         "stages":{"fragment":{"path":"fragment.slang","entry":"fs_main"}}}
    ]})");
    write_text(files.root / "fragment.slang", "[shader(\"fragment\")] void fs_main() {}");
    termin::TcShaderEdit edit(tgfx::register_builtin_shader_from_catalog("test-sidecar-fragment"));
    const auto contract = load_fragment_layout(edit.get(), files.root, R"({
        "version":1, "language":"slang", "target":"opengl", "stage":"fragment",
        "resources":[
            {"name":"u_params", "kind":"constant_buffer", "scope":"unscoped",
             "set":0, "binding":0, "stage_mask":2, "size":16,
             "fields":[{"name":"threshold", "type":"Float", "offset":0, "size":4}]},
            {"name":"u_texture", "kind":"texture", "scope":"transient",
             "set":0, "binding":32, "stage_mask":2, "size":0}
        ]
    })");

    const auto& params = check_resource(contract, "u_params", TC_SHADER_RESOURCE_CONSTANT_BUFFER,
                                         TC_SHADER_RESOURCE_SCOPE_UNSCOPED);
    CHECK_EQ(params.size, 16u);
    REQUIRE_EQ(params.field_count, 1u);
    CHECK(std::strcmp(params.fields[0].name, "threshold") == 0);
    check_resource(contract, "u_texture", TC_SHADER_RESOURCE_TEXTURE, TC_SHADER_RESOURCE_SCOPE_TRANSIENT);
    REQUIRE(tc_shader_find_resource_binding(edit.get(), "u_texture") != nullptr);
}

TEST_CASE("built-in tonemap sidecar distinguishes pass parameters from transient textures") {
    const ShaderFiles files;
    const ShaderRegistry registry;
    termin::TcShaderEdit edit(tgfx::register_builtin_shader_from_catalog("termin-engine-tonemap"));
    const auto contract = load_fragment_layout(edit.get(), files.root, R"({
        "version":1, "language":"slang", "target":"opengl", "stage":"fragment",
        "resources":[
            {"name":"u_params", "kind":"constant_buffer", "scope":"pass",
             "set":0, "binding":20, "stage_mask":2, "size":16},
            {"name":"u_scene_color", "kind":"texture", "scope":"transient",
             "set":0, "binding":32, "stage_mask":2, "size":0}
        ]
    })");

    check_resource(contract, "u_params", TC_SHADER_RESOURCE_CONSTANT_BUFFER, TC_SHADER_RESOURCE_SCOPE_PASS);
    check_resource(contract, "u_scene_color", TC_SHADER_RESOURCE_TEXTURE, TC_SHADER_RESOURCE_SCOPE_TRANSIENT);
    REQUIRE(tc_shader_find_resource_binding(edit.get(), "u_scene_color") != nullptr);
}

TEST_CASE("catalog lookup requires a manifest entry even when a matching file exists") {
    const ShaderFiles files;
    const ShaderRegistry registry;
    write_text(files.root / "test-convention-vsfs.slang", "[shader(\"fragment\")] void fs_main() {}");
    write_text(files.root / "test-convention-stage.frag.slang", "[shader(\"fragment\")] void fs_main() {}");
    write_text(files.root / "test-convention-program.shader", "@program TestConventionProgram\n");

    CHECK(tc_shader_handle_is_invalid(tgfx::register_builtin_shader_from_catalog("test-convention-vsfs")));
    CHECK(tgfx::load_builtin_shader_stage_source_from_catalog("test-convention-stage", "fragment").empty());
    CHECK(tgfx::load_builtin_shader_program_from_catalog("test-convention-program").source.empty());

    write_text(files.root / "engine-shader-catalog.json", R"({"version":1,"shaders":[
        {"uuid":"test-program","name":"Example","language":"shader","program":{"path":"test-convention-program.shader"}}
    ]})");
    const auto program = tgfx::load_builtin_shader_program_from_catalog("test-program");
    CHECK_EQ(program.name, "Example");
    CHECK_EQ(program.source, "@program TestConventionProgram\n");
}

TEST_CASE("live shader registrations match the stages and entry points declared by the catalog") {
    const ShaderRegistry registry;
    const auto catalog = nos::json::parse(tgfx::load_builtin_shader_source("engine-shader-catalog.json", "catalog"));
    const auto& shaders = catalog.at("shaders").as_list_except();
    REQUIRE(!shaders.empty());
    for (const auto& entry : shaders) {
        const auto& uuid = entry.at("uuid").as_string_except();
        if (entry.contains("program")) {
            const auto program = tgfx::load_builtin_shader_program_from_catalog(uuid.c_str());
            CHECK_EQ(program.name, entry.at("name").as_string_except());
            REQUIRE(!program.source.empty());
            continue;
        }
        const auto& stages = entry.at("stages");
        if (!stages.contains("fragment")) {
            // Standalone stages such as the fullscreen vertex are consumed by other programs.
            for (const auto& [stage, descriptor] : stages.as_dict()) {
                const auto metadata = tgfx::load_builtin_shader_stage_metadata_from_catalog(uuid.c_str(), stage.c_str());
                CHECK_EQ(metadata.entry_point, descriptor.at("entry").as_string_except());
                CHECK_EQ(metadata.path, descriptor.at("path").as_string_except());
                REQUIRE(!tgfx::load_builtin_shader_stage_source_from_catalog(uuid.c_str(), stage.c_str()).empty());
            }
            continue;
        }
        const auto handle = tgfx::register_builtin_shader_from_catalog(uuid.c_str());
        const auto shader = termin::TcShaderRead::read(handle);
        if (!shader)
            FAIL("Failed to register " + uuid);
        CHECK_EQ(std::string(shader->uuid), uuid);
        REQUIRE(shader->name != nullptr);
        CHECK_EQ(std::string(shader->name), entry.at("name").as_string_except());
        const auto check_stage = [&](const char* stage, const char* source, const char* entry_point) {
            if (stages.contains(stage) != (source != nullptr))
                FAIL(uuid + " has unexpected " + stage + " stage availability");
            if (source) {
                REQUIRE(entry_point != nullptr);
                CHECK_EQ(std::string(entry_point), stages.at(stage).at("entry").as_string_except());
            }
        };
        check_stage("vertex", shader->vertex_source, shader->vertex_entry);
        check_stage("fragment", shader->fragment_source, shader->fragment_entry);
        CHECK(!tc_shader_has_resource_layout(shader.get()));

        tc_shader_contract_view contract{};
        const bool declares_inputs = stages.contains("vertex") && stages.at("vertex").contains("inputs");
        REQUIRE(tc_shader_get_contract_view(shader.get(), &contract) == declares_inputs);
        if (!declares_inputs)
            continue;
        CHECK(contract.resource_count == 0);
        const auto inputs = termin::slang_vertex_inputs(shader->vertex_source, shader->vertex_entry);
        REQUIRE(!inputs.empty());
        REQUIRE_EQ(contract.vertex_input_count, inputs.size());
        for (size_t i = 0; i < inputs.size(); ++i) {
            CHECK(std::strcmp(contract.vertex_inputs[i].semantic, inputs[i].semantic) == 0);
            CHECK(contract.vertex_inputs[i].type == inputs[i].type);
            CHECK(contract.vertex_inputs[i].required);
        }
    }
    // Voxel display needs its mesh contract before a GPU artifact is loaded.
    const auto voxel = termin::TcShaderRead::read(tc_shader_find("termin-engine-voxel-display"));
    tc_shader_contract_view contract{};
    REQUIRE(voxel && tc_shader_get_contract_view(voxel.get(), &contract));
    CHECK_EQ(contract.vertex_input_count, 4u);
}

TEST_CASE("Fog passes declare their fullscreen shaders during scene preparation") {
    const ShaderRegistry registry;
    ensure_render_passes();
    const auto check = [](const termin::FogCompositionPass& pass, const char* uuid) {
        tgfx::PipelineCacheKeyState target;
        target.color_formats[0] = tgfx::PixelFormat::RGBA16F;
        std::vector<termin::ScenePipelineUsage> usages;
        termin::ScenePipelineSelection selection{target, usages};
        size_t emitted = 0;
        auto collect = [&](termin::TcShader shader) {
            REQUIRE(shader.is_valid());
            CHECK_EQ(shader.uuid(), std::string(uuid));
            ++emitted;
        };
        pass.collect_scene_shader_usages(TC_SCENE_HANDLE_INVALID, collect);
        pass.collect_scene_render_usages(TC_SCENE_HANDLE_INVALID, collect, &selection);
        CHECK_EQ(emitted, 2u);
        REQUIRE_EQ(usages.size(), 1u);
        CHECK(usages[0].input == termin::ScenePipelineUsage::Input::Fullscreen);
        CHECK(usages[0].state.color_formats[0] == tgfx::PixelFormat::RGBA16F);
        CHECK(usages[0].state.depth_format == tgfx::PixelFormat::Undefined);
        CHECK_FALSE(usages[0].state.blend.enabled);
    };
    {
        termin::HomogeneousFogPass fog;
        fog.linear_depth_res = "linear_depth";
        check(fog, "termin-engine-homogeneous-fog");
        fog.linear_depth_res.clear();
        for (auto samples : {1u, 4u}) {
            tgfx::PipelineCacheKeyState target;
            target.color_formats[0] = tgfx::PixelFormat::RGBA16F;
            target.sample_count = samples;
            std::vector<termin::ScenePipelineUsage> usages;
            termin::ScenePipelineSelection selection{target, usages};
            const auto collect = [samples](termin::TcShader shader) {
                CHECK_EQ(shader.uuid(), std::string(samples == 4 ? "termin-engine-homogeneous-fog-scene-msaa4"
                                                               : "termin-engine-homogeneous-fog-scene"));
            };
            fog.collect_scene_render_usages(TC_SCENE_HANDLE_INVALID, collect, &selection);
            REQUIRE_EQ(usages.size(), 1u);
            CHECK_EQ(usages[0].state.sample_count, samples);
        }
    }
    check(termin::AtmospherePass{}, "termin-engine-atmosphere");
    check(termin::SunlitAtmospherePass{}, "termin-engine-sunlit-atmosphere");
    {
        termin::SunlitAtmospherePass mapped;
        mapped.cloud_shadow_res = "map";
        check(mapped, "termin-engine-sunlit-atmosphere-clouds");
        mapped.half_resolution = true;
        tgfx::PipelineCacheKeyState target;
        target.color_formats[0] = tgfx::PixelFormat::RGBA32F;
        std::vector<termin::ScenePipelineUsage> usages;
        termin::ScenePipelineSelection selection{target, usages};
        mapped.collect_scene_render_usages(TC_SCENE_HANDLE_INVALID, {}, &selection);
        REQUIRE_EQ(usages.size(), 2u);
        CHECK(usages[0].state.color_formats[0] == tgfx::PixelFormat::RGBA16F);
        CHECK(usages[1].state.color_formats[0] == tgfx::PixelFormat::RGBA32F);
        CHECK_EQ(usages[1].shader.uuid(), std::string("termin-engine-atmosphere-reconstruct-clouds"));
        mapped.half_resolution = false;
        mapped.linear_depth_res.clear();
        mapped.atmosphere_res = "surface_medium";
        const auto specs = mapped.get_resource_specs();
        REQUIRE_EQ(specs.size(), 2u);
        for (auto samples : {1u, 4u}) {
            tgfx::PipelineCacheKeyState state;
            state.color_formats[0] = tgfx::PixelFormat::RGBA16F;
            state.sample_count = samples;
            usages.clear();
            termin::ScenePipelineSelection scene_selection{state, usages};
            mapped.collect_scene_render_usages(TC_SCENE_HANDLE_INVALID, {}, &scene_selection);
            REQUIRE_EQ(usages.size(), 1u);
            CHECK_EQ(usages[0].state.sample_count, samples);
            CHECK_EQ(usages[0].shader.uuid(), std::string(samples == 4 ? "termin-engine-sunlit-atmosphere-scene-msaa4"
                                                                       : "termin-engine-sunlit-atmosphere-scene"));
        }
        mapped.linear_depth_res = "linear_depth";
        mapped.atmosphere_res.clear();
        mapped.cloud_shadow_res.clear();
        check(mapped, "termin-engine-sunlit-atmosphere");
    }
}

TEST_CASE("Only the connected Standard Forward consumer declares a cloud map") {
    ensure_render_passes();
    termin::ColorPass color;
    const auto normal = color.material_pass_contract();
    color.cloud_shadow_res = "weather";
    const auto mapped = color.material_pass_contract();
    REQUIRE(normal.surface_consumer);
    REQUIRE(mapped.surface_consumer);
    const auto& original = *normal.surface_consumer;
    const auto& extra = *mapped.surface_consumer;
    CHECK(extra.source_identity != original.source_identity);
    REQUIRE_EQ(extra.resources.size(), original.resources.size() + 2);
    const auto& texture = extra.resources[original.resources.size()];
    CHECK(texture.requirement.name == "cloud_shadow");
    CHECK(texture.requirement.kind == TC_SHADER_RESOURCE_TEXTURE);
    CHECK(texture.owner == termin::MaterialPipelineResourceOwner::Pass);
    const auto& uniform = extra.resources.back();
    CHECK(uniform.requirement.name == "cloud_projection");
    CHECK(uniform.requirement.size == sizeof(termin::CloudProjection));
    CHECK(uniform.owner == termin::MaterialPipelineResourceOwner::Pass);
    color.cloud_shadow_res.clear();
    CHECK(color.material_pass_contract().surface_consumer->source_identity == original.source_identity);
}

TEST_CASE("Sunlit atmosphere accounts for every sampled image in the selected profile") {
    using Pass = termin::SunlitAtmospherePass;
    tgfx::BackendCapabilities caps;
    caps.backend = tgfx::BackendType::Vulkan;
    caps.max_texture_units = 32;
    caps.max_fragment_texture_units = 19;
    CHECK(Pass::supports_profile(caps));
    caps.max_fragment_texture_units = 18;
    CHECK_FALSE(Pass::supports_profile(caps));
    caps.max_fragment_texture_units = 32;
    caps.max_texture_units = 18;
    CHECK_FALSE(Pass::supports_profile(caps));
    caps.max_texture_units = 32;
    caps.max_shadow_maps = 8;
    CHECK_FALSE(Pass::supports_profile(caps));
    caps.backend = tgfx::BackendType::OpenGL;
    caps.shader_artifact_target = tgfx::ShaderArtifactTarget::OpenGL330;
    caps.max_fragment_texture_units = 11;
    CHECK(Pass::supports_profile(caps));
    caps.max_fragment_texture_units = 10;
    CHECK_FALSE(Pass::supports_profile(caps));
}

TEST_CASE("Bloom prepares distinct fullscreen programs with internal and composite attachments") {
    const ShaderRegistry registry;
    ensure_render_passes();
    for (int levels : {1, 5}) {
        termin::BloomPass pass;
        pass.mip_levels = levels;
        tgfx::PipelineCacheKeyState output;
        output.color_formats[0] = tgfx::PixelFormat::RGBA8_UNorm;
        std::vector<termin::ScenePipelineUsage> usages;
        termin::ScenePipelineSelection selection{output, usages};
        for (int visit = 0; visit < 2; ++visit) {
            size_t emitted = 0;
            pass.collect_scene_render_usages(TC_SCENE_HANDLE_INVALID, [&](termin::TcShader shader) {
                CHECK(shader.is_valid());
                ++emitted;
            }, &selection);
            CHECK_EQ(emitted, levels == 1 ? 4u : 5u);
            REQUIRE_EQ(usages.size(), emitted);
        }
        for (const auto& usage : usages) {
            const auto& key = usage.state;
            CHECK(usage.input == termin::ScenePipelineUsage::Input::Fullscreen);
            CHECK(key.depth_format == tgfx::PixelFormat::Undefined);
            CHECK_FALSE(key.depth_stencil.depth_test);
            CHECK_FALSE(key.depth_stencil.depth_write);
            CHECK(key.raster.cull == tgfx::CullMode::None);
            REQUIRE_EQ(key.vertex_layouts.size(), 1u);
            CHECK_EQ(key.vertex_layouts[0].stride, 4u * sizeof(float));
            const auto shader = usage.shader.read();
            REQUIRE(shader.get() != nullptr);
            const bool composite = std::string_view(shader->name) == "BloomCompositeFS";
            CHECK(key.color_formats[0] == (composite ? tgfx::PixelFormat::RGBA8_UNorm : tgfx::PixelFormat::RGBA16F));
        }
    }
}

TEST_CASE("skybox scene preparation reuses a publication and refreshes the authored layout") {
    const ShaderRegistry registry;
    ensure_render_passes();
    const auto prepare = [] {
        termin::SkyBoxPass pass;
        termin::TcShaderRead result;
        pass.collect_scene_shader_usages(TC_SCENE_HANDLE_INVALID, [&](termin::TcShader shader) {
            result = shader.read();
        });
        return result;
    };
    {
        const auto first = prepare();
        REQUIRE(first.get() != nullptr);
        CHECK(first->language == TC_SHADER_LANGUAGE_SLANG);
        REQUIRE(first->material_ubo_entries != nullptr);
        const auto check_property = [&](std::string_view name, std::string_view type) {
            const auto* begin = first->material_ubo_entries;
            const auto* end = begin + first->material_ubo_entry_count;
            const auto* entry = std::find_if(begin, end, [&](const auto& e) { return e.name == name; });
            if (entry == end || entry->property_type != type)
                FAIL("Unexpected skybox material property: " + std::string(name));
        };
        check_property("u_inv_view_projection", "Mat4");
        check_property("u_skybox_type", "Int");
        check_property("u_skybox_color", "SrgbColor");
        check_property("u_skybox_top_color", "SrgbColor");
        check_property("u_skybox_horizon_color", "SrgbColor");
        check_property("u_skybox_bottom_color", "SrgbColor");
        check_property("u_skybox_top_exponent", "Float");
        check_property("u_skybox_bottom_exponent", "Float");
        const auto repeated = prepare();
        CHECK_EQ(repeated.get(), first.get());

        // Publish a smaller layout without depending on the real shader's implementation.
        tgfx::set_builtin_shader_read_callback([](std::string_view path, std::string& text) {
            if (!path.ends_with("termin-engine-skybox.shader"))
                return false;
            text = R"(@program Skybox
@language slang
@phase opaque
@property Mat4 transform
@stage vertex
[shader("vertex")] float4 main(float4 p : POSITION) : SV_Position { return mul(material.transform, p); }
@endstage
@stage fragment
[shader("fragment")] float4 main() : SV_Target0 { return float4(1.0); }
@endstage
@endphase
)";
            return true;
        });
        const auto changed = prepare();
        tgfx::set_builtin_shader_read_callback({});
        REQUIRE(changed.get() != nullptr);
        CHECK(changed->version > first->version);
        CHECK_EQ(changed->material_ubo_entry_count, 1u);
        CHECK(changed->material_ubo_block_size < first->material_ubo_block_size);
        const auto restored = prepare();
        REQUIRE(restored.get() != nullptr);
        CHECK_EQ(restored->material_ubo_block_size, first->material_ubo_block_size);
        const auto reused = prepare();
        CHECK_EQ(reused.get(), restored.get());
    }
}

TEST_CASE("stdlib normal debug material shaders use standard material fragment semantics") {
    const auto shader_root = repo_root_from_test_file() / "engine/termin-stdlib/python/termin/stdlib/resources/shaders";

    const std::string normal_color = read_text(shader_root / "SlangNormalColor.shader");
    CHECK(normal_color.find("world_pos : TEXCOORD0") != std::string::npos);
    CHECK(normal_color.find("normal_world : TEXCOORD1") != std::string::npos);
    CHECK(normal_color.find("normal_world : NORMAL") == std::string::npos);

    const std::string textured_normal = read_text(shader_root / "SlangTexturedNormal.shader");
    CHECK(textured_normal.find("world_pos : TEXCOORD0") != std::string::npos);
    CHECK(textured_normal.find("normal_world : TEXCOORD1") != std::string::npos);
    CHECK(textured_normal.find("uv : TEXCOORD2") != std::string::npos);
    CHECK(textured_normal.find("normal_world : NORMAL") == std::string::npos);
}

TEST_CASE("shared modular skinned transform owns the bone resource") {
    const std::filesystem::path shader_root =
        repo_root_from_test_file() / "graphics" / "termin-graphics" / "resources" / "builtin_shaders";
    const std::string source = read_text(shader_root / "termin_vertex_transform.slang");

    CHECK(source.find("import termin_prelude;") != std::string::npos);
    CHECK(source.find("[[TerminScope(\"draw\")]]") != std::string::npos);
    CHECK(source.find("ConstantBuffer<TerminBoneBlock> bone_block;") != std::string::npos);
    CHECK(source.find("termin_skinned_world_vertex") != std::string::npos);
    CHECK(source.find("termin_skinned_world_position_normal") != std::string::npos);
}

TEST_CASE("modular foliage shadow transform shares placement and motion with other passes") {
    const std::filesystem::path shader_root =
        repo_root_from_test_file() / "graphics" / "termin-graphics" / "resources" / "builtin_shaders";
    const std::string source = read_text(shader_root / "termin_shadow_foliage_transform.slang");

    CHECK(source.find("import termin_foliage_material_transform;") != std::string::npos);
    CHECK(source.find("return termin_foliage_world_position(position, instance_id);") != std::string::npos);
    CHECK(source.find("termin_shadow_foliage_world_position") != std::string::npos);
    CHECK(source.find("per_frame") == std::string::npos);
}

TEST_CASE("modular foliage material transform owns instance placement resources") {
    const std::filesystem::path shader_root =
        repo_root_from_test_file() / "graphics" / "termin-graphics" / "resources" / "builtin_shaders";
    const std::string source = read_text(shader_root / "termin_foliage_material_transform.slang");

    CHECK(source.find("ConstantBuffer<FoliagePushData> foliage_draw;") != std::string::npos);
    CHECK(source.find("StructuredBuffer<FoliageInstance> foliage_instances;") != std::string::npos);
    CHECK(source.find("termin_foliage_material_world_vertex") != std::string::npos);
    CHECK(source.find("per_frame") == std::string::npos);
}

TEST_CASE("world tube transform module produces view-independent world semantics") {
    const std::filesystem::path shader_root =
        repo_root_from_test_file() / "graphics" / "termin-graphics" / "resources" / "builtin_shaders";
    const std::string tube_transform = read_text(shader_root / "termin_world_tube_line_transform.slang");

    CHECK(tube_transform.find("TerminWorldVertex termin_world_tube_vertex") != std::string::npos);
    CHECK(tube_transform.find("output.position") != std::string::npos);
    CHECK(tube_transform.find("output.normal") != std::string::npos);
    CHECK(tube_transform.find("uint view_id : SV_ViewID") == std::string::npos);
    CHECK(tube_transform.find("view_projection") == std::string::npos);
}
