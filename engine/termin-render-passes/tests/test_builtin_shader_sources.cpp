#include "guard_main.h"

GUARD_TEST_MAIN();

#include "termin/materials/shader_parser.hpp"
#include "termin/materials/slang_vertex_inputs.hpp"
#include "termin/render/bloom_pass.hpp"
#include "termin/render/builtin_passes.hpp"
#include "termin/render/color_pass.hpp"
#include "termin/render/cloud_shadow_pass.hpp"
#include "termin/render/homogeneous_fog_pass.hpp"
#include "termin/render/atmosphere_pass.hpp"
#include "termin/render/sunlit_atmosphere_pass.hpp"
#include "termin/render/skybox_pass.hpp"
#include "termin/render_passes/bootstrap.hpp"
#include "tgfx2/builtin_shader_sources.hpp"
#include "tgfx2/tc_shader_bridge.hpp"

#include <array>
#include <barrier>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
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
            termin::register_builtin_render_passes();
        });
    }

    void set_builtin_root(const std::filesystem::path& root) {
#ifdef _WIN32
        _putenv_s("TERMIN_BUILTIN_SHADER_ROOT", root.string().c_str());
#else
        setenv("TERMIN_BUILTIN_SHADER_ROOT", root.string().c_str(), 1);
#endif
    }

    void clear_builtin_root() {
#ifdef _WIN32
        _putenv_s("TERMIN_BUILTIN_SHADER_ROOT", "");
#else
        unsetenv("TERMIN_BUILTIN_SHADER_ROOT");
#endif
    }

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

    const tc_shader_resource_requirement* contract_resource(const tc_shader_contract_view& contract, const char* name) {
        for (uint32_t i = 0; i < contract.resource_count; ++i) {
            if (std::strcmp(contract.resources[i].name, name) == 0) {
                return &contract.resources[i];
            }
        }
        return nullptr;
    }

    void
    check_contract_resource(const tc_shader_contract_view& contract, const char* name, uint32_t kind, uint32_t scope) {
        const tc_shader_resource_requirement* resource = contract_resource(contract, name);
        REQUIRE(resource != nullptr);
        CHECK(resource->kind == kind);
        CHECK(resource->scope == scope);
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

TEST_CASE("shadow matrix array uses driver-safe explicit row ABI") {
    const auto root = repo_root_from_test_file() / "graphics/termin-graphics/resources/builtin_shaders";
    const std::string data = read_text(root / "termin_shadow_data.slang");
    const std::string filter = read_text(root / "termin_shadow_filter.slang");
    CHECK(data.find("float4 u_light_space_matrix[MAX_SHADOW_MAPS * 4]") != std::string::npos);
    CHECK(data.find("float4x4 u_light_space_matrix[MAX_SHADOW_MAPS]") == std::string::npos);
    CHECK(filter.find("dot(shadow_block.u_light_space_matrix[row + 0], world)") != std::string::npos);
}

TEST_CASE("shadow helper keeps filtering methods and cascade blending in Slang") {
    const auto root = repo_root_from_test_file() / "graphics/termin-graphics/resources/builtin_shaders";
    const std::string source = read_text(root / "termin_shadows.slang");
    const std::string data = read_text(root / "termin_shadow_data.slang");
    const std::string filter = read_text(root / "termin_shadow_filter.slang");
    CHECK(filter.find("SHADOW_METHOD_HARD") != std::string::npos);
    CHECK(data.find("POISSON_SAMPLE_COUNT = 16") != std::string::npos);
    CHECK(filter.find("visibility / 25.0") != std::string::npos);
    CHECK(filter.find("get_shadow_softness()") != std::string::npos);
    CHECK(source.find("SampleCmpLevelZero") != std::string::npos);
    CHECK(source.find(".SampleCmp(") == std::string::npos);
    CHECK(source.find("get_light_cascade_blend(light_index)") != std::string::npos);
    CHECK(source.find("u_camera_view_depth") != std::string::npos);
    CHECK(source.find("return lerp(primary, secondary, blend)") != std::string::npos);
}

TEST_CASE("built-in fragment shader registration reads source file from resource root") {
    const auto unique = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::filesystem::path root =
        std::filesystem::temp_directory_path() / ("termin-render-passes-builtin-shader-test-" + std::to_string(unique));
    std::filesystem::remove_all(root);

    constexpr const char* kFilename = "termin-engine-tonemap.frag.glsl";
    constexpr const char* kMarker = "TEST_BUILTIN_SHADER_SOURCE_MARKER";
    write_text(root / kFilename,
               "#version 450 core\n"
               "// TEST_BUILTIN_SHADER_SOURCE_MARKER\n"
               "layout(location = 0) out vec4 FragColor;\n"
               "void main() { FragColor = vec4(1.0); }\n");

    set_builtin_root(root);
    tc_shader_init();

    tc_shader_handle handle =
        tgfx::register_builtin_fragment_shader(kFilename, "TestBuiltinShaderFS", "test-builtin-shader-source-uuid");
    REQUIRE(!tc_shader_handle_is_invalid(handle));

    const auto shader_read = termin::TcShaderRead::read(handle);
    const tc_shader* shader = shader_read.get();
    REQUIRE(shader != nullptr);
    REQUIRE(shader->fragment_source != nullptr);
    CHECK(std::strstr(shader->fragment_source, kMarker) != nullptr);

    tc_shader_shutdown();
    clear_builtin_root();
    std::filesystem::remove_all(root);
}

TEST_CASE("built-in vertex-fragment shader registration reads both source files") {
    const auto unique = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::filesystem::path root =
        std::filesystem::temp_directory_path() / ("termin-render-passes-builtin-vsfs-test-" + std::to_string(unique));
    std::filesystem::remove_all(root);

    constexpr const char* kProgramFilename = "termin-engine-shadow.slang";
    constexpr const char* kVertexMarker = "TEST_BUILTIN_VERTEX_SHADER_SOURCE_MARKER";
    constexpr const char* kFragmentMarker = "TEST_BUILTIN_FRAGMENT_SHADER_SOURCE_MARKER";
    write_text(root / kProgramFilename,
               "// TEST_BUILTIN_VERTEX_SHADER_SOURCE_MARKER\n"
               "// TEST_BUILTIN_FRAGMENT_SHADER_SOURCE_MARKER\n"
               "struct In { float3 position : POSITION; };\n"
               "struct Out { float4 position : SV_Position; };\n"
               "[shader(\"vertex\")] Out vs_main(In input) { Out output; output.position = float4(input.position, "
               "1.0); return output; }\n"
               "[shader(\"fragment\")] void fs_main() {}\n");

    set_builtin_root(root);
    tc_shader_init();

    tc_shader_handle handle = tgfx::register_builtin_vertex_fragment_shader(
        kProgramFilename, kProgramFilename, "TestBuiltinShaderVSFS", "test-builtin-vsfs-source-uuid");
    REQUIRE(!tc_shader_handle_is_invalid(handle));

    const auto shader_read = termin::TcShaderRead::read(handle);
    const tc_shader* shader = shader_read.get();
    REQUIRE(shader != nullptr);
    REQUIRE(shader->vertex_source != nullptr);
    REQUIRE(shader->fragment_source != nullptr);
    CHECK(std::strstr(shader->vertex_source, kVertexMarker) != nullptr);
    CHECK(std::strstr(shader->fragment_source, kFragmentMarker) != nullptr);

    tc_shader_shutdown();
    clear_builtin_root();
    std::filesystem::remove_all(root);
}

TEST_CASE("built-in shader catalog registration resolves fragment-only entry by uuid") {
    const auto unique = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::filesystem::path root = std::filesystem::temp_directory_path() /
                                       ("termin-render-passes-catalog-fragment-test-" + std::to_string(unique));
    std::filesystem::remove_all(root);

    write_text(root / "engine-shader-catalog.json",
               R"({
  "version": 1,
  "shaders": [
    {
      "uuid": "test-catalog-fragment",
      "name": "TestCatalogFragmentFS",
      "language": "glsl",
      "stages": {
        "fragment": {"path": "catalog-fragment-source.frag.glsl", "entry": "main"}
      }
    }
  ]
})");
    write_text(root / "catalog-fragment-source.frag.glsl",
               "#version 450 core\n"
               "// TEST_CATALOG_FRAGMENT_MARKER\n"
               "layout(location = 0) out vec4 FragColor;\n"
               "void main() { FragColor = vec4(1.0); }\n");

    set_builtin_root(root);
    tc_shader_init();

    auto declaration = termin::TcShader::declare("test-catalog-fragment");
    REQUIRE(declaration.is_valid());
    REQUIRE_FALSE(declaration.read());
    tc_shader_handle handle = tgfx::register_builtin_shader_from_catalog("test-catalog-fragment");
    CHECK(tc_shader_handle_eq(declaration.handle, handle));
    declaration = {};
    CHECK(tc_shader_owner_count(handle) == 1u);
    CHECK(tc_shader_handle_eq(tgfx::register_builtin_shader_from_catalog("test-catalog-fragment"), handle));
    CHECK(tc_shader_owner_count(handle) == 1u);
    REQUIRE(!tc_shader_handle_is_invalid(handle));

    const auto shader_read = termin::TcShaderRead::read(handle);
    const tc_shader* shader = shader_read.get();
    REQUIRE(shader != nullptr);
    CHECK(shader->vertex_source == nullptr);
    REQUIRE(shader->fragment_source != nullptr);
    CHECK(std::strstr(shader->fragment_source, "TEST_CATALOG_FRAGMENT_MARKER") != nullptr);
    CHECK(std::strcmp(shader->name, "TestCatalogFragmentFS") == 0);

    tc_shader_contract_view contract{};
    CHECK(!tc_shader_get_contract_view(shader, &contract));
    CHECK(!tc_shader_has_resource_layout(shader));

    tc_shader_shutdown();
    clear_builtin_root();
    std::filesystem::remove_all(root);
}

TEST_CASE("built-in shader catalog registration resolves vertex-fragment entry by uuid") {
    const auto unique = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::filesystem::path root =
        std::filesystem::temp_directory_path() / ("termin-render-passes-catalog-vsfs-test-" + std::to_string(unique));
    std::filesystem::remove_all(root);

    write_text(root / "engine-shader-catalog.json",
               R"({
  "version": 1,
  "shaders": [
    {
      "uuid": "test-catalog-vsfs",
      "name": "TestCatalogVSFS",
      "language": "glsl",
      "stages": {
        "vertex": {
          "path": "test-catalog.vert.glsl", "entry": "main"
        },
        "fragment": {"path": "test-catalog.frag.glsl", "entry": "main"}
      }
    }
  ]
})");
    write_text(root / "test-catalog.vert.glsl",
               "#version 450 core\n"
               "// TEST_CATALOG_VERTEX_MARKER\n"
               "layout(location = 0) in vec3 a_position;\n"
               "void main() { gl_Position = vec4(a_position, 1.0); }\n");
    write_text(root / "test-catalog.frag.glsl",
               "#version 450 core\n"
               "// TEST_CATALOG_FRAGMENT_MARKER\n"
               "void main() {}\n");

    set_builtin_root(root);
    tc_shader_init();

    tc_shader_handle handle = tgfx::register_builtin_shader_from_catalog("test-catalog-vsfs");
    REQUIRE(!tc_shader_handle_is_invalid(handle));

    const auto shader_read = termin::TcShaderRead::read(handle);
    const tc_shader* shader = shader_read.get();
    REQUIRE(shader != nullptr);
    REQUIRE(shader->vertex_source != nullptr);
    REQUIRE(shader->fragment_source != nullptr);
    CHECK(std::strstr(shader->vertex_source, "TEST_CATALOG_VERTEX_MARKER") != nullptr);
    CHECK(std::strstr(shader->fragment_source, "TEST_CATALOG_FRAGMENT_MARKER") != nullptr);
    CHECK(std::strcmp(shader->name, "TestCatalogVSFS") == 0);

    tc_shader_contract_view contract{};
    CHECK(!tc_shader_get_contract_view(shader, &contract));
    CHECK(!tc_shader_has_resource_layout(shader));

    tc_shader_shutdown();
    clear_builtin_root();
    std::filesystem::remove_all(root);
}

TEST_CASE("concurrent artifact-only catalog loads share the initial mesh contract") {
    tc_shader_init();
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
    tc_shader_shutdown();
}

TEST_CASE("shader layout sidecar attaches reflected shader contract") {
    const auto unique = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::filesystem::path root = std::filesystem::temp_directory_path() /
                                       ("termin-render-passes-sidecar-contract-test-" + std::to_string(unique));
    const std::filesystem::path artifact_root = root / "artifacts";
    std::filesystem::remove_all(root);

    write_text(root / "engine-shader-catalog.json",
               R"({
  "version": 1,
  "shaders": [
    {
      "uuid": "test-sidecar-fragment",
      "name": "TestSidecarFragmentFS",
      "language": "slang",
      "stages": {
        "fragment": {
          "path": "sidecar-fragment-source.frag.slang",
          "entry": "fs_main"
        }
      }
    }
  ]
})");
    write_text(root / "sidecar-fragment-source.frag.slang",
               "// TEST_SIDECAR_FRAGMENT_MARKER\n"
               "struct In { float2 uv : TEXCOORD0; };\n"
               "[shader(\"fragment\")] float4 fs_main(In input) : SV_Target0 { return float4(input.uv, 0.0, 1.0); }\n");

    const std::filesystem::path artifact = artifact_root / "shaders" / "opengl" / "test-sidecar-fragment.frag.glsl";
    write_text(artifact,
               "#version 450 core\n"
               "// TEST_SIDECAR_ARTIFACT_MARKER\n");
    write_text(std::filesystem::path(artifact.string() + ".layout.json"),
               R"({
  "version": 1,
  "language": "slang",
  "target": "opengl",
  "stage": "fragment",
  "resources": [
    {
      "name": "u_params",
      "kind": "constant_buffer",
      "scope": "unscoped",
      "set": 0,
      "binding": 0,
      "stage_mask": 2,
      "size": 16,
      "fields": [
        {"name": "threshold", "type": "Float", "offset": 0, "size": 4}
      ]
    },
    {
      "name": "u_texture",
      "kind": "texture",
      "scope": "transient",
      "set": 0,
      "binding": 32,
      "stage_mask": 2,
      "size": 0
    }
  ]
})");

    set_builtin_root(root);
    termin::tgfx2_set_shader_artifact_root(artifact_root.string().c_str());
    termin::tgfx2_set_shader_dev_compile_enabled(false);
    tc_shader_init();

    tc_shader_handle handle = tgfx::register_builtin_shader_from_catalog("test-sidecar-fragment");
    REQUIRE(!tc_shader_handle_is_invalid(handle));
    termin::TcShaderEdit edit(handle);
    tc_shader* shader = edit.get();
    REQUIRE(shader != nullptr);

    tc_shader_contract_view before{};
    CHECK(!tc_shader_get_contract_view(shader, &before));
    CHECK(!tc_shader_has_resource_layout(shader));

    std::vector<uint8_t> artifact_bytes;
    REQUIRE(termin::tgfx2_load_or_compile_shader_artifact_for_backend(
        shader, tgfx::BackendType::OpenGL, tgfx::ShaderStage::Fragment, artifact_bytes));
    REQUIRE(!artifact_bytes.empty());
    CHECK(tc_shader_has_resource_layout(shader));

    tc_shader_contract_view contract{};
    REQUIRE(tc_shader_get_contract_view(shader, &contract));
    CHECK(contract.source_kind == TC_SHADER_CONTRACT_SOURCE_REFLECTION);
    CHECK(contract.vertex_input_count == 0);
    check_contract_resource(
        contract, "u_params", TC_SHADER_RESOURCE_CONSTANT_BUFFER, TC_SHADER_RESOURCE_SCOPE_UNSCOPED);
    const tc_shader_resource_requirement* params = contract_resource(contract, "u_params");
    REQUIRE(params != nullptr);
    CHECK(params->size == 16);
    REQUIRE(params->field_count == 1);
    CHECK(std::strcmp(params->fields[0].name, "threshold") == 0);
    check_contract_resource(contract, "u_texture", TC_SHADER_RESOURCE_TEXTURE, TC_SHADER_RESOURCE_SCOPE_TRANSIENT);
    REQUIRE(tc_shader_find_resource_binding(shader, "u_texture") != nullptr);

    tc_shader_shutdown();
    termin::tgfx2_set_shader_artifact_root("");
    clear_builtin_root();
    std::filesystem::remove_all(root);
}

TEST_CASE("real built-in shader artifact sidecar exposes reflected shader contract") {
    const auto unique = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::filesystem::path root = std::filesystem::temp_directory_path() /
                                       ("termin-render-passes-real-builtin-contract-test-" + std::to_string(unique));
    const std::filesystem::path artifact_root = root / "artifacts";
    std::filesystem::remove_all(root);

    const std::filesystem::path artifact = artifact_root / "shaders" / "opengl" / "termin-engine-tonemap.frag.glsl";
    write_text(artifact,
               "#version 450 core\n"
               "// TEST_REAL_BUILTIN_TONEMAP_ARTIFACT\n");
    write_text(std::filesystem::path(artifact.string() + ".layout.json"),
               R"({
  "version": 1,
  "language": "slang",
  "target": "opengl",
  "stage": "fragment",
  "resources": [
    {
      "name": "u_params",
      "kind": "constant_buffer",
      "scope": "pass",
      "set": 0,
      "binding": 20,
      "stage_mask": 2,
      "size": 16
    },
    {
      "name": "u_scene_color",
      "kind": "texture",
      "scope": "transient",
      "set": 0,
      "binding": 32,
      "stage_mask": 2,
      "size": 0
    }
  ]
})");

    clear_builtin_root();
    termin::tgfx2_set_shader_artifact_root(artifact_root.string().c_str());
    termin::tgfx2_set_shader_dev_compile_enabled(false);
    tc_shader_init();

    tc_shader_handle handle = tgfx::register_builtin_shader_from_catalog("termin-engine-tonemap");
    REQUIRE(!tc_shader_handle_is_invalid(handle));
    termin::TcShaderEdit edit(handle);
    tc_shader* shader = edit.get();
    REQUIRE(shader != nullptr);
    CHECK(std::strcmp(shader->uuid, "termin-engine-tonemap") == 0);
    REQUIRE(shader->fragment_source != nullptr);

    tc_shader_contract_view before{};
    CHECK(!tc_shader_get_contract_view(shader, &before));
    CHECK(!tc_shader_has_resource_layout(shader));

    std::vector<uint8_t> artifact_bytes;
    REQUIRE(termin::tgfx2_load_or_compile_shader_artifact_for_backend(
        shader, tgfx::BackendType::OpenGL, tgfx::ShaderStage::Fragment, artifact_bytes));
    REQUIRE(!artifact_bytes.empty());
    CHECK(tc_shader_has_resource_layout(shader));

    tc_shader_contract_view contract{};
    REQUIRE(tc_shader_get_contract_view(shader, &contract));
    CHECK(contract.source_kind == TC_SHADER_CONTRACT_SOURCE_REFLECTION);
    CHECK(contract.vertex_input_count == 0);
    check_contract_resource(contract, "u_params", TC_SHADER_RESOURCE_CONSTANT_BUFFER, TC_SHADER_RESOURCE_SCOPE_PASS);
    check_contract_resource(contract, "u_scene_color", TC_SHADER_RESOURCE_TEXTURE, TC_SHADER_RESOURCE_SCOPE_TRANSIENT);
    REQUIRE(tc_shader_find_resource_binding(shader, "u_scene_color") != nullptr);

    tc_shader_shutdown();
    termin::tgfx2_set_shader_artifact_root("");
    clear_builtin_root();
    std::filesystem::remove_all(root);
}

TEST_CASE("built-in shader catalog resolves shader program source by uuid") {
    const auto unique = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::filesystem::path root = std::filesystem::temp_directory_path() /
                                       ("termin-render-passes-catalog-program-test-" + std::to_string(unique));
    std::filesystem::remove_all(root);

    write_text(root / "engine-shader-catalog.json",
               R"({
  "version": 1,
  "shaders": [
    {
      "uuid": "test-catalog-program",
      "name": "TestCatalogProgram",
      "language": "shader",
      "program": {"path": "catalog-program-source.shader"}
    }
  ]
})");
    write_text(root / "catalog-program-source.shader",
               "@program TestCatalogProgram\n"
               "// TEST_CATALOG_PROGRAM_MARKER\n");

    set_builtin_root(root);

    tgfx::BuiltinShaderProgramSource program = tgfx::load_builtin_shader_program_from_catalog("test-catalog-program");
    CHECK(program.name == "TestCatalogProgram");
    REQUIRE(!program.source.empty());
    CHECK(program.source.find("TEST_CATALOG_PROGRAM_MARKER") != std::string::npos);

    clear_builtin_root();
    std::filesystem::remove_all(root);
}

TEST_CASE("built-in shader lookup rejects canonical files without catalog manifest") {
    const auto unique = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::filesystem::path root = std::filesystem::temp_directory_path() /
                                       ("termin-render-passes-convention-shader-test-" + std::to_string(unique));
    std::filesystem::remove_all(root);

    write_text(root / "test-convention-vsfs.slang",
               "// TEST_CONVENTION_VSFS_MARKER\n"
               "struct In { float3 position : POSITION; };\n"
               "struct Out { float4 position : SV_Position; };\n"
               "[shader(\"vertex\")] Out vs_main(In input) { Out output; output.position = float4(input.position, "
               "1.0); return output; }\n"
               "[shader(\"fragment\")] float4 fs_main() : SV_Target0 { return float4(1.0); }\n");
    write_text(root / "test-convention-stage.frag.slang",
               "// TEST_CONVENTION_FRAGMENT_STAGE_MARKER\n"
               "[shader(\"fragment\")] float4 fs_main() : SV_Target0 { return float4(1.0); }\n");
    write_text(root / "test-convention-program.shader",
               "@program TestConventionProgram\n"
               "// TEST_CONVENTION_PROGRAM_MARKER\n");

    set_builtin_root(root);
    tc_shader_init();

    tc_shader_handle handle = tgfx::register_builtin_shader_from_catalog("test-convention-vsfs");
    CHECK(tc_shader_handle_is_invalid(handle));

    std::string fragment_stage =
        tgfx::load_builtin_shader_stage_source_from_catalog("test-convention-stage", "fragment");
    CHECK(fragment_stage.empty());

    tgfx::BuiltinShaderProgramSource program =
        tgfx::load_builtin_shader_program_from_catalog("test-convention-program");
    CHECK(program.name.empty());
    CHECK(program.source.empty());

    tc_shader_shutdown();
    clear_builtin_root();
    std::filesystem::remove_all(root);
}

TEST_CASE("engine shader descriptors resolve through the catalog manifest") {
    const auto unique = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::filesystem::path root = std::filesystem::temp_directory_path() /
                                       ("termin-render-passes-typed-engine-shader-test-" + std::to_string(unique));
    std::filesystem::remove_all(root);

    write_text(root / "engine-shader-catalog.json",
               R"({"version":1,"shaders":[
          {"uuid":"termin-engine-fsq","name":"FullscreenQuadEngineVS","language":"slang","stages":{"vertex":{"path":"termin-engine-fsq.vert.slang","entry":"vs_main"}}},
          {"uuid":"termin-engine-shadow","name":"ShadowEngineVSFS","language":"slang","stages":{"vertex":{"path":"termin-engine-shadow.slang","entry":"vs_main"},"fragment":{"path":"termin-engine-shadow.slang","entry":"fs_main"}}},
          {"uuid":"termin-engine-tonemap","name":"TonemapEngineFS","language":"slang","stages":{"fragment":{"path":"termin-engine-tonemap.frag.slang","entry":"fs_main"}}}
        ]})");

    write_text(root / "termin-engine-fsq.vert.slang",
               "// TYPED_FSQ_MARKER\n"
               "struct In { float3 position : POSITION; float2 uv : TEXCOORD0; };\n"
               "struct Out { float4 position : SV_Position; float2 uv : TEXCOORD0; };\n"
               "[shader(\"vertex\")] Out vs_main(In input) { Out output; output.position = float4(input.position, "
               "1.0); output.uv = input.uv; return output; }\n");
    write_text(root / "termin-engine-shadow.slang",
               "// TYPED_SHADOW_MARKER\n"
               "struct In { float3 position : POSITION; };\n"
               "struct Out { float4 position : SV_Position; };\n"
               "[shader(\"vertex\")] Out vs_main(In input) { Out output; output.position = float4(input.position, "
               "1.0); return output; }\n"
               "[shader(\"fragment\")] void fs_main() {}\n");
    write_text(root / "termin-engine-tonemap.frag.slang",
               "// TYPED_TONEMAP_MARKER\n"
               "struct In { float2 uv : TEXCOORD0; };\n"
               "[shader(\"fragment\")] float4 fs_main(In input) : SV_Target0 { return float4(input.uv, 0.0, 1.0); }\n");

    set_builtin_root(root);
    tc_shader_init();

    std::string fsq_vertex = tgfx::load_builtin_shader_stage_source_from_catalog("termin-engine-fsq", "vertex");
    CHECK(fsq_vertex.find("TYPED_FSQ_MARKER") != std::string::npos);

    tc_shader_handle shadow_handle = tgfx::register_builtin_shader_from_catalog("termin-engine-shadow");
    REQUIRE(!tc_shader_handle_is_invalid(shadow_handle));
    const auto shadow_read = termin::TcShaderRead::read(shadow_handle);
    const tc_shader* shadow = shadow_read.get();
    REQUIRE(shadow != nullptr);
    REQUIRE(shadow->vertex_source != nullptr);
    REQUIRE(shadow->fragment_source != nullptr);
    CHECK(std::strstr(shadow->vertex_source, "TYPED_SHADOW_MARKER") != nullptr);
    tc_shader_contract_view shadow_contract{};
    CHECK(!tc_shader_get_contract_view(shadow, &shadow_contract));
    CHECK(!tc_shader_has_resource_layout(shadow));

    tc_shader_handle tonemap_handle = tgfx::register_builtin_shader_from_catalog("termin-engine-tonemap");
    REQUIRE(!tc_shader_handle_is_invalid(tonemap_handle));
    const auto tonemap_read = termin::TcShaderRead::read(tonemap_handle);
    const tc_shader* tonemap = tonemap_read.get();
    REQUIRE(tonemap != nullptr);
    CHECK(tonemap->vertex_source == nullptr);
    REQUIRE(tonemap->fragment_source != nullptr);
    CHECK(std::strstr(tonemap->fragment_source, "TYPED_TONEMAP_MARKER") != nullptr);
    tc_shader_contract_view tonemap_contract{};
    CHECK(!tc_shader_get_contract_view(tonemap, &tonemap_contract));
    CHECK(!tc_shader_has_resource_layout(tonemap));

    std::string tonemap_fragment =
        tgfx::load_builtin_shader_stage_source_from_catalog("termin-engine-tonemap", "fragment");
    CHECK(tonemap_fragment.find("TYPED_TONEMAP_MARKER") != std::string::npos);

    tc_shader_shutdown();
    clear_builtin_root();
    std::filesystem::remove_all(root);
}

TEST_CASE("built-in shader catalog resolves migrated live engine shaders from canonical sources") {
    clear_builtin_root();
    tc_shader_init();

    struct ExpectedShader {
        const char* uuid;
        const char* name;
        bool has_vertex;
        bool has_fragment;
    };

    constexpr std::array<ExpectedShader, 58> kExpectedShaders{{
        {"termin-engine-immediate", "ImmediateEngineVSFS", true, true},
        {"termin-engine-present-blit", "PresentBlitVSFS", true, true},
        {"termin-engine-canvas2d-solid", "Canvas2DSolidVSFS", true, true},
        {"termin-engine-canvas2d-texture", "Canvas2DTextureVSFS", true, true},
        {"termin-engine-text2d", "Text2DEngineVSFS", true, true},
        {"termin-engine-text2d-sdf", "Text2DEngineSdfVSFS", true, true},
        {"termin-engine-text3d", "Text3DEngineVSFS", true, true},
        {"termin-engine-screen-line", "ScreenSpaceLineVSFS", true, true},
        {"termin-engine-screen-line-cap", "ScreenSpaceLineCapVSFS", true, true},
        {"termin-engine-screen-line-join", "ScreenSpaceLineJoinVSFS", true, true},
        {"termin-engine-screen-line-round-join", "ScreenSpaceLineRoundJoinVSFS", true, true},
        {"termin-engine-world-line", "WorldSpaceLineVSFS", true, true},
        {"termin-engine-world-line-cap", "WorldSpaceLineCapVSFS", true, true},
        {"termin-engine-world-line-join", "WorldSpaceLineJoinVSFS", true, true},
        {"termin-engine-world-line-round-join", "WorldSpaceLineRoundJoinVSFS", true, true},
        {"termin-engine-world-line-lit", "WorldSpaceLineLitFS", false, true},
        {"termin-engine-line-default", "DefaultLineShader", true, true},
        {"termin-engine-navmesh-debug", "NavMeshDebugVSFS", true, true},
        {"termin-engine-off-mesh-link-debug", "OffMeshLinkDebugVSFS", true, true},
        {"termin-engine-voxel-display", "VoxelDisplay", true, true},
        {"termin-engine-voxelizer-line", "VoxelizerLine", true, true},
        {"termin-engine-pick-material", "PickShader", true, true},
        {"termin-engine-shadow-material", "ShadowShader", true, true},
        {"termin-engine-depth-material", "DepthShader", true, true},
        {"termin-runtime-default-color", "TerminRuntimeDefaultColor", true, true},
        {"termin-engine-shadow", "ShadowEngineVSFS", true, true},
        {"termin-engine-debug-triangle", "DebugTrianglePassVSFS", true, true},
        {"termin-engine-id", "IdEngineVSFS", true, true},
        {"termin-engine-normal", "NormalEngineVSFS", true, true},
        {"termin-engine-depth", "DepthEngineVSFS_Encoding", true, true},
        {"termin-engine-depth-only", "DepthOnlyEngineVSFS", true, true},
        {"termin-engine-depth-to-color", "DepthToColorFS", false, true},
        {"termin-engine-color-to-depth", "ColorToDepthFS", false, true},
        {"termin-engine-grayscale", "GrayscaleEngineFS", false, true},
        {"termin-engine-homogeneous-fog", "HomogeneousFogFS", false, true},
        {"termin-engine-homogeneous-fog-scene", "HomogeneousFogSceneFS", false, true},
        {"termin-engine-homogeneous-fog-scene-msaa4", "HomogeneousFogSceneMSAA4FS", false, true},
        {"termin-engine-atmosphere", "AtmosphereFS", false, true},
        {"termin-engine-sunlit-atmosphere", "SunlitAtmosphereFS", false, true},
        {"termin-engine-cloud-shadow", "CloudShadowFS", false, true},
        {"termin-engine-atmosphere-reconstruct", "AtmosphereReconstructFS", false, true},
        {"termin-engine-atmosphere-reconstruct-clouds", "AtmosphereReconstructCloudsFS", false, true},
        {"termin-engine-sunlit-atmosphere-clouds", "SunlitAtmosphereCloudsFS", false, true},
        {"termin-engine-sunlit-atmosphere-scene", "SunlitAtmosphereSceneFS", false, true},
        {"termin-engine-sunlit-atmosphere-scene-msaa4", "SunlitAtmosphereSceneMSAA4FS", false, true},
        {"termin-engine-standard-deferred-lighting-clouds", "StandardDeferredLightingCloudsFS", false, true},
        {"termin-engine-standard-deferred-lighting-msaa4-clouds", "StandardDeferredLightingMSAA4CloudsFS", false, true},
        {"termin-engine-bloom-bright", "BloomBrightFS", false, true},
        {"termin-engine-highlight", "HighlightEngineFS", false, true},
        {"termin-engine-gizmo-mask", "GizmoMaskVSFS", true, true},
        {"termin-engine-ground-grid", "GroundGridEngineVSFS", true, true},
        {"termin-engine-solid-primitive", "SolidPrimitiveEngineVSFS", true, true},
        {"termin-engine-bloom-downsample", "BloomDownsampleFS", false, true},
        {"termin-engine-bloom-blur-vertical", "BloomBlurVerticalFS", false, true},
        {"termin-engine-bloom-upsample", "BloomUpsampleFS", false, true},
        {"termin-engine-bloom-composite", "BloomCompositeFS", false, true},
        {"termin-engine-tonemap", "TonemapEngineFS", false, true},
        {"termin-engine-output-transform", "OutputTransformEngineFS", false, true},
    }};

    for (const ExpectedShader& expected : kExpectedShaders) {
        tc_shader_handle handle = tgfx::register_builtin_shader_from_catalog(expected.uuid);
        REQUIRE(!tc_shader_handle_is_invalid(handle));

        const auto shader_read = termin::TcShaderRead::read(handle);
        const tc_shader* shader = shader_read.get();
        REQUIRE(shader != nullptr);
        CHECK(std::strcmp(shader->uuid, expected.uuid) == 0);
        REQUIRE(shader->name != nullptr);
        CHECK((shader->vertex_source != nullptr) == expected.has_vertex);
        CHECK((shader->fragment_source != nullptr) == expected.has_fragment);

        tc_shader_contract_view contract{};
        if (std::strcmp(expected.uuid, "termin-engine-voxel-display") == 0) {
            REQUIRE(tc_shader_get_contract_view(shader, &contract));
            CHECK(contract.resource_count == 0);
            REQUIRE(shader->vertex_source != nullptr);
            REQUIRE(shader->vertex_entry != nullptr);
            const auto inputs = termin::slang_vertex_inputs(shader->vertex_source, shader->vertex_entry);
            REQUIRE(inputs.size() == 4);
            REQUIRE(contract.vertex_input_count == inputs.size());
            for (size_t i = 0; i < inputs.size(); ++i) {
                CHECK(std::strcmp(contract.vertex_inputs[i].semantic, inputs[i].semantic) == 0);
                CHECK(contract.vertex_inputs[i].type == inputs[i].type);
                CHECK(contract.vertex_inputs[i].required);
            }
        } else {
            CHECK(!tc_shader_get_contract_view(shader, &contract));
        }
        CHECK(!tc_shader_has_resource_layout(shader));
    }

    tgfx::BuiltinShaderProgramSource skybox = tgfx::load_builtin_shader_program_from_catalog("termin-engine-skybox");
    CHECK(skybox.name == "SkyboxEngineVSFS");
    REQUIRE(!skybox.source.empty());
    CHECK(skybox.source.find("@program Skybox") != std::string::npos);

    tc_shader_shutdown();
}

TEST_CASE("Fog passes declare their fullscreen shaders during scene preparation") {
    tc_shader_init();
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
    tc_shader_shutdown();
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
    tc_shader_init();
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
    tc_shader_shutdown();
}

TEST_CASE("skybox scene preparation reuses a publication and refreshes the authored layout") {
    tc_shader_init();
    ensure_render_passes();
    const auto source = tgfx::load_builtin_shader_program_from_catalog("termin-engine-skybox");
    REQUIRE(!source.source.empty());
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
        REQUIRE(first->material_ubo_entry_count > 0);
        const auto repeated = prepare();
        CHECK_EQ(repeated.get(), first.get());
        std::string modified = source.source;
        modified.insert(modified.find("@stage vertex"), "@property Mat4 u_extra_transform\n");
        // Only properties referenced by a stage participate in its std140 block.
        modified.insert(modified.find("output.dir ="), "near_h = mul(material.u_extra_transform, near_h);\n");
        tgfx::set_builtin_shader_read_callback([&](std::string_view path, std::string& text) {
            if (!path.ends_with("termin-engine-skybox.shader"))
                return false;
            text = modified;
            return true;
        });
        const auto changed = prepare();
        tgfx::set_builtin_shader_read_callback({});
        REQUIRE(changed.get() != nullptr);
        CHECK(changed->version > first->version);
        CHECK_EQ(changed->material_ubo_entry_count, first->material_ubo_entry_count + 1);
        CHECK(changed->material_ubo_block_size > first->material_ubo_block_size);
        const auto restored = prepare();
        REQUIRE(restored.get() != nullptr);
        CHECK_EQ(restored->material_ubo_block_size, first->material_ubo_block_size);
        const auto reused = prepare();
        CHECK_EQ(reused.get(), restored.get());
    }
    tc_shader_shutdown();
}

TEST_CASE("built-in skybox shader is explicit Slang material shader") {
    tgfx::BuiltinShaderProgramSource skybox = tgfx::load_builtin_shader_program_from_catalog("termin-engine-skybox");
    REQUIRE(!skybox.source.empty());
    CHECK(skybox.source.find("@language slang") != std::string::npos);

    termin::ShaderMultyPhaseProgramm parsed = termin::parse_shader_text(skybox.source);
    CHECK(parsed.language == "slang");
    REQUIRE(!parsed.phases.empty());
    const termin::ShaderPhase& phase = parsed.phases.front();

    const std::string& vertex = phase.stages.at("vertex").source;
    const std::string& fragment = phase.stages.at("fragment").source;

    CHECK(vertex.find("struct MaterialParams") != std::string::npos);
    CHECK(vertex.find("ConstantBuffer<MaterialParams> material;") != std::string::npos);
    CHECK(fragment.find("struct MaterialParams") != std::string::npos);
    CHECK(fragment.find("ConstantBuffer<MaterialParams> material;") != std::string::npos);

    CHECK(vertex.find("material.u_inv_view_projection") != std::string::npos);
    CHECK(vertex.find("near_world") != std::string::npos);
    CHECK(vertex.find("far_world") != std::string::npos);
    CHECK(vertex.find("clip.xyww") == std::string::npos);
    CHECK(fragment.find("material.u_skybox_type") != std::string::npos);
    CHECK(fragment.find("material.u_skybox_color") != std::string::npos);
    CHECK(fragment.find("material.u_skybox_top_color") != std::string::npos);
    CHECK(fragment.find("material.u_skybox_horizon_color") != std::string::npos);
    CHECK(fragment.find("material.u_skybox_bottom_color") != std::string::npos);
    CHECK(fragment.find("material.u_skybox_top_exponent") != std::string::npos);
    CHECK(fragment.find("material.u_skybox_bottom_exponent") != std::string::npos);
    CHECK(fragment.find("if (height >= 0.0)") != std::string::npos);
    CHECK(fragment.find("pow(height") != std::string::npos);
    CHECK(fragment.find("pow(-height") != std::string::npos);
}

TEST_CASE("stdlib normal debug material shaders use standard material fragment semantics") {
    const std::filesystem::path shader_root = repo_root_from_test_file() / "engine" / "termin-stdlib" / "python" /
                                              "termin" / "stdlib" / "resources" / "shaders";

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

TEST_CASE("built-in slang shader catalog registers explicit stage entry points") {
    clear_builtin_root();
    tc_shader_init();

    tc_shader_handle handle = tgfx::register_builtin_shader_from_catalog("termin-engine-shadow");
    REQUIRE(!tc_shader_handle_is_invalid(handle));

    const auto shader_read = termin::TcShaderRead::read(handle);
    const tc_shader* shader = shader_read.get();
    REQUIRE(shader != nullptr);
    REQUIRE(shader->vertex_source != nullptr);
    REQUIRE(shader->fragment_source != nullptr);
    CHECK(shader->vertex_source != shader->fragment_source);
    REQUIRE(shader->vertex_entry != nullptr);
    REQUIRE(shader->fragment_entry != nullptr);
    CHECK(std::strcmp(shader->vertex_entry, "vs_main") == 0);
    CHECK(std::strcmp(shader->fragment_entry, "fs_main") == 0);

    tc_shader_shutdown();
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
