#include "guard_main.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <future>
#include <iterator>
#include <string>
#include <vector>

#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
#include <sys/wait.h>
#include <unistd.h>
#endif

#include <tcbase/tc_log.h>

#include "tgfx/resources/tc_shader_registry.h"
#include <tgfx/tgfx_shader_handle.hpp>
#include "tgfx2/backend_binding_plan.hpp"
#include "tgfx2/device_factory.hpp"
#include "tgfx2/engine_shader_catalog.hpp"
#include "tgfx2/enums.hpp"
#include "tgfx2/shader_artifact_resolver.hpp"
#include "tgfx2/shader_artifact_target.hpp"
#include "tgfx2/tc_shader_bridge.hpp"
#ifdef TGFX2_HAS_VULKAN
#include "tgfx2/vulkan/vulkan_render_device.hpp"
#endif

static void set_process_env(const char* name, const char* value) {
#ifdef _WIN32
    if (value) {
        _putenv_s(name, value);
    } else {
        _putenv_s(name, "");
    }
#else
    if (value) {
        setenv(name, value, 1);
    } else {
        unsetenv(name);
    }
#endif
}

static void set_backend_env(const char* value) {
    set_process_env("TERMIN_BACKEND", value);
}

struct ScopedTestEnvironmentVariable {
    explicit ScopedTestEnvironmentVariable(const char* variable_name)
        : name(variable_name) {
        const char* value = std::getenv(name.c_str());
        had_value = value != nullptr;
        if (value)
            previous_value = value;
    }

    ~ScopedTestEnvironmentVariable() {
        set_process_env(name.c_str(), had_value ? previous_value.c_str() : nullptr);
    }

    void set(const char* value) {
        set_process_env(name.c_str(), value);
    }

    std::string name;
    std::string previous_value;
    bool had_value = false;
};

static std::string read_test_text_file(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

struct ShaderRuntimeTestGuard {
    std::filesystem::path root;

    ~ShaderRuntimeTestGuard() {
        termin::tgfx2_set_shader_dev_compile_enabled(false);
        termin::tgfx2_set_shader_compiler_path("");
        termin::tgfx2_set_shader_cache_root("");
        termin::tgfx2_set_shader_artifact_root("");
        if (!root.empty()) {
            std::filesystem::remove_all(root);
        }
    }
};

static tc_shader_resource_binding
make_plan_test_binding(const char* name, uint32_t kind, uint32_t scope, uint32_t binding, uint32_t stage_mask) {
    tc_shader_resource_binding out{};
    std::snprintf(out.name, sizeof(out.name), "%s", name);
    out.kind = kind;
    out.scope = scope;
    out.set = 0;
    out.binding = binding;
    out.stage_mask = stage_mask;
    out.size = kind == TC_SHADER_RESOURCE_CONSTANT_BUFFER ? 64u : 0u;
    return out;
}

TEST_CASE("tgfx2 backend binding policy helpers keep stable mappings") {
    using tgfx::BackendBindingConflictClass;
    using tgfx::BackendType;
    using tgfx::ShaderResourceKind;
    using tgfx::ShaderResourceScope;

    CHECK(tgfx::shader_resource_kind_is_constant_buffer(ShaderResourceKind::ConstantBuffer));
    CHECK(!tgfx::shader_resource_kind_is_constant_buffer(ShaderResourceKind::StorageBuffer));
    CHECK(tgfx::shader_resource_kind_is_texture_like(ShaderResourceKind::Texture));
    CHECK(tgfx::shader_resource_kind_is_texture_like(ShaderResourceKind::Sampler));
    CHECK(tgfx::shader_resource_kind_is_texture_like(ShaderResourceKind::StorageTexture));
    CHECK(!tgfx::shader_resource_kind_is_texture_like(ShaderResourceKind::StorageBuffer));
    CHECK(tgfx::shader_resource_scope_has_transitional_binding_range(ShaderResourceScope::Frame));
    CHECK(tgfx::shader_resource_scope_has_transitional_binding_range(ShaderResourceScope::Transient));
    CHECK(!tgfx::shader_resource_scope_has_transitional_binding_range(ShaderResourceScope::Unscoped));
    CHECK(tgfx::stable_shader_resource_name_hash("hello") == 0x4f9f2cabu);

    const auto vulkan_constant = tgfx::transitional_backend_binding_range(
        BackendType::Vulkan, ShaderResourceKind::ConstantBuffer, ShaderResourceScope::Material);
    CHECK(vulkan_constant.base == 8);
    CHECK(vulkan_constant.size == 8);
    const auto opengl_texture = tgfx::transitional_backend_binding_range(
        BackendType::OpenGL, ShaderResourceKind::Texture, ShaderResourceScope::Pass);
    CHECK(opengl_texture.base == 20);
    CHECK(opengl_texture.size == 8);
    const auto d3d_storage = tgfx::transitional_backend_binding_range(
        BackendType::D3D11, ShaderResourceKind::StorageBuffer, ShaderResourceScope::Draw);
    CHECK(d3d_storage.base == 40);
    CHECK(d3d_storage.size == 16);
    const auto unscoped = tgfx::transitional_backend_binding_range(
        BackendType::Vulkan, ShaderResourceKind::Texture, ShaderResourceScope::Unscoped);
    CHECK(unscoped.base == 0);
    CHECK(unscoped.size == 0);

    CHECK(tgfx::backend_binding_conflict_class(BackendType::Vulkan, ShaderResourceKind::Texture) ==
          BackendBindingConflictClass::Descriptor);
    CHECK(tgfx::backend_binding_conflict_class(BackendType::OpenGL, ShaderResourceKind::ConstantBuffer) ==
          BackendBindingConflictClass::ConstantBuffer);
    CHECK(tgfx::backend_binding_conflict_class(BackendType::OpenGL, ShaderResourceKind::StorageBuffer) ==
          BackendBindingConflictClass::StorageBuffer);
    CHECK(tgfx::backend_binding_conflict_class(BackendType::OpenGL, ShaderResourceKind::Texture) ==
          BackendBindingConflictClass::Texture);
    CHECK(tgfx::backend_binding_conflict_class(BackendType::OpenGL, ShaderResourceKind::Sampler) ==
          BackendBindingConflictClass::Sampler);
    CHECK(tgfx::backend_binding_conflict_class(BackendType::OpenGL, ShaderResourceKind::StorageTexture) ==
          BackendBindingConflictClass::StorageTexture);
    CHECK(tgfx::backend_binding_conflict_class(BackendType::OpenGL, ShaderResourceKind::None) ==
          BackendBindingConflictClass::None);
}

TEST_CASE("tgfx2 device factory parses TERMIN_BACKEND aliases") {
    set_backend_env(nullptr);
    CHECK(tgfx::default_backend_from_env() == tgfx::compiled_default_backend());

    set_backend_env("opengl");
    CHECK(tgfx::default_backend_from_env() == tgfx::BackendType::OpenGL);

    set_backend_env("GL");
    CHECK(tgfx::default_backend_from_env() == tgfx::BackendType::OpenGL);

    set_backend_env("vk");
    CHECK(tgfx::default_backend_from_env() == tgfx::BackendType::Vulkan);

    set_backend_env("d3d11");
    CHECK(tgfx::default_backend_from_env() == tgfx::BackendType::D3D11);

    set_backend_env("DX11");
    CHECK(tgfx::default_backend_from_env() == tgfx::BackendType::D3D11);

    set_backend_env("wgpu");
    CHECK(tgfx::default_backend_from_env() == tgfx::BackendType::WebGPU);

    set_backend_env("null");
    CHECK(tgfx::default_backend_from_env() == tgfx::BackendType::Null);

    set_backend_env("definitely-not-a-backend");
    CHECK(tgfx::default_backend_from_env() == tgfx::compiled_default_backend());

    set_backend_env(nullptr);
}

TEST_CASE("tgfx2 backend names and compiled availability are queryable") {
    CHECK(std::string(tgfx::backend_name(tgfx::BackendType::OpenGL)) == "opengl");
    CHECK(std::string(tgfx::backend_name(tgfx::BackendType::Vulkan)) == "vulkan");
    CHECK(std::string(tgfx::backend_name(tgfx::BackendType::D3D11)) == "d3d11");
    CHECK(std::string(tgfx::backend_name(tgfx::BackendType::WebGPU)) == "webgpu");

    CHECK(tgfx::backend_from_name("GL") == tgfx::BackendType::OpenGL);
    CHECK(tgfx::backend_from_name("vk") == tgfx::BackendType::Vulkan);
    CHECK(tgfx::backend_from_name("DX11") == tgfx::BackendType::D3D11);
    CHECK(tgfx::backend_from_name("WGPU") == tgfx::BackendType::WebGPU);
    CHECK(tgfx::backend_from_name("definitely-not-a-backend") == tgfx::BackendType::Null);

    const bool any_backend_compiled =
        tgfx::backend_is_compiled(tgfx::BackendType::OpenGL) || tgfx::backend_is_compiled(tgfx::BackendType::Vulkan) ||
        tgfx::backend_is_compiled(tgfx::BackendType::D3D11) || tgfx::backend_is_compiled(tgfx::BackendType::WebGPU);
    const auto compiled_default = tgfx::compiled_default_backend();
    CHECK((compiled_default == tgfx::BackendType::Null) == !any_backend_compiled);
    if (compiled_default != tgfx::BackendType::Null) {
        CHECK(tgfx::backend_is_compiled(compiled_default));
    }
    CHECK(!tgfx::backend_is_compiled(tgfx::BackendType::Null));
#ifndef __EMSCRIPTEN__
    CHECK(!tgfx::backend_is_compiled(tgfx::BackendType::WebGPU));
#endif
}

TEST_CASE("tgfx2 adapter classes identify software devices") {
    tgfx::AdapterInfo cpu;
    cpu.hardware_class = tgfx::AdapterClass::Cpu;
    CHECK(cpu.is_software());
    CHECK(std::string(tgfx::adapter_class_name(cpu.hardware_class)) == "cpu");

    tgfx::AdapterInfo hardware;
    hardware.hardware_class = tgfx::AdapterClass::IntegratedGpu;
    CHECK(!hardware.is_software());
    CHECK(std::string(tgfx::adapter_class_name(hardware.hardware_class)) == "integrated-gpu");
}

#ifdef TGFX2_HAS_VULKAN
TEST_CASE("tgfx2 Vulkan device types map to stable adapter classes") {
    CHECK(tgfx::classify_vulkan_adapter(VK_PHYSICAL_DEVICE_TYPE_CPU) == tgfx::AdapterClass::Cpu);
    CHECK(tgfx::classify_vulkan_adapter(VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) == tgfx::AdapterClass::DiscreteGpu);
    CHECK(tgfx::classify_vulkan_adapter(VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) == tgfx::AdapterClass::IntegratedGpu);
    CHECK(tgfx::classify_vulkan_adapter(VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU) == tgfx::AdapterClass::VirtualGpu);
    CHECK(tgfx::classify_vulkan_adapter(VK_PHYSICAL_DEVICE_TYPE_OTHER) == tgfx::AdapterClass::Unknown);
}
#endif

TEST_CASE("tgfx2 shader artifact paths are backend aware") {
    namespace fs = std::filesystem;

    const auto unique = std::chrono::steady_clock::now().time_since_epoch().count();
    fs::path root = fs::temp_directory_path() / ("termin_tgfx2_artifacts_" + std::to_string(unique));
    fs::create_directories(root / "shaders" / "vulkan");
    fs::create_directories(root / "shaders" / "opengl");
    fs::create_directories(root / "shaders" / "d3d11");
    fs::create_directories(root / "shaders" / "webgpu");
    fs::create_directories(root / "shaders" / "opengl330");
    fs::create_directories(root / "shaders" / "webgl2");

    const std::string root_str = root.generic_string();
    termin::tgfx2_set_shader_artifact_root(root_str.c_str());

    std::string path;
    CHECK(
        termin::tgfx2_shader_artifact_path("shader-uuid", tgfx::BackendType::Vulkan, tgfx::ShaderStage::Vertex, path));
    CHECK(path == root_str + "/shaders/vulkan/shader-uuid.vert.spv");

    CHECK(termin::tgfx2_shader_artifact_path(
        "shader-uuid", tgfx::BackendType::OpenGL, tgfx::ShaderStage::Fragment, path));
    CHECK(path == root_str + "/shaders/opengl/shader-uuid.frag.glsl");

    CHECK(termin::tgfx2_shader_artifact_path("shader-uuid", tgfx::BackendType::D3D11, tgfx::ShaderStage::Vertex, path));
    CHECK(path == root_str + "/shaders/d3d11/shader-uuid.vs.cso");

    CHECK(termin::tgfx2_shader_artifact_path(
        "shader-uuid", tgfx::BackendType::WebGPU, tgfx::ShaderStage::Fragment, path));
    CHECK(path == root_str + "/shaders/webgpu/shader-uuid.frag.wgsl");

    CHECK(tgfx::shader_artifact_target_for_backend(tgfx::BackendType::OpenGL) ==
          tgfx::ShaderArtifactTarget::OpenGL450);
    CHECK(std::string(tgfx::shader_artifact_target_name(tgfx::ShaderArtifactTarget::OpenGL450)) == "opengl450");
    CHECK(std::string(tgfx::shader_artifact_target_directory(tgfx::ShaderArtifactTarget::OpenGL450)) == "opengl");
    CHECK(std::string(tgfx::shader_artifact_compiler_target_name(tgfx::ShaderArtifactTarget::OpenGL450)) ==
          "opengl");
    CHECK(std::string(tgfx::shader_artifact_compiler_target_name(tgfx::ShaderArtifactTarget::OpenGL330)) ==
          "opengl330");

    CHECK(termin::tgfx2_shader_artifact_path(
        "shader-uuid", tgfx::ShaderArtifactTarget::OpenGL330, tgfx::ShaderStage::Fragment, path));
    CHECK(path == root_str + "/shaders/opengl330/shader-uuid.frag.glsl");

    CHECK(termin::tgfx2_shader_artifact_path(
        "shader-uuid", tgfx::ShaderArtifactTarget::WebGL2, tgfx::ShaderStage::Vertex, path));
    CHECK(path == root_str + "/shaders/webgl2/shader-uuid.vert.glsl");

    const fs::path spirv_path = root / "shaders" / "vulkan" / "shader-uuid.frag.spv";
    {
        std::ofstream out(spirv_path, std::ios::binary);
        const char bytes[] = {'S', 'P', 'V'};
        out.write(bytes, sizeof(bytes));
    }

    std::vector<uint8_t> bytes;
    CHECK(termin::tgfx2_load_shader_artifact_for_backend(
        "shader-uuid", tgfx::BackendType::Vulkan, tgfx::ShaderStage::Fragment, bytes));
    CHECK(bytes.size() == 3);
    CHECK(bytes[0] == static_cast<uint8_t>('S'));
    CHECK(bytes[1] == static_cast<uint8_t>('P'));
    CHECK(bytes[2] == static_cast<uint8_t>('V'));

    termin::tgfx2_set_shader_artifact_root("");
    fs::remove_all(root);
}

TEST_CASE("legacy shader resolver discovers installed artifacts beside built-in sources") {
    namespace fs = std::filesystem;

    const auto unique = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path root = fs::temp_directory_path() / ("termin_tgfx2_installed_artifacts_" + std::to_string(unique));
    const fs::path artifact_root = root / "share" / "termin";
    const fs::path builtin_root = artifact_root / "builtin_shaders";
    fs::create_directories(builtin_root);
    fs::create_directories(artifact_root / "shaders");

    ScopedTestEnvironmentVariable explicit_artifact_root("TERMIN_SHADER_ARTIFACT_ROOT");
    ScopedTestEnvironmentVariable explicit_builtin_root("TERMIN_BUILTIN_SHADER_ROOT");
    explicit_artifact_root.set(nullptr);
    explicit_builtin_root.set(builtin_root.string().c_str());
    termin::tgfx2_set_shader_artifact_root("");

    std::string path;
    CHECK(termin::tgfx2_shader_artifact_path(
        "installed-shader", tgfx::BackendType::D3D11, tgfx::ShaderStage::Vertex, path));
    CHECK(fs::path(path) == artifact_root / "shaders" / "d3d11" / "installed-shader.vs.cso");

    termin::tgfx2_set_shader_artifact_root("");
    fs::remove_all(root);
}

TEST_CASE("shader artifact resolvers isolate runtime roots") {
    termin::ShaderArtifactResolver first("/runtime/first", "/cache/first", "", false);
    termin::ShaderArtifactResolver second("/runtime/second", "/cache/second", "", false);

    std::string first_path;
    std::string second_path;
    REQUIRE(termin::tgfx2_shader_artifact_path(
        first, "shared-shader", tgfx::BackendType::Vulkan, tgfx::ShaderStage::Fragment, first_path));
    REQUIRE(termin::tgfx2_shader_artifact_path(
        second, "shared-shader", tgfx::BackendType::Vulkan, tgfx::ShaderStage::Fragment, second_path));

    CHECK(first_path == "/runtime/first/shaders/vulkan/shared-shader.frag.spv");
    CHECK(second_path == "/runtime/second/shaders/vulkan/shared-shader.frag.spv");
    CHECK(first.revision() == second.revision());
    first.set_artifact_root("/runtime/first-updated");
    CHECK(first.revision() != second.revision());
    CHECK(second.artifact_root() == "/runtime/second");

    const uint64_t revision = first.revision();
    first.set_fallback_artifact_roots({"/runtime/installed", "/runtime/shared"});
    CHECK(first.revision() > revision);
    const std::vector<std::string> expected_fallback_roots = {"/runtime/installed", "/runtime/shared"};
    CHECK(first.fallback_artifact_roots() == expected_fallback_roots);
    CHECK(second.fallback_artifact_roots().empty());
}

TEST_CASE("shader artifact resolver setters invalidate only changed settings") {
    termin::ShaderArtifactResolver resolver;
    const uint64_t initial_revision = resolver.revision();
    resolver.set_artifact_root("");
    resolver.set_cache_root("");
    resolver.set_compiler_path("");
    resolver.set_dev_compile_enabled(false);
    resolver.set_fallback_artifact_roots({});
    CHECK(resolver.revision() == initial_revision);

    // Several views may repeat the same runtime setup on a shared device.
    // No-op setters must leave its existing shader handles valid, while each
    // actual setting change must still invalidate the backend shader cache.
    const auto check_change_then_repeat = [&](const auto& change) {
        const uint64_t before = resolver.revision();
        change();
        const uint64_t after = resolver.revision();
        CHECK(after > before);
        change();
        CHECK(resolver.revision() == after);
    };
    check_change_then_repeat([&] { resolver.set_artifact_root("/runtime/artifacts"); });
    check_change_then_repeat([&] { resolver.set_cache_root("/runtime/cache"); });
    check_change_then_repeat([&] { resolver.set_compiler_path("/runtime/compiler"); });
    check_change_then_repeat([&] { resolver.set_dev_compile_enabled(true); });
    check_change_then_repeat([&] {
        resolver.set_fallback_artifact_roots({"/runtime/first", "/runtime/second"});
    });
    // Fallback search order is significant even when membership is unchanged.
    check_change_then_repeat([&] {
        resolver.set_fallback_artifact_roots({"/runtime/second", "/runtime/first"});
    });
    check_change_then_repeat([&] { resolver.set_artifact_root(""); });
    check_change_then_repeat([&] { resolver.set_cache_root(""); });
    check_change_then_repeat([&] { resolver.set_compiler_path(""); });
    check_change_then_repeat([&] { resolver.set_dev_compile_enabled(false); });
    check_change_then_repeat([&] { resolver.set_fallback_artifact_roots({}); });
}

TEST_CASE("shader artifact resolver configure explicitly invalidates unchanged settings") {
    termin::ShaderArtifactResolver resolver("/runtime/artifacts", "/runtime/cache", "compiler", false);
    uint64_t before = resolver.revision();
    resolver.configure("/runtime/artifacts", "/runtime/cache", "compiler", false);
    CHECK(resolver.revision() > before);
    before = resolver.revision();
    resolver.configure("/runtime/artifacts", "/runtime/cache", "compiler", false, {}, {});
    CHECK(resolver.revision() > before);
}

TEST_CASE("parallel environment path lookups return independent caller-owned values") {
    ScopedTestEnvironmentVariable root("TERMIN_SHADER_ARTIFACT_ROOT");
    ScopedTestEnvironmentVariable cache("TERMIN_SHADER_CACHE_ROOT");
    ScopedTestEnvironmentVariable compiler("TERMIN_SHADERC");
    root.set("environment-artifact-root");
    cache.set("environment-cache-root");
    compiler.set("environment-compiler-path");
    const termin::ShaderArtifactResolver resolver({}, {}, {}, false, true);
    auto read = [&] {
        for (int i = 0; i < 128; ++i) {
            if (resolver.artifact_root() != "environment-artifact-root" ||
                resolver.cache_root() != "environment-cache-root" ||
                resolver.compiler_path() != "environment-compiler-path")
                return false;
        }
        return true;
    };
    auto first = std::async(std::launch::async, read);
    auto second = std::async(std::launch::async, read);
    CHECK(first.get());
    CHECK(second.get());
}

TEST_CASE("shader artifact resolver loads immutable fallback without writing it") {
    namespace fs = std::filesystem;

    const auto unique = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::string shader_uuid = "fallback-artifact-shader-" + std::to_string(unique);
    const fs::path root = fs::temp_directory_path() / ("termin_tgfx2_fallback_shader_" + std::to_string(unique));
    const fs::path writable_root = root / "writable";
    const fs::path installed_root = root / "installed";
    const fs::path installed_artifact =
        installed_root / "shaders" / "vulkan" / (shader_uuid + ".vert.spv");
    fs::create_directories(installed_artifact.parent_path());
    {
        std::ofstream out(installed_artifact, std::ios::binary);
        out << "INSTALLED-SPIRV";
    }
    {
        std::ofstream out(installed_artifact.string() + ".layout.json", std::ios::binary);
        out << R"({"version":1,"resources":[]})";
    }

    const char* vertex_source = R"(
float4 main(uint vertex_id : SV_VertexID) : SV_Position {
    return float4(0.0, 0.0, 0.0, 1.0);
}
)";
    const char* fragment_source = R"(
float4 main() : SV_Target {
    return float4(1.0, 1.0, 1.0, 1.0);
}
)";
    const tc_shader_create_desc shader_desc = {
        {vertex_source, fragment_source, nullptr, "fallback_artifact_shader", nullptr, nullptr, nullptr, nullptr},
        shader_uuid.c_str(),
        TC_SHADER_LANGUAGE_SLANG,
        TC_SHADER_ARTIFACT_REQUIRED};
    tc_shader_handle handle = tc_shader_from_sources_desc(&shader_desc);
    REQUIRE(!tc_shader_handle_is_invalid(handle));
    termin::TcShaderEdit shader_draft(handle);
    tc_shader* shader = shader_draft.get();
    REQUIRE(shader != nullptr);

    termin::ShaderArtifactResolver resolver(
        writable_root.string(), (root / "cache").string(), "missing-compiler", true, false, {}, {installed_root.string()});
    std::vector<uint8_t> bytes;
    CHECK(termin::tgfx2_load_or_compile_shader_artifact_for_backend(
        resolver, shader, tgfx::BackendType::Vulkan, tgfx::ShaderStage::Vertex, bytes));
    CHECK(std::string(bytes.begin(), bytes.end()) == "INSTALLED-SPIRV");
    CHECK(!fs::exists(writable_root / "shaders" / "vulkan" / (shader_uuid + ".vert.spv")));

    tc_shader_release_handle(handle);
    fs::remove_all(root);
}

TEST_CASE("an OpenGL GLSL reload never uses partial output from an earlier language") {
    namespace fs = std::filesystem;
    const auto unique = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto root = fs::temp_directory_path() / ("termin-tgfx2-reload-" + std::to_string(unique));
    termin::ShaderArtifactResolver resolver(root.string(), (root / "cache").string(), {}, true, false);
    termin::TcShaderCreateInfo info;
    info.uuid = "reload-across-languages";
    info.language = TC_SHADER_LANGUAGE_GLSL;
    info.sources.fragment = "void main() {}";
    auto shader = termin::TcShader::from_sources(info);
    auto copy = shader.edit();
    REQUIRE(copy);
    std::string path;
    const auto target = tgfx::ShaderArtifactTarget::OpenGL330;
    const auto stage = tgfx::ShaderStage::Fragment;
    REQUIRE(termin::tgfx2_shader_artifact_path(resolver, info.uuid.c_str(), target, stage, path));
    fs::create_directories(fs::path(path).parent_path());
    std::ofstream(path, std::ios::binary) << "PARTIAL";
    std::ofstream(path + ".artifact") << "incomplete\\n";
    std::vector<uint8_t> bytes;
    CHECK_FALSE(termin::tgfx2_load_or_compile_shader_artifact_for_target(
        resolver, copy.get(), target, stage, bytes));
    CHECK(bytes.empty());
    fs::remove_all(root);
}

TEST_CASE("backend binding plan separates semantic resources from backend placement") {
    tc_shader_resource_binding binding = make_plan_test_binding(
        "material", TC_SHADER_RESOURCE_CONSTANT_BUFFER, TC_SHADER_RESOURCE_SCOPE_MATERIAL, 1, TC_SHADER_STAGE_FRAGMENT);
    binding.has_d3d11_placement = 1;
    binding.d3d11.register_class = TC_SHADER_D3D11_REGISTER_B;
    binding.d3d11.register_index = 3;

    tgfx::BackendBindingPlan vulkan_plan;
    std::string error;
    REQUIRE(tgfx::build_backend_binding_plan(tgfx::BackendType::Vulkan, &binding, 1, vulkan_plan, &error));
    REQUIRE(vulkan_plan.entries.size() == 1);
    CHECK(vulkan_plan.entries[0].resource.name == "material");
    CHECK(vulkan_plan.entries[0].resource.kind == tgfx::ShaderResourceKind::ConstantBuffer);
    CHECK(vulkan_plan.entries[0].placement.kind == tgfx::BackendPlacementKind::VulkanDescriptor);
    CHECK(vulkan_plan.entries[0].placement.vulkan.set == 0u);
    CHECK(vulkan_plan.entries[0].placement.vulkan.binding == 1u);
    CHECK(vulkan_plan.entries[0].placement.vulkan.descriptor_kind == tgfx::BackendDescriptorKind::UniformBuffer);

    tgfx::BackendBindingPlan d3d11_plan;
    REQUIRE(tgfx::build_backend_binding_plan(tgfx::BackendType::D3D11, &binding, 1, d3d11_plan, &error));
    REQUIRE(d3d11_plan.entries.size() == 1);
    CHECK(d3d11_plan.entries[0].resource.name == "material");
    CHECK(d3d11_plan.entries[0].placement.kind == tgfx::BackendPlacementKind::D3D11Register);
    CHECK(d3d11_plan.entries[0].placement.d3d11.register_class == tgfx::D3D11RegisterClass::B);
    CHECK(d3d11_plan.entries[0].placement.d3d11.register_index == 3u);
    CHECK(!d3d11_plan.entries[0].placement.d3d11.scalar_sampler_for_texture_array);

    tgfx::BackendBindingPlan opengl_plan;
    REQUIRE(tgfx::build_backend_binding_plan(tgfx::BackendType::OpenGL, &binding, 1, opengl_plan, &error));
    REQUIRE(opengl_plan.entries.size() == 1);
    CHECK(opengl_plan.entries[0].resource.name == "material");
    CHECK(opengl_plan.entries[0].placement.kind == tgfx::BackendPlacementKind::OpenGLBinding);
    CHECK(opengl_plan.entries[0].placement.opengl.binding_class == tgfx::OpenGLBindingClass::UniformBuffer);
    CHECK(opengl_plan.entries[0].placement.opengl.binding_point == 1u);

    binding.has_webgpu_placement = 1;
    binding.webgpu.group = 0;
    binding.webgpu.binding = 5;
    tgfx::BackendBindingPlan webgpu_plan;
    REQUIRE(tgfx::build_backend_binding_plan(tgfx::BackendType::WebGPU, &binding, 1, webgpu_plan, &error));
    REQUIRE(webgpu_plan.entries.size() == 1);
    CHECK(webgpu_plan.entries[0].placement.kind == tgfx::BackendPlacementKind::WebGPU);
    CHECK(webgpu_plan.entries[0].placement.webgpu.group == 0u);
    CHECK(webgpu_plan.entries[0].placement.webgpu.binding == 5u);
    CHECK(!webgpu_plan.entries[0].placement.webgpu.has_sampler_binding);
}

TEST_CASE("bound resource group views preserve dirty scopes and owned storage") {
    tgfx::BackendBindingPlanEntry grouped_entry;
    grouped_entry.resource.name = "frame_data";
    grouped_entry.resource.kind = tgfx::ShaderResourceKind::ConstantBuffer;
    grouped_entry.resource.scope = tgfx::ShaderResourceScope::Frame;
    grouped_entry.stage_mask = TC_SHADER_STAGE_VERTEX;
    grouped_entry.placement.kind = tgfx::BackendPlacementKind::OpenGLBinding;
    grouped_entry.placement.opengl.binding_class = tgfx::OpenGLBindingClass::UniformBuffer;
    grouped_entry.placement.opengl.binding_point = 2;

    tgfx::BoundResourceValue grouped_value;
    grouped_value.kind = tgfx::BoundResourceKind::UniformBuffer;
    grouped_value.buffer = tgfx::BufferHandle{11};
    grouped_value.range = 64;

    const tgfx::BoundResourceBinding frame_binding = {
        tgfx::bound_resource_slot_from_plan_entry(grouped_entry),
        grouped_value,
    };

    tgfx::BackendBindingPlanEntry clean_entry = grouped_entry;
    clean_entry.resource.name = "material_data";
    clean_entry.resource.scope = tgfx::ShaderResourceScope::Material;
    clean_entry.placement.opengl.binding_point = 3;
    const tgfx::BoundResourceBinding clean_binding = {
        tgfx::bound_resource_slot_from_plan_entry(clean_entry),
        grouped_value,
    };
    tgfx::BoundResourceSetStorage storage;
    storage.set_resource_layout_token(0x1234u);
    storage.append_group(tgfx::ShaderResourceScope::Frame, true, &frame_binding, 1);
    storage.append_group(tgfx::ShaderResourceScope::Material, false, &clean_binding, 1);
    const tgfx::BoundResourceSetDesc grouped_desc = storage.view();

    CHECK(tgfx::bound_resource_binding_count(grouped_desc) == 2u);
    CHECK(tgfx::dirty_bound_resource_binding_count(grouped_desc) == 1u);
    uint32_t dirty_binding_sum = 0;
    tgfx::for_each_dirty_bound_resource_binding(grouped_desc, [&](const tgfx::BoundResourceBinding& binding) {
        dirty_binding_sum += binding.slot.placement.opengl.binding_point;
    });
    CHECK(dirty_binding_sum == 2u);

    tgfx::BoundResourceBinding mutable_source = frame_binding;
    const tgfx::BoundResourceGroupView source_group = {
        tgfx::ShaderResourceScope::Frame,
        true,
        &mutable_source,
        1,
    };
    const tgfx::BoundResourceSetDesc source_desc = {0x5678u, &source_group, 1};
    tgfx::BoundResourceSetStorage deferred_storage;
    deferred_storage.assign(source_desc);
    mutable_source.slot.placement.opengl.binding_point = 7;
    CHECK(deferred_storage.view().resource_layout_token == 0x5678u);
    CHECK(deferred_storage.view().groups[0].bindings[0].slot.placement.opengl.binding_point == 2u);
}

TEST_CASE("backend binding plan validates D3D11 register class and stage conflicts") {
    tc_shader_resource_binding bindings[2]{};
    bindings[0] = make_plan_test_binding(
        "material", TC_SHADER_RESOURCE_CONSTANT_BUFFER, TC_SHADER_RESOURCE_SCOPE_MATERIAL, 1, TC_SHADER_STAGE_FRAGMENT);
    bindings[0].has_d3d11_placement = 1;
    bindings[0].d3d11.register_class = TC_SHADER_D3D11_REGISTER_B;
    bindings[0].d3d11.register_index = 1;

    bindings[1] = make_plan_test_binding(
        "draw_data", TC_SHADER_RESOURCE_CONSTANT_BUFFER, TC_SHADER_RESOURCE_SCOPE_DRAW, 2, TC_SHADER_STAGE_FRAGMENT);
    bindings[1].has_d3d11_placement = 1;
    bindings[1].d3d11.register_class = TC_SHADER_D3D11_REGISTER_B;
    bindings[1].d3d11.register_index = 1;

    tgfx::BackendBindingPlan plan;
    std::string error;
    CHECK(!tgfx::build_backend_binding_plan(tgfx::BackendType::D3D11, bindings, 2, plan, &error));
    CHECK(error.find("conflict") != std::string::npos);

    bindings[1].stage_mask = TC_SHADER_STAGE_VERTEX;
    CHECK(tgfx::build_backend_binding_plan(tgfx::BackendType::D3D11, bindings, 2, plan, &error));
    CHECK(plan.entries.size() == 2);

    bindings[1].d3d11.register_class = TC_SHADER_D3D11_REGISTER_T;
    CHECK(!tgfx::build_backend_binding_plan(tgfx::BackendType::D3D11, bindings, 2, plan, &error));
    CHECK(error.find("register class") != std::string::npos);
}

TEST_CASE("backend binding plan validates missing D3D11 placement and class-separated slots") {
    tc_shader_resource_binding bindings[2]{};
    bindings[0] = make_plan_test_binding(
        "material", TC_SHADER_RESOURCE_CONSTANT_BUFFER, TC_SHADER_RESOURCE_SCOPE_MATERIAL, 2, TC_SHADER_STAGE_FRAGMENT);

    tgfx::BackendBindingPlan plan;
    std::string error;
    CHECK(!tgfx::build_backend_binding_plan(tgfx::BackendType::D3D11, bindings, 1, plan, &error));
    CHECK(error.find("missing D3D11 placement") != std::string::npos);

    bindings[0].has_d3d11_placement = 1;
    bindings[0].d3d11.register_class = TC_SHADER_D3D11_REGISTER_B;
    bindings[0].d3d11.register_index = 2;

    bindings[1] = make_plan_test_binding(
        "albedo", TC_SHADER_RESOURCE_TEXTURE, TC_SHADER_RESOURCE_SCOPE_MATERIAL, 2, TC_SHADER_STAGE_FRAGMENT);
    bindings[1].has_d3d11_placement = 1;
    bindings[1].d3d11.register_class = TC_SHADER_D3D11_REGISTER_T;
    bindings[1].d3d11.register_index = 2;

    CHECK(tgfx::build_backend_binding_plan(tgfx::BackendType::D3D11, bindings, 2, plan, &error));
    REQUIRE(plan.entries.size() == 2);
    CHECK(plan.entries[0].placement.d3d11.register_class == tgfx::D3D11RegisterClass::B);
    CHECK(plan.entries[1].placement.d3d11.register_class == tgfx::D3D11RegisterClass::T);
    CHECK(plan.entries[1].placement.d3d11.sampler_slot(3) == 5u);
}

TEST_CASE("backend binding plan maps D3D11 storage buffers to shader-resource registers") {
    tc_shader_resource_binding binding = make_plan_test_binding("foliage_instances",
                                                                TC_SHADER_RESOURCE_STORAGE_BUFFER,
                                                                TC_SHADER_RESOURCE_SCOPE_DRAW,
                                                                43,
                                                                TC_SHADER_STAGE_VERTEX);
    binding.has_d3d11_placement = 1;
    binding.d3d11.register_class = TC_SHADER_D3D11_REGISTER_T;
    binding.d3d11.register_index = 5;

    tgfx::BackendBindingPlan plan;
    std::string error;
    REQUIRE(tgfx::build_backend_binding_plan(tgfx::BackendType::D3D11, &binding, 1, plan, &error));
    REQUIRE(plan.entries.size() == 1);
    CHECK(plan.entries[0].resource.kind == tgfx::ShaderResourceKind::StorageBuffer);
    CHECK(plan.entries[0].placement.d3d11.register_class == tgfx::D3D11RegisterClass::T);
    CHECK(plan.entries[0].placement.d3d11.register_index == 5u);

    binding.d3d11.register_class = TC_SHADER_D3D11_REGISTER_U;
    CHECK(!tgfx::build_backend_binding_plan(tgfx::BackendType::D3D11, &binding, 1, plan, &error));
    CHECK(error.find("register class") != std::string::npos);
}

TEST_CASE("backend binding plan rejects D3D11 storage textures until UAV binding exists") {
    tc_shader_resource_binding binding = make_plan_test_binding(
        "output_image", TC_SHADER_RESOURCE_STORAGE_TEXTURE, TC_SHADER_RESOURCE_SCOPE_PASS, 0, TC_SHADER_STAGE_FRAGMENT);
    binding.has_d3d11_placement = 1;
    binding.d3d11.register_class = TC_SHADER_D3D11_REGISTER_U;
    binding.d3d11.register_index = 0;

    tgfx::BackendBindingPlan plan;
    std::string error;
    CHECK(!tgfx::build_backend_binding_plan(tgfx::BackendType::D3D11, &binding, 1, plan, &error));
    CHECK(error.find("storage texture") != std::string::npos);
    CHECK(error.find("D3D11") != std::string::npos);
}

TEST_CASE("backend binding plan rejects unsupported Vulkan descriptor sets") {
    tc_shader_resource_binding binding = make_plan_test_binding(
        "per_frame", TC_SHADER_RESOURCE_CONSTANT_BUFFER, TC_SHADER_RESOURCE_SCOPE_FRAME, 2, TC_SHADER_STAGE_VERTEX);
    binding.set = 1;

    tgfx::BackendBindingPlan plan;
    std::string error;
    CHECK(!tgfx::build_backend_binding_plan(tgfx::BackendType::Vulkan, &binding, 1, plan, &error));
    CHECK(error.find("set 0") != std::string::npos);
}

TEST_CASE("backend binding plan validates Vulkan and OpenGL placement conflicts") {
    tc_shader_resource_binding bindings[2]{};
    bindings[0] = make_plan_test_binding(
        "material", TC_SHADER_RESOURCE_CONSTANT_BUFFER, TC_SHADER_RESOURCE_SCOPE_MATERIAL, 1, TC_SHADER_STAGE_FRAGMENT);
    bindings[1] = make_plan_test_binding(
        "draw_data", TC_SHADER_RESOURCE_CONSTANT_BUFFER, TC_SHADER_RESOURCE_SCOPE_DRAW, 1, TC_SHADER_STAGE_FRAGMENT);

    tgfx::BackendBindingPlan plan;
    std::string error;
    CHECK(!tgfx::build_backend_binding_plan(tgfx::BackendType::OpenGL, bindings, 2, plan, &error));
    CHECK(error.find("OpenGL binding plan conflict") != std::string::npos);

    bindings[1] = make_plan_test_binding(
        "normal_map", TC_SHADER_RESOURCE_TEXTURE, TC_SHADER_RESOURCE_SCOPE_MATERIAL, 1, TC_SHADER_STAGE_FRAGMENT);
    CHECK(!tgfx::build_backend_binding_plan(tgfx::BackendType::Vulkan, bindings, 2, plan, &error));
    CHECK(error.find("Vulkan binding plan conflict") != std::string::npos);

    bindings[0] = make_plan_test_binding(
        "albedo", TC_SHADER_RESOURCE_TEXTURE, TC_SHADER_RESOURCE_SCOPE_MATERIAL, 3, TC_SHADER_STAGE_FRAGMENT);
    bindings[1] = make_plan_test_binding(
        "normal_map", TC_SHADER_RESOURCE_TEXTURE, TC_SHADER_RESOURCE_SCOPE_MATERIAL, 3, TC_SHADER_STAGE_FRAGMENT);
    CHECK(!tgfx::build_backend_binding_plan(tgfx::BackendType::OpenGL, bindings, 2, plan, &error));
    CHECK(error.find("OpenGL binding plan conflict") != std::string::npos);
}

TEST_CASE("backend binding plan rejects incompatible duplicate semantic names") {
    tc_shader_resource_binding bindings[2]{};
    bindings[0] = make_plan_test_binding(
        "material", TC_SHADER_RESOURCE_CONSTANT_BUFFER, TC_SHADER_RESOURCE_SCOPE_MATERIAL, 1, TC_SHADER_STAGE_FRAGMENT);
    bindings[1] = make_plan_test_binding(
        "material", TC_SHADER_RESOURCE_TEXTURE, TC_SHADER_RESOURCE_SCOPE_MATERIAL, 2, TC_SHADER_STAGE_FRAGMENT);

    tgfx::BackendBindingPlan plan;
    std::string error;
    CHECK(!tgfx::build_backend_binding_plan(tgfx::BackendType::Vulkan, bindings, 2, plan, &error));
    CHECK(error.find("semantic conflict") != std::string::npos);
}

TEST_CASE("tc_shader records language and artifact policy") {
    const char* vs = "#version 330 core\nvoid main(){gl_Position=vec4(0.0);}";
    const char* fs = "#version 330 core\nout vec4 c; void main(){c=vec4(1.0);}";

    const tc_shader_create_desc missing_language_desc = {
        {vs, fs, nullptr, "missing_language_shader", nullptr, nullptr, nullptr, nullptr},
        "shader-metadata-missing-language",
        TC_SHADER_LANGUAGE_UNSPECIFIED,
        TC_SHADER_ARTIFACT_OPTIONAL};
    CHECK(tc_shader_handle_is_invalid(tc_shader_from_sources_desc(&missing_language_desc)));

    const tc_shader_create_desc glsl_desc = {
        {vs, fs, nullptr, "explicit_glsl_shader_metadata_test", nullptr, nullptr, nullptr, nullptr},
        "shader-metadata-explicit-glsl",
        TC_SHADER_LANGUAGE_GLSL,
        TC_SHADER_ARTIFACT_OPTIONAL};
    tc_shader_handle legacy = tc_shader_from_sources_desc(&glsl_desc);
    CHECK(!tc_shader_handle_is_invalid(legacy));
    auto legacy_shader_read = termin::TcShaderRead::read(legacy);
    const tc_shader* legacy_shader = legacy_shader_read.get();
    CHECK(legacy_shader != nullptr);
    CHECK(tc_shader_get_language(legacy_shader) == TC_SHADER_LANGUAGE_GLSL);
    CHECK(tc_shader_get_artifact_policy(legacy_shader) == TC_SHADER_ARTIFACT_OPTIONAL);
    CHECK(!tc_shader_requires_artifacts(legacy_shader));
    char legacy_hash[TC_SHADER_HASH_LEN];
    tc_shader_compute_hash(vs, fs, nullptr, legacy_hash);
    CHECK(std::string(legacy_shader->source_hash) == std::string(legacy_hash));
    CHECK(tc_shader_find_by_hash(legacy_hash).index == legacy.index);

    const tc_shader_create_desc slang_desc = {
        {vs, fs, nullptr, "slang_shader_metadata_test", nullptr, nullptr, nullptr, nullptr},
        "shader-metadata-slang",
        TC_SHADER_LANGUAGE_SLANG,
        TC_SHADER_ARTIFACT_REQUIRED};
    tc_shader_handle slang = tc_shader_from_sources_desc(&slang_desc);
    CHECK(!tc_shader_handle_is_invalid(slang));
    termin::TcShaderEdit slang_shader_draft(slang);
    tc_shader* slang_shader = slang_shader_draft.get();
    CHECK(slang_shader != nullptr);
    CHECK(tc_shader_get_language(slang_shader) == TC_SHADER_LANGUAGE_SLANG);
    CHECK(tc_shader_get_artifact_policy(slang_shader) == TC_SHADER_ARTIFACT_REQUIRED);
    CHECK(tc_shader_requires_artifacts(slang_shader));

    const uint32_t slang_version = slang_shader->version;
    CHECK(!tc_shader_set_language(slang_shader, static_cast<tc_shader_language>(999)));
    CHECK(tc_shader_get_language(slang_shader) == TC_SHADER_LANGUAGE_SLANG);
    CHECK(slang_shader->version == slang_version);

    const tc_shader_create_desc variant_desc = {
        {vs, fs, nullptr, "variant_shader_metadata_test", nullptr, nullptr, nullptr, nullptr},
        "shader-metadata-variant",
        TC_SHADER_LANGUAGE_GLSL,
        TC_SHADER_ARTIFACT_OPTIONAL};
    tc_shader_handle variant = tc_shader_from_sources_desc(&variant_desc);
    CHECK(!tc_shader_handle_is_invalid(variant));
    termin::TcShaderEdit variant_shader_draft(variant);
    tc_shader* variant_shader = variant_shader_draft.get();
    CHECK(variant_shader != nullptr);
    tc_shader_set_variant_info(variant_shader, slang, TC_SHADER_VARIANT_SKINNING);
    CHECK(tc_shader_get_language(variant_shader) == TC_SHADER_LANGUAGE_SLANG);
    CHECK(tc_shader_get_artifact_policy(variant_shader) == TC_SHADER_ARTIFACT_REQUIRED);

    const tc_shader_create_desc required_variant_desc = {
        {vs, fs, nullptr, "required_variant_metadata_test", nullptr, nullptr, nullptr, nullptr},
        "shader-metadata-required-variant",
        TC_SHADER_LANGUAGE_SLANG,
        TC_SHADER_ARTIFACT_REQUIRED};
    tc_shader_handle required_variant = tc_shader_from_sources_desc(&required_variant_desc);
    CHECK(!tc_shader_handle_is_invalid(required_variant));
    termin::TcShaderEdit required_variant_shader_draft(required_variant);
    tc_shader* required_variant_shader = required_variant_shader_draft.get();
    REQUIRE(required_variant_shader != nullptr);
    tc_shader_set_variant_info(required_variant_shader, legacy, TC_SHADER_VARIANT_FOLIAGE);
    CHECK(tc_shader_get_language(required_variant_shader) == TC_SHADER_LANGUAGE_GLSL);
    CHECK(tc_shader_get_artifact_policy(required_variant_shader) == TC_SHADER_ARTIFACT_REQUIRED);

    tc_shader_release_handle(required_variant);
    tc_shader_release_handle(variant);
    tc_shader_release_handle(slang);
    tc_shader_release_handle(legacy);
}

TEST_CASE("static uuid registration preserves non-default shader identity") {
    const char* vs = "struct VOut { float4 position : SV_Position; };"
                     "[shader(\"vertex\")] VOut vs_main() {"
                     "VOut o; o.position = float4(0.0, 0.0, 0.0, 1.0); return o; }";
    const char* fs = "struct FOut { float4 color : SV_Target0; };"
                     "[shader(\"fragment\")] FOut fs_main() {"
                     "FOut o; o.color = float4(1.0, 1.0, 1.0, 1.0); return o; }";

    tc_shader_handle first = tc_shader_register_static_uuid_ex(vs,
                                                               fs,
                                                               nullptr,
                                                               "static_slang_identity_test",
                                                               "static-slang-identity-test",
                                                               TC_SHADER_LANGUAGE_SLANG,
                                                               TC_SHADER_ARTIFACT_REQUIRED);
    REQUIRE(!tc_shader_handle_is_invalid(first));
    auto first_shader_read = termin::TcShaderRead::read(first);
    const tc_shader* first_shader = first_shader_read.get();
    REQUIRE(first_shader != nullptr);

    const uint32_t version = first_shader->version;
    const std::string source_hash = first_shader->source_hash;

    tc_shader_handle second = tc_shader_register_static_uuid_ex(vs,
                                                                fs,
                                                                nullptr,
                                                                "static_slang_identity_test",
                                                                "static-slang-identity-test",
                                                                TC_SHADER_LANGUAGE_SLANG,
                                                                TC_SHADER_ARTIFACT_REQUIRED);
    CHECK(second.index == first.index);
    CHECK(second.generation == first.generation);

    auto second_shader_read = termin::TcShaderRead::read(second);
    const tc_shader* second_shader = second_shader_read.get();
    REQUIRE(second_shader != nullptr);
    CHECK(second_shader->version == version);
    CHECK(std::string(second_shader->source_hash) == source_hash);
    CHECK(tc_shader_get_language(second_shader) == TC_SHADER_LANGUAGE_SLANG);
    CHECK(tc_shader_get_artifact_policy(second_shader) == TC_SHADER_ARTIFACT_REQUIRED);
}

TEST_CASE("retaining an assembled shader as static survives transient owner release") {
    const char* vs = "#version 330 core\nvoid main(){gl_Position=vec4(0.0);}";
    const char* fs = "#version 330 core\nout vec4 c; void main(){c=vec4(1.0);}";
    const tc_shader_create_desc desc = {
        {vs, fs, nullptr, "assembled_static_lifetime_test", nullptr, nullptr, nullptr, nullptr},
        "assembled-static-lifetime-test",
        TC_SHADER_LANGUAGE_GLSL,
        TC_SHADER_ARTIFACT_OPTIONAL};
    tc_shader_handle handle = tc_shader_from_sources_desc(&desc);
    REQUIRE(!tc_shader_handle_is_invalid(handle));

    REQUIRE(tc_shader_retain_static(handle));
    const uint32_t retained_ref_count = tc_shader_owner_count(handle);

    // Repeated promotion is idempotent, and releasing the temporary owner
    // leaves the registry's process-lifetime reference alive.
    REQUIRE(tc_shader_retain_static(handle));
    CHECK(tc_shader_owner_count(handle) == retained_ref_count);
    CHECK(tc_shader_release_handle(handle));
    CHECK(tc_shader_is_valid(handle));
    CHECK(tc_shader_owner_count(handle) == 1);
}

TEST_CASE("tc_shader identity hash separates source languages") {
    const char* vs = "#version 330 core\nvoid main(){gl_Position=vec4(0.0);}";
    const char* fs = "#version 330 core\nout vec4 c; void main(){c=vec4(1.0);}";

    const tc_shader_create_desc glsl_desc = {{vs, fs, nullptr, "identity_glsl", nullptr, nullptr, nullptr, nullptr},
                                             nullptr,
                                             TC_SHADER_LANGUAGE_GLSL,
                                             TC_SHADER_ARTIFACT_OPTIONAL};
    tc_shader_handle glsl = tc_shader_from_sources_desc(&glsl_desc);
    const tc_shader_create_desc slang_desc = {{vs, fs, nullptr, "identity_slang", nullptr, nullptr, nullptr, nullptr},
                                              nullptr,
                                              TC_SHADER_LANGUAGE_SLANG,
                                              TC_SHADER_ARTIFACT_REQUIRED};
    tc_shader_handle slang = tc_shader_from_sources_desc(&slang_desc);

    CHECK(!tc_shader_handle_is_invalid(glsl));
    CHECK(!tc_shader_handle_is_invalid(slang));
    CHECK(glsl.index != slang.index);

    auto glsl_shader_read = termin::TcShaderRead::read(glsl);
    const tc_shader* glsl_shader = glsl_shader_read.get();
    termin::TcShaderEdit slang_shader_draft(slang);
    tc_shader* slang_shader = slang_shader_draft.get();
    CHECK(glsl_shader != nullptr);
    CHECK(slang_shader != nullptr);
    CHECK(std::string(glsl_shader->source_hash) != std::string(slang_shader->source_hash));

    tc_shader_release_handle(slang);
    tc_shader_release_handle(glsl);
}

#ifndef _WIN32
namespace {
    // The same external-process seam as the existing lazy artifact tests. Each
    // invocation appends one record, so concurrent duplicate attempts remain
    // observable even if their compiler-side counters would race.
    struct FailedShaderCompileFixture {
        ScopedTestEnvironmentVariable builtin_root{"TERMIN_BUILTIN_SHADER_ROOT"};
        std::filesystem::path root;
        std::filesystem::path compiler;
        std::filesystem::path include_root;
        tc_shader_handle handle{};
        tc_shader* shader = nullptr;
        termin::ShaderArtifactResolver resolver;

        static constexpr const char* vertex = "import failure_direct;\nvoid main() {}\n";
        static constexpr const char* fragment = "void main() {}\n";

        FailedShaderCompileFixture() {
            namespace fs = std::filesystem;
            const auto unique = std::chrono::steady_clock::now().time_since_epoch().count();
            root = fs::temp_directory_path() / ("termin_failed_shader_" + std::to_string(unique));
            compiler = root / "compiler.sh";
            include_root = root / "include";
            fs::create_directories(include_root);
            builtin_root.set(include_root.string().c_str());
            write(include_root / "failure_direct.slang", "import failure_transitive;\n");
            write(include_root / "failure_transitive.slang", "static const float value = 1;\n");
            write(include_root / "engine.slang", vertex);
            write(compiler,
                  "#!/bin/sh\n"
                  "root=\"$(dirname \"$0\")\"\n"
                  "printf 'attempt\\n' >> \"$root/attempts\"\n"
                  "out=''\n"
                  "while [ \"$#\" -gt 0 ]; do\n"
                  "  if [ \"$1\" = '--output' ]; then shift; out=\"$1\"; fi\n"
                  "  shift\n"
                  "done\n"
                  "if [ -f \"$root/pause\" ]; then sleep 0.05; fi\n"
                  "mkdir -p \"$(dirname \"$out\")\"\n"
                  "if [ ! -f \"$root/succeed\" ]; then\n"
                  "  printf 'PARTIAL' > \"$out\"\n"
                  "  echo 'injected compiler failure' >&2\n"
                  "  exit 7\n"
                  "fi\n"
                  "if [ -f \"$root/empty-output\" ]; then : > \"$out\"; exit 0; fi\n"
                  "printf 'COMPILED' > \"$out\"\n"
                  "printf '{\"version\":1,\"resources\":[]}' > \"$out.layout.json\"\n");
            fs::permissions(compiler, fs::perms::owner_exec, fs::perm_options::add);
            const std::string uuid = "failed-shader-" + std::to_string(unique);
            const tc_shader_create_desc desc = {
                {vertex, fragment, nullptr, "failed_shader", nullptr, nullptr, nullptr, nullptr},
                uuid.c_str(), TC_SHADER_LANGUAGE_SLANG, TC_SHADER_ARTIFACT_REQUIRED};
            handle = tc_shader_from_sources_desc(&desc);
            shader = tc_shader_edit_begin(handle);
            resolver.configure((root / "writable").string(), (root / "cache").string(), compiler.string(),
                               true, {}, {(root / "installed").string()});
        }

        ~FailedShaderCompileFixture() {
            tc_shader_edit_discard(shader);
            tc_shader_release_handle(handle);
            std::filesystem::remove_all(root);
        }

        static void write(const std::filesystem::path& path, const std::string& text) {
            std::filesystem::create_directories(path.parent_path());
            std::ofstream out(path, std::ios::binary);
            out << text;
        }

        int attempts() const {
            const auto text = read_test_text_file(root / "attempts");
            return static_cast<int>(std::count(text.begin(), text.end(), '\n'));
        }

        std::filesystem::path artifact(tgfx::ShaderArtifactTarget target = tgfx::ShaderArtifactTarget::Vulkan,
                                        tgfx::ShaderStage stage = tgfx::ShaderStage::Vertex) const {
            std::string path;
            termin::tgfx2_shader_artifact_path(resolver, shader->uuid, target, stage, path);
            return path;
        }

        tgfx::EngineShaderStageSource engine_source() const {
            return {shader->uuid, "failed_shader", tgfx::ShaderStage::Vertex, "slang", "engine.slang", "main"};
        }

        bool load(std::vector<uint8_t>& out, termin::ShaderArtifactLoadStatus* status = nullptr,
                  tgfx::ShaderArtifactTarget target = tgfx::ShaderArtifactTarget::Vulkan,
                  tgfx::ShaderStage stage = tgfx::ShaderStage::Vertex) {
            return termin::tgfx2_load_or_compile_shader_artifact_for_target(resolver, shader, target, stage, out, status);
        }
    };

    const termin::ShaderArtifactResolver* retry_from_log_resolver = nullptr;
    void retry_failed_shader_from_log(tc_log_level level, const char*) {
        if (level == TC_LOG_ERROR && retry_from_log_resolver)
            retry_from_log_resolver->clear_failed_compilations();
    }

    struct ShaderRetryLogGuard {
        explicit ShaderRetryLogGuard(const termin::ShaderArtifactResolver& resolver) {
            retry_from_log_resolver = &resolver;
            tc_log_set_callback(retry_failed_shader_from_log);
        }
        ~ShaderRetryLogGuard() {
            tc_log_set_callback(nullptr);
            retry_from_log_resolver = nullptr;
        }
    };

    struct ShaderLogCaptureGuard {
        ShaderLogCaptureGuard() { tc_log_capture_start(64); }
        ~ShaderLogCaptureGuard() { tc_log_capture_stop(); }
    };
}

TEST_CASE("scene preparation and device stage reads share artifact keys without sharing a resolver lock") {
    FailedShaderCompileFixture fixture;
    auto source = termin::TcShaderRead::read(fixture.handle);
    REQUIRE(source);
    const auto target = tgfx::ShaderArtifactTarget::Vulkan;
    auto prepare = [&](const tc_shader* shader, std::stop_token stop = {}) {
        const auto resolver = fixture.resolver;
        return tgfx::prepare_shader_artifacts(resolver, {tgfx::BackendType::Vulkan, target, 0, {}}, shader, stop);
    };
    std::stop_source cancelled;
    cancelled.request_stop();
    CHECK_FALSE(prepare(source.get(), cancelled.get_token()));
    CHECK_FALSE(std::filesystem::exists(fixture.root / "attempts"));
    CHECK_FALSE(prepare(source.get()));
    CHECK_EQ(fixture.attempts(), 1);
    fixture.write(fixture.root / "succeed", "");
    REQUIRE(prepare(source.get()));
    CHECK_EQ(fixture.attempts(), 3);
    std::vector<uint8_t> bytes;
    for (auto stage : {tgfx::ShaderStage::Vertex, tgfx::ShaderStage::Fragment}) {
        REQUIRE(fixture.load(bytes, nullptr, target, stage));
        CHECK_EQ(std::string(bytes.begin(), bytes.end()), "COMPILED");
    }
    CHECK_EQ(fixture.attempts(), 3);
    REQUIRE(tc_shader_set_sources(fixture.shader, "void main() { /* changed */ }",
                                  FailedShaderCompileFixture::fragment, nullptr, "failed_shader", nullptr));
    REQUIRE(prepare(fixture.shader));
    CHECK_EQ(fixture.attempts(), 5);
    REQUIRE(fixture.load(bytes));
    CHECK_EQ(fixture.attempts(), 5);
    // The pinned earlier input still has its own identity.
    REQUIRE(prepare(source.get()));
    CHECK_EQ(fixture.attempts(), 7);
}

TEST_CASE("dev compilation keeps stamped shaders out of a built-in artifact tree") {
    FailedShaderCompileFixture fixture;
    REQUIRE(fixture.shader != nullptr);
    const auto offline = fixture.artifact();
    fixture.write(offline, "OFFLINE");
    fixture.write(fixture.root / "writable" / "builtin-shader-artifacts.json", "{}");
    fixture.write(fixture.root / "succeed", "");
    const auto cached = fixture.artifact();
    REQUIRE(cached != offline);
    std::vector<uint8_t> bytes;
    REQUIRE(fixture.load(bytes));
    CHECK_EQ(read_test_text_file(cached), "COMPILED");
    CHECK(std::filesystem::exists(cached.string() + ".layout.json"));
    CHECK_FALSE(std::filesystem::exists(offline.string() + ".artifact"));
    REQUIRE(fixture.load(bytes));
    CHECK_EQ(fixture.attempts(), 1);
    fixture.write(cached.string() + ".artifact", "shader_version=999\n");
    REQUIRE(fixture.load(bytes));
    CHECK_EQ(fixture.attempts(), 2);
    fixture.resolver.set_dev_compile_enabled(false);
    REQUIRE(fixture.load(bytes));
    CHECK_EQ(std::string(bytes.begin(), bytes.end()), "OFFLINE");
}

TEST_CASE("shader artifact failures retry only after changed inputs or explicit retry") {
    using Status = termin::ShaderArtifactLoadStatus;
    FailedShaderCompileFixture fixture;
    REQUIRE(fixture.shader != nullptr);
    std::vector<uint8_t> bytes{'s', 't', 'a', 'l', 'e'};
    Status status = Status::Success;
    ShaderLogCaptureGuard logs;
    CHECK_FALSE(fixture.load(bytes, &status));
    CHECK(status == Status::Failure);
    CHECK(bytes.empty());
    for (int i = 0; i < 20; ++i) {
        bytes = {'s', 't', 'a', 'l', 'e'};
        CHECK_FALSE(fixture.load(bytes, &status));
        CHECK(status == Status::CachedFailure);
        CHECK(bytes.empty());
    }
    CHECK(fixture.attempts() == 1);
    tc_log_record records[64]{};
    const size_t logged = tc_log_capture_drain(records, 64, nullptr);
    size_t failures = 0;
    for (size_t i = 0; i < logged; ++i) {
        if (records[i].level == TC_LOG_ERROR &&
            std::string(records[i].message).find("termin_shaderc failed") != std::string::npos)
            ++failures;
    }
    CHECK(failures == 1);

    fixture.resolver.set_compiler_path(fixture.compiler.string());
    CHECK_FALSE(fixture.load(bytes, &status));
    CHECK(status == Status::CachedFailure);
    CHECK(fixture.attempts() == 1);

    ++fixture.shader->version;
    CHECK_FALSE(fixture.load(bytes, &status));
    CHECK(status == Status::Failure);
    CHECK(fixture.attempts() == 2);
    REQUIRE(tc_shader_set_sources(fixture.shader, "import failure_direct;\nvoid main() { /* edit */ }",
                                  FailedShaderCompileFixture::fragment, nullptr, "failed_shader", nullptr));
    CHECK_FALSE(fixture.load(bytes));
    CHECK(fixture.attempts() == 3);
    fixture.write(fixture.include_root / "failure_transitive.slang", "static const float value = 2;\n");
    CHECK_FALSE(fixture.load(bytes));
    CHECK(fixture.attempts() == 4);
    std::filesystem::last_write_time(fixture.compiler,
        std::filesystem::last_write_time(fixture.compiler) + std::chrono::seconds(1));
    CHECK_FALSE(fixture.load(bytes));
    CHECK(fixture.attempts() == 5);
    fixture.resolver.configure((fixture.root / "writable").string(), (fixture.root / "cache").string(),
                              fixture.compiler.string(), true, {}, {(fixture.root / "installed").string()});
    CHECK_FALSE(fixture.load(bytes));
    CHECK(fixture.attempts() == 6);
    fixture.resolver.set_cache_root((fixture.root / "other-cache").string());
    CHECK_FALSE(fixture.load(bytes));
    CHECK(fixture.attempts() == 7);

    fixture.write(fixture.root / "succeed", "");
    CHECK_FALSE(fixture.load(bytes, &status));
    CHECK(status == Status::CachedFailure);
    fixture.resolver.clear_failed_compilations();
    REQUIRE(fixture.load(bytes, &status));
    CHECK(status == Status::Success);
    CHECK(std::string(bytes.begin(), bytes.end()) == "COMPILED");
    CHECK(fixture.attempts() == 8);

    // An externally supplied current artifact also overrides a prior failure.
    const auto artifact = fixture.artifact();
    const auto metadata = read_test_text_file(artifact.string() + ".artifact");
    std::filesystem::remove(fixture.root / "succeed");
    std::filesystem::remove(artifact);
    CHECK_FALSE(fixture.load(bytes));
    CHECK(fixture.attempts() == 9);
    fixture.write(artifact, "EXTERNAL");
    fixture.write(artifact.string() + ".artifact", metadata);
    REQUIRE(fixture.load(bytes, &status));
    CHECK(status == Status::Success);
    CHECK(std::string(bytes.begin(), bytes.end()) == "EXTERNAL");
    CHECK(fixture.attempts() == 9);
    std::filesystem::remove(artifact);
    CHECK_FALSE(fixture.load(bytes, &status));
    CHECK(status == Status::Failure);
    CHECK(fixture.attempts() == 10);
    CHECK_FALSE(fixture.load(bytes, &status));
    CHECK(status == Status::CachedFailure);
    CHECK(bytes.empty());
    CHECK(fixture.attempts() == 10);
}

TEST_CASE("shader failures isolate stages targets kinds copies and destroyed tc owners") {
    using Status = termin::ShaderArtifactLoadStatus;
    FailedShaderCompileFixture fixture;
    REQUIRE(fixture.shader != nullptr);
    std::vector<uint8_t> bytes;
    Status status;
    CHECK_FALSE(fixture.load(bytes));
    CHECK_FALSE(fixture.load(bytes, nullptr, tgfx::ShaderArtifactTarget::Vulkan, tgfx::ShaderStage::Fragment));
    CHECK_FALSE(fixture.load(bytes, nullptr, tgfx::ShaderArtifactTarget::OpenGL450));
    CHECK_FALSE(fixture.load(bytes, nullptr, tgfx::ShaderArtifactTarget::OpenGL330));
    const auto engine = fixture.engine_source();
    CHECK_FALSE(termin::tgfx2_load_or_compile_engine_shader_stage_artifact_for_target(
        fixture.resolver, engine, tgfx::ShaderArtifactTarget::Vulkan, bytes, &status));
    CHECK(fixture.attempts() == 5);
    CHECK_FALSE(fixture.load(bytes, &status));
    CHECK(status == Status::CachedFailure);
    CHECK_FALSE(termin::tgfx2_load_or_compile_engine_shader_stage_artifact_for_target(
        fixture.resolver, engine, tgfx::ShaderArtifactTarget::Vulkan, bytes, &status));
    CHECK(status == Status::CachedFailure);

    termin::ShaderArtifactResolver copied(fixture.resolver);
    CHECK(copied.revision() == fixture.resolver.revision());
    CHECK(copied.fallback_artifact_roots() == fixture.resolver.fallback_artifact_roots());
    CHECK_FALSE(termin::tgfx2_load_or_compile_shader_artifact_for_target(
        copied, fixture.shader, tgfx::ShaderArtifactTarget::Vulkan, tgfx::ShaderStage::Vertex, bytes, &status));
    CHECK(status == Status::Failure);
    termin::ShaderArtifactResolver assigned;
    assigned = fixture.resolver;
    CHECK(assigned.compiler_path() == fixture.compiler.string());
    CHECK_FALSE(termin::tgfx2_load_or_compile_shader_artifact_for_target(
        assigned, fixture.shader, tgfx::ShaderArtifactTarget::Vulkan, tgfx::ShaderStage::Vertex, bytes, &status));
    CHECK(status == Status::Failure);
    CHECK(fixture.attempts() == 7);
    CHECK_FALSE(fixture.load(bytes, &status));
    CHECK(status == Status::CachedFailure);

    fixture.resolver.clear_failed_tc_shader_compilations({fixture.shader->pool_index, fixture.shader->pool_generation, fixture.shader->version});
    CHECK_FALSE(termin::tgfx2_load_or_compile_engine_shader_stage_artifact_for_target(
        fixture.resolver, engine, tgfx::ShaderArtifactTarget::Vulkan, bytes, &status));
    CHECK(status == Status::CachedFailure);
    CHECK_FALSE(fixture.load(bytes, &status));
    CHECK(status == Status::Failure);
    CHECK(fixture.attempts() == 8);

    fixture.write(fixture.include_root / "engine.slang", "import failure_direct;\nvoid main() { /* edit */ }\n");
    CHECK_FALSE(termin::tgfx2_load_or_compile_engine_shader_stage_artifact_for_target(
        fixture.resolver, engine, tgfx::ShaderArtifactTarget::Vulkan, bytes, &status));
    CHECK(status == Status::Failure);
    CHECK(fixture.attempts() == 9);
}

TEST_CASE("shader failure cache leaves log fallback and layout callbacks outside the mutex") {
    using Status = termin::ShaderArtifactLoadStatus;
    FailedShaderCompileFixture fixture;
    REQUIRE(fixture.shader != nullptr);
    std::vector<uint8_t> bytes;
    Status status;
    {
        ShaderRetryLogGuard retry(fixture.resolver);
        CHECK_FALSE(fixture.load(bytes, &status));
        CHECK(status == Status::Failure);
    }
    CHECK_FALSE(fixture.load(bytes, &status));
    CHECK(status == Status::Failure);
    CHECK(fixture.attempts() == 2);

    // The failed compiler left PARTIAL at primary. Adding an installed artifact
    // without changing configuration must recover before the negative lookup.
    const auto relative = std::filesystem::relative(fixture.artifact(), fixture.root / "writable");
    fixture.write(fixture.root / "installed" / relative, "INSTALLED");
    REQUIRE(fixture.load(bytes, &status));
    CHECK(status == Status::Success);
    CHECK(std::string(bytes.begin(), bytes.end()) == "INSTALLED");
    CHECK(fixture.attempts() == 2);
    std::filesystem::remove(fixture.root / "installed" / relative);
    CHECK_FALSE(fixture.load(bytes, &status));
    CHECK(status == Status::Failure); // successful fallback erased failure
    CHECK(fixture.attempts() == 3);

    const auto engine = fixture.engine_source();
    CHECK_FALSE(termin::tgfx2_load_or_compile_engine_shader_stage_artifact_for_target(
        fixture.resolver, engine, tgfx::ShaderArtifactTarget::Vulkan, bytes, &status));
    CHECK(fixture.attempts() == 4);
    fixture.write(fixture.root / "installed" / relative, "ENGINE-INSTALLED");
    REQUIRE(termin::tgfx2_load_or_compile_engine_shader_stage_artifact_for_target(
        fixture.resolver, engine, tgfx::ShaderArtifactTarget::Vulkan, bytes, &status));
    CHECK(status == Status::Success);
    CHECK(std::string(bytes.begin(), bytes.end()) == "ENGINE-INSTALLED");
    CHECK(fixture.attempts() == 4);
    std::filesystem::remove(fixture.root / "installed" / relative);

    int callback_count = 0;
    fixture.resolver.configure((fixture.root / "writable").string(), (fixture.root / "cache").string(),
        fixture.compiler.string(), true,
        [&](std::string_view path, std::vector<uint8_t>& result) {
            ++callback_count;
            fixture.resolver.clear_failed_compilations();
            const auto text = read_test_text_file(std::filesystem::path(path));
            result.assign(text.begin(), text.end());
            return !result.empty();
        }, {(fixture.root / "installed").string()});
    fixture.write(fixture.root / "installed" / relative, "CALLBACK-FALLBACK");
    REQUIRE(fixture.load(bytes));
    CHECK(callback_count >= 2); // fallback bytes and layout
    std::filesystem::remove(fixture.root / "installed" / relative);
    fixture.write(fixture.root / "succeed", "");
    const int before_layout = callback_count;
    REQUIRE(fixture.load(bytes));
    CHECK(callback_count > before_layout); // primary compile layout outside lock
    fixture.write(fixture.artifact().string() + ".layout.json", "malformed layout");
    CHECK_FALSE(fixture.load(bytes, &status));
    CHECK(status == Status::Failure);
}

TEST_CASE("immutable concurrent shader artifact requests share one compile attempt") {
    using Status = termin::ShaderArtifactLoadStatus;
    FailedShaderCompileFixture fixture;
    REQUIRE(fixture.shader != nullptr);
    fixture.write(fixture.root / "pause", "");
    const auto engine = fixture.engine_source();
    const auto concurrent_loads = [&]() {
        std::promise<void> start;
        const auto ready = start.get_future().share();
        const auto load = [&]() {
            ready.wait();
            std::vector<uint8_t> bytes{'s', 't', 'a', 'l', 'e'};
            Status status = Status::Success;
            const bool success = termin::tgfx2_load_or_compile_engine_shader_stage_artifact_for_target(
                fixture.resolver, engine, tgfx::ShaderArtifactTarget::Vulkan, bytes, &status);
            return std::make_tuple(success, status, bytes);
        };
        auto first = std::async(std::launch::async, load);
        auto second = std::async(std::launch::async, load);
        start.set_value();
        return std::make_pair(first.get(), second.get());
    };
    const auto failures = concurrent_loads();
    CHECK_FALSE(std::get<0>(failures.first));
    CHECK_FALSE(std::get<0>(failures.second));
    CHECK(std::get<2>(failures.first).empty());
    CHECK(std::get<2>(failures.second).empty());
    CHECK((std::get<1>(failures.first) == Status::Failure && std::get<1>(failures.second) == Status::CachedFailure) ||
          (std::get<1>(failures.second) == Status::Failure && std::get<1>(failures.first) == Status::CachedFailure));
    CHECK(fixture.attempts() == 1);

    fixture.write(fixture.root / "succeed", "");
    fixture.resolver.clear_failed_compilations();
    const auto successes = concurrent_loads();
    CHECK(std::get<0>(successes.first));
    CHECK(std::get<0>(successes.second));
    CHECK(std::get<1>(successes.first) == Status::Success);
    CHECK(std::get<1>(successes.second) == Status::Success);
    CHECK(std::get<2>(successes.first) == std::get<2>(successes.second));
    CHECK(fixture.attempts() == 2);
}

#ifndef __EMSCRIPTEN__
TEST_CASE("two player processes sharing a cold shader cache publish one artifact") {
    FailedShaderCompileFixture fixture;
    REQUIRE(fixture.shader != nullptr);
    fixture.write(fixture.root / "pause", "");
    fixture.write(fixture.root / "succeed", "");
    const auto load = [&fixture]() {
        std::vector<uint8_t> bytes;
        return fixture.load(bytes) && std::string(bytes.begin(), bytes.end()) == "COMPILED" &&
               read_test_text_file(fixture.artifact().string() + ".layout.json") == R"({"version":1,"resources":[]})";
    };

    const auto child = ::fork();
    REQUIRE(child >= 0);
    if (child == 0)
        ::_exit(load() ? 0 : 1);
    const bool success = load();
    int status = 0;
    REQUIRE(::waitpid(child, &status, 0) == child);
    CHECK(success);
    CHECK(WIFEXITED(status));
    CHECK(WEXITSTATUS(status) == 0);
    CHECK(fixture.attempts() == 1);
}
#endif

TEST_CASE("successful shader compiler with empty output logs an error even in verbose mode") {
    using Status = termin::ShaderArtifactLoadStatus;
    FailedShaderCompileFixture fixture;
    REQUIRE(fixture.shader != nullptr);
    ScopedTestEnvironmentVariable verbose{"TERMIN_SHADER_VERBOSE"};
    verbose.set("1");
    fixture.write(fixture.root / "succeed", "");
    fixture.write(fixture.root / "empty-output", "");
    ShaderLogCaptureGuard logs;
    std::vector<uint8_t> bytes;
    Status status;
    CHECK_FALSE(fixture.load(bytes, &status));
    CHECK(status == Status::Failure);
    CHECK(bytes.empty());
    tc_log_record records[64]{};
    const size_t count = tc_log_capture_drain(records, 64, nullptr);
    size_t errors = 0;
    for (size_t i = 0; i < count; ++i) {
        if (records[i].level == TC_LOG_ERROR &&
            std::string(records[i].message).find("failed to read compiler output") != std::string::npos)
            ++errors;
    }
    CHECK(errors == 1);
    CHECK_FALSE(fixture.load(bytes, &status));
    CHECK(status == Status::CachedFailure);
    CHECK(fixture.attempts() == 1);
}
#endif

#ifndef _WIN32
TEST_CASE("tgfx2 shader runtime lazily compiles stale artifacts in dev mode") {
    namespace fs = std::filesystem;

    const auto unique = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::string shader_uuid = "lazy-dev-compile-shader-" + std::to_string(unique);
    const fs::path root = fs::temp_directory_path() / ("termin_tgfx2_lazy_shader_" + std::to_string(unique));
    const fs::path artifact_root = root / "assets";
    const fs::path cache_root = root / "cache";
    const fs::path include_root = root / "include";
    const fs::path compiler = root / "fake_termin_shaderc.sh";
    fs::create_directories(include_root);
    ShaderRuntimeTestGuard runtime_config_guard{root};
    setenv("TERMIN_BUILTIN_SHADER_ROOT", include_root.string().c_str(), 1);

    fs::create_directories(include_root / "sub");
    const auto outer = include_root / "sub/outer.slang";
    const auto inner = include_root / "sub/inner.slang";
    std::ofstream(outer) << "# include \"inner.slang\"\n";
    std::ofstream(inner) << "import test_direct;\n";
    std::ofstream(include_root / "inner.slang") << "// shadowed by sub/inner.slang\n";
    {
        std::ofstream out(include_root / "test_direct.slang", std::ios::binary);
        out << "import test_transitive;\n";
    }
    {
        std::ofstream out(include_root / "test_transitive.slang", std::ios::binary);
        out << "static const float imported_value = 1.0;\n";
    }

    {
        std::ofstream out(compiler, std::ios::binary);
        out << "#!/bin/sh\n"
            << "printf '%s\\n' \"$@\" > \"$(dirname \"$0\")/compile_args.txt\"\n"
            << "out=''\n"
            << "while [ \"$#\" -gt 0 ]; do\n"
            << "  if [ \"$1\" = '--output' ]; then shift; out=\"$1\"; fi\n"
            << "  shift\n"
            << "done\n"
            << "if [ -z \"$out\" ]; then exit 9; fi\n"
            << "mkdir -p \"$(dirname \"$out\")\"\n"
            << "count_file=\"$(dirname \"$0\")/compile_count.txt\"\n"
            << "count=0\n"
            << "if [ -f \"$count_file\" ]; then count=$(cat \"$count_file\"); fi\n"
            << "count=$((count + 1))\n"
            << "printf '%s' \"$count\" > \"$count_file\"\n"
            << "printf 'SPIRV' > \"$out\"\n"
            << "printf '{\"version\":1,\"resources\":[],\"compile_count\":%s}' \"$count\" > \"$out.layout.json\"\n";
    }
    fs::permissions(
        compiler, fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec, fs::perm_options::add);

    const char* vs = R"(
// #include "not_an_input.slang"
/* import missing; */
#include "sub/outer.slang"
struct VSOut {
    float4 position : SV_Position;
};
VSOut main(uint vertex_id : SV_VertexID) {
    VSOut outp;
    outp.position = float4(0.0, 0.0, 0.0, 1.0);
    return outp;
}
)";
    const char* fs_src = R"(
float4 main() : SV_Target {
    return float4(1.0, 0.0, 1.0, 1.0);
}
)";

    const tc_shader_create_desc shader_desc = {
        {vs, fs_src, nullptr, "lazy_dev_compile_shader", nullptr, nullptr, nullptr, nullptr},
        shader_uuid.c_str(),
        TC_SHADER_LANGUAGE_SLANG,
        TC_SHADER_ARTIFACT_REQUIRED};
    tc_shader_handle handle = tc_shader_from_sources_desc(&shader_desc);
    CHECK(!tc_shader_handle_is_invalid(handle));
    termin::TcShaderEdit shader_draft(handle);
    tc_shader* shader = shader_draft.get();
    CHECK(shader != nullptr);

    termin::tgfx2_set_shader_artifact_root(artifact_root.string().c_str());
    termin::tgfx2_set_shader_cache_root(cache_root.string().c_str());
    termin::tgfx2_set_shader_compiler_path(compiler.string().c_str());
    termin::tgfx2_set_shader_dev_compile_enabled(true);

    std::vector<uint8_t> bytes;
    CHECK(termin::tgfx2_load_or_compile_shader_artifact_for_backend(
        shader, tgfx::BackendType::Vulkan, tgfx::ShaderStage::Vertex, bytes));
    CHECK(bytes == std::vector<uint8_t>({'S', 'P', 'I', 'R', 'V'}));

    const std::string actual_shader_uuid = shader->uuid;
    const fs::path artifact = artifact_root / "shaders" / "vulkan" / (actual_shader_uuid + ".vert.spv");
    const fs::path metadata = fs::path(artifact.string() + ".artifact");
    const fs::path legacy_metadata = fs::path(artifact.string() + ".meta");
    const fs::path source = cache_root / "source" / (actual_shader_uuid + ".vert.slang");
    CHECK(fs::exists(artifact));
    CHECK(fs::exists(metadata));
    CHECK(!fs::exists(legacy_metadata));
    CHECK(fs::exists(source));
    CHECK(read_test_text_file(metadata).find("artifact_metadata_schema=2\n") != std::string::npos);
    CHECK(read_test_text_file(metadata).find("layout_schema=5\n") != std::string::npos);
    CHECK(read_test_text_file(metadata).find("shader_compiler=") != std::string::npos);
    CHECK(read_test_text_file(metadata).find("dependency_hash=") != std::string::npos);

    bytes.clear();
    CHECK(termin::tgfx2_load_or_compile_shader_artifact_for_backend(
        shader, tgfx::BackendType::Vulkan, tgfx::ShaderStage::Vertex, bytes));
    CHECK(bytes == std::vector<uint8_t>({'S', 'P', 'I', 'R', 'V'}));
    CHECK(read_test_text_file(root / "compile_count.txt") == "1");
    CHECK(read_test_text_file(root / "compile_args.txt").find("--layout-scheme") == std::string::npos);
    CHECK(read_test_text_file(source).find("VSOut main") != std::string::npos);

    {
        std::ofstream out(include_root / "test_transitive.slang", std::ios::binary);
        out << "static const float imported_value = 2.0;\n";
    }
    bytes.clear();
    CHECK(termin::tgfx2_load_or_compile_shader_artifact_for_backend(
        shader, tgfx::BackendType::Vulkan, tgfx::ShaderStage::Vertex, bytes));
    CHECK(read_test_text_file(root / "compile_count.txt") == "2");
    CHECK(read_test_text_file(fs::path(artifact.string() + ".layout.json")).find("\"compile_count\":2") !=
          std::string::npos);

    {
        std::ofstream out(include_root / "test_direct.slang", std::ios::binary);
        out << "import test_transitive;\n// direct dependency changed\n";
    }
    bytes.clear();
    CHECK(termin::tgfx2_load_or_compile_shader_artifact_for_backend(
        shader, tgfx::BackendType::Vulkan, tgfx::ShaderStage::Vertex, bytes));
    CHECK(read_test_text_file(root / "compile_count.txt") == "3");

    fs::remove(include_root / "test_transitive.slang");
    bytes.clear();
    CHECK_FALSE(termin::tgfx2_load_or_compile_shader_artifact_for_backend(
        shader, tgfx::BackendType::Vulkan, tgfx::ShaderStage::Vertex, bytes));
    CHECK(bytes.empty());
    CHECK(read_test_text_file(root / "compile_count.txt") == "3");
    {
        std::ofstream out(include_root / "test_transitive.slang", std::ios::binary);
        out << "static const float imported_value = 2.0;\n";
    }

    const auto compiler_mtime = fs::last_write_time(compiler);
    fs::last_write_time(compiler, compiler_mtime + std::chrono::seconds(1));
    bytes.clear();
    CHECK(termin::tgfx2_load_or_compile_shader_artifact_for_backend(
        shader, tgfx::BackendType::Vulkan, tgfx::ShaderStage::Vertex, bytes));
    CHECK(bytes == std::vector<uint8_t>({'S', 'P', 'I', 'R', 'V'}));
    CHECK(read_test_text_file(root / "compile_count.txt") == "4");

    const auto reload = [&] {
        bytes.clear();
        return termin::tgfx2_load_or_compile_shader_artifact_for_backend(
            shader, tgfx::BackendType::Vulkan, tgfx::ShaderStage::Vertex, bytes);
    };
    std::ofstream(include_root / "inner.slang") << "// still shadowed\n";
    REQUIRE(reload());
    CHECK(read_test_text_file(root / "compile_count.txt") == "4");
    std::ofstream(inner) << "import test_direct;\n// edited nested include\n";
    REQUIRE(reload());
    REQUIRE(reload());
    CHECK(read_test_text_file(root / "compile_count.txt") == "5");
    std::ofstream(outer) << "#include \"inner.slang\"\n// edited direct include\n";
    REQUIRE(reload());
    CHECK(read_test_text_file(root / "compile_count.txt") == "6");
    CHECK(read_test_text_file(fs::path(artifact.string() + ".layout.json")).find("\"compile_count\":6") !=
          std::string::npos);
    fs::remove(outer);
    CHECK_FALSE(reload());
    CHECK(bytes.empty());
    CHECK(read_test_text_file(root / "compile_count.txt") == "6");

    tc_shader_release_handle(handle);
    unsetenv("TERMIN_BUILTIN_SHADER_ROOT");
}
#endif

#ifndef _WIN32
TEST_CASE("tgfx2 shader runtime returns generated D3D11 bytecode") {
    namespace fs = std::filesystem;

    const auto unique = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::string shader_uuid = "d3d11-dev-compile-shader-" + std::to_string(unique);
    const fs::path root = fs::temp_directory_path() / ("termin_tgfx2_d3d11_dev_shader_" + std::to_string(unique));
    const fs::path artifact_root = root / "assets";
    const fs::path cache_root = root / "cache";
    const fs::path compiler = root / "fake_termin_shaderc.sh";
    fs::create_directories(root);
    ShaderRuntimeTestGuard runtime_config_guard{root};

    {
        std::ofstream out(compiler, std::ios::binary);
        out << "#!/bin/sh\n"
            << "out=''\n"
            << "stage=''\n"
            << "while [ \"$#\" -gt 0 ]; do\n"
            << "  if [ \"$1\" = '--output' ]; then shift; out=\"$1\"; fi\n"
            << "  if [ \"$1\" = '--stage' ]; then shift; stage=\"$1\"; fi\n"
            << "  shift\n"
            << "done\n"
            << "if [ -z \"$out\" ] || [ -z \"$stage\" ]; then exit 9; fi\n"
            << "mkdir -p \"$(dirname \"$out\")\"\n"
            << "printf 'DXBC-%s' \"$stage\" > \"$out\"\n"
            << "printf '{\"version\":1,\"resources\":[]}' > \"$out.layout.json\"\n"
            << "printf '%s\\n' \"$stage\" >> \"$(dirname \"$0\")/compiled_stages.txt\"\n";
    }
    fs::permissions(
        compiler, fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec, fs::perm_options::add);

    const tc_shader_create_desc shader_desc = {{"float4 main(uint vertex_id : SV_VertexID) : SV_Position { return 0; }",
                                                "float4 main() : SV_Target0 { return 1; }",
                                                nullptr,
                                                "d3d11_dev_compile_shader",
                                                nullptr,
                                                nullptr,
                                                nullptr,
                                                nullptr},
                                               shader_uuid.c_str(),
                                               TC_SHADER_LANGUAGE_HLSL,
                                               TC_SHADER_ARTIFACT_REQUIRED};
    tc_shader_handle handle = tc_shader_from_sources_desc(&shader_desc);
    REQUIRE(!tc_shader_handle_is_invalid(handle));
    termin::TcShaderEdit shader_draft(handle);
    tc_shader* shader = shader_draft.get();
    REQUIRE(shader != nullptr);

    termin::tgfx2_set_shader_artifact_root(artifact_root.string().c_str());
    termin::tgfx2_set_shader_cache_root(cache_root.string().c_str());
    termin::tgfx2_set_shader_compiler_path(compiler.string().c_str());
    termin::tgfx2_set_shader_dev_compile_enabled(true);

    std::vector<uint8_t> vertex_bytes;
    REQUIRE(termin::tgfx2_load_or_compile_shader_artifact_for_backend(
        shader, tgfx::BackendType::D3D11, tgfx::ShaderStage::Vertex, vertex_bytes));
    CHECK(vertex_bytes == std::vector<uint8_t>({'D', 'X', 'B', 'C', '-', 'v', 'e', 'r', 't', 'e', 'x'}));

    std::vector<uint8_t> fragment_bytes;
    REQUIRE(termin::tgfx2_load_or_compile_shader_artifact_for_backend(
        shader, tgfx::BackendType::D3D11, tgfx::ShaderStage::Fragment, fragment_bytes));
    CHECK(fragment_bytes == std::vector<uint8_t>({'D', 'X', 'B', 'C', '-', 'f', 'r', 'a', 'g', 'm', 'e', 'n', 't'}));

    const fs::path shader_root = artifact_root / "shaders" / "d3d11";
    CHECK(fs::is_regular_file(shader_root / (std::string(shader->uuid) + ".vs.cso")));
    CHECK(fs::is_regular_file(shader_root / (std::string(shader->uuid) + ".ps.cso")));
    CHECK(read_test_text_file(root / "compiled_stages.txt") == "vertex\nfragment\n");

    tc_shader_release_handle(handle);
}
#endif

#ifndef _WIN32
TEST_CASE("tgfx2 engine shader artifact metadata invalidates stale layout schema") {
    namespace fs = std::filesystem;

    const auto unique = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path root = fs::temp_directory_path() / ("termin_tgfx2_engine_schema_" + std::to_string(unique));
    const fs::path artifact_root = root / "assets";
    const fs::path cache_root = root / "cache";
    const fs::path include_root = root / "include";
    const fs::path compiler = root / "fake_termin_shaderc.sh";
    fs::create_directories(include_root);
    ShaderRuntimeTestGuard runtime_config_guard{root};

    {
        std::ofstream out(compiler, std::ios::binary);
        out << "#!/bin/sh\n"
            << "out=''\n"
            << "while [ \"$#\" -gt 0 ]; do\n"
            << "  if [ \"$1\" = '--output' ]; then shift; out=\"$1\"; fi\n"
            << "  shift\n"
            << "done\n"
            << "if [ -z \"$out\" ]; then exit 9; fi\n"
            << "count_file='" << (root / "compile_count.txt").string() << "'\n"
            << "count=0\n"
            << "if [ -f \"$count_file\" ]; then count=$(cat \"$count_file\"); fi\n"
            << "count=$((count + 1))\n"
            << "printf '%s' \"$count\" > \"$count_file\"\n"
            << "mkdir -p \"$(dirname \"$out\")\"\n"
            << "printf 'SPIRV%s' \"$count\" > \"$out\"\n";
    }
    fs::permissions(
        compiler, fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec, fs::perm_options::add);

    const tgfx::EngineShaderStageSource& shader = tgfx::engine_fullscreen_quad_vertex_shader();
    std::string source_filename = shader.source_resource_path;
    const std::string builtin_prefix = "builtin_shaders/";
    if (source_filename.rfind(builtin_prefix, 0) == 0) {
        source_filename.erase(0, builtin_prefix.size());
    }
    {
        std::ofstream out(include_root / source_filename, std::ios::binary);
        out << "#include <engine_direct.slang>\nvoid main() {}\n";
    }
    {
        std::ofstream out(include_root / "engine_direct.slang", std::ios::binary);
        out << "import engine_transitive;\n";
    }
    {
        std::ofstream out(include_root / "engine_transitive.slang", std::ios::binary);
        out << "static const float engine_value = 1.0;\n";
    }
    setenv("TERMIN_BUILTIN_SHADER_ROOT", include_root.string().c_str(), 1);
    const fs::path artifact = artifact_root / "shaders" / "vulkan" / (std::string(shader.uuid) + ".vert.spv");
    const fs::path metadata = fs::path(artifact.string() + ".artifact");

    termin::tgfx2_set_shader_artifact_root(artifact_root.string().c_str());
    termin::tgfx2_set_shader_cache_root(cache_root.string().c_str());
    termin::tgfx2_set_shader_compiler_path(compiler.string().c_str());
    termin::tgfx2_set_shader_dev_compile_enabled(true);

    std::vector<uint8_t> bytes;
    REQUIRE(termin::tgfx2_load_or_compile_engine_shader_stage_artifact_for_backend(
        shader, tgfx::BackendType::Vulkan, bytes));
    CHECK(bytes == std::vector<uint8_t>({'S', 'P', 'I', 'R', 'V', '1'}));
    CHECK(read_test_text_file(metadata).find("artifact_metadata_schema=2\n") != std::string::npos);
    CHECK(read_test_text_file(metadata).find("layout_schema=5\n") != std::string::npos);

    {
        std::ofstream out(include_root / "engine_transitive.slang", std::ios::binary);
        out << "static const float engine_value = 2.0;\n";
    }
    bytes.clear();
    REQUIRE(termin::tgfx2_load_or_compile_engine_shader_stage_artifact_for_backend(
        shader, tgfx::BackendType::Vulkan, bytes));
    CHECK(bytes == std::vector<uint8_t>({'S', 'P', 'I', 'R', 'V', '2'}));
    CHECK(read_test_text_file(root / "compile_count.txt") == "2");

    {
        std::string stale_metadata = read_test_text_file(metadata);
        const std::string schema_line = "layout_schema=5\n";
        const size_t pos = stale_metadata.find(schema_line);
        REQUIRE(pos != std::string::npos);
        stale_metadata.erase(pos, schema_line.size());
        std::ofstream out(metadata, std::ios::binary);
        out << stale_metadata;
    }

    bytes.clear();
    REQUIRE(termin::tgfx2_load_or_compile_engine_shader_stage_artifact_for_backend(
        shader, tgfx::BackendType::Vulkan, bytes));
    CHECK(bytes == std::vector<uint8_t>({'S', 'P', 'I', 'R', 'V', '3'}));
    CHECK(read_test_text_file(root / "compile_count.txt") == "3");
    unsetenv("TERMIN_BUILTIN_SHADER_ROOT");
}
#endif

TEST_CASE("tgfx2 shader runtime loads D3D11 resource placement sidecar") {
    namespace fs = std::filesystem;

    const auto unique = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::string shader_uuid = "d3d11-layout-sidecar-shader-" + std::to_string(unique);
    const fs::path root = fs::temp_directory_path() / ("termin_tgfx2_d3d11_layout_sidecar_" + std::to_string(unique));
    const fs::path artifact_root = root / "assets";
    const fs::path shader_dir = artifact_root / "shaders" / "d3d11";
    fs::create_directories(shader_dir);

    ShaderRuntimeTestGuard guard;
    guard.root = root;

    const tc_shader_create_desc shader_desc = {{"",
                                                "float4 main() : SV_Target0 { return 1; }",
                                                nullptr,
                                                "d3d11_layout_sidecar_shader",
                                                nullptr,
                                                nullptr,
                                                nullptr,
                                                nullptr},
                                               shader_uuid.c_str(),
                                               TC_SHADER_LANGUAGE_SLANG,
                                               TC_SHADER_ARTIFACT_REQUIRED};
    tc_shader_handle handle = tc_shader_from_sources_desc(&shader_desc);
    CHECK(!tc_shader_handle_is_invalid(handle));
    termin::TcShaderEdit shader_draft(handle);
    tc_shader* shader = shader_draft.get();
    REQUIRE(shader != nullptr);

    const fs::path artifact = shader_dir / (std::string(shader->uuid) + ".ps.cso");
    {
        std::ofstream out(artifact, std::ios::binary);
        out << "CSO";
    }
    {
        std::ofstream out(fs::path(artifact.string() + ".layout.json"), std::ios::binary);
        out << "{\n"
            << "  \"version\": 2,\n"
            << "  \"language\": \"slang\",\n"
            << "  \"target\": \"d3d11\",\n"
            << "  \"stage\": \"fragment\",\n"
            << "  \"resources\": [\n"
            << "    {\"name\": \"material\", \"kind\": \"constant_buffer\", "
            << "\"scope\": \"material\", \"set\": 0, \"binding\": 1, " << "\"stage_mask\": 2, \"size\": 16, "
            << "\"d3d11\": {\"register_class\": \"b\", \"register_index\": 1}},\n"
            << "    {\"name\": \"albedo_texture\", \"kind\": \"texture\", "
            << "\"scope\": \"material\", \"set\": 0, \"binding\": 4, " << "\"stage_mask\": 2, \"size\": 0, "
            << "\"d3d11\": {\"register_class\": \"t\", \"register_index\": 4, "
            << "\"sampler_register_index\": 0, \"scalar_sampler_for_texture_array\": true}},\n"
            << "    {\"name\": \"split_texture\", \"kind\": \"texture\", \"scope\": \"pass\", "
            << "\"set\": 0, \"binding\": 21, \"stage_mask\": 2, "
            << "\"d3d11\": {\"register_class\": \"t\", \"register_index\": 21, \"sampler_register_index\": null}}\n"
            << "  ]\n"
            << "}\n";
    }

    termin::tgfx2_set_shader_artifact_root(artifact_root.string().c_str());
    termin::tgfx2_set_shader_dev_compile_enabled(false);

    std::vector<uint8_t> bytes;
    REQUIRE(termin::tgfx2_load_or_compile_shader_artifact_for_backend(
        shader, tgfx::BackendType::D3D11, tgfx::ShaderStage::Fragment, bytes));

    const tc_shader_resource_binding* material = tc_shader_find_resource_binding(shader, TC_SHADER_RESOURCE_MATERIAL);
    REQUIRE(material != nullptr);
    CHECK_EQ(material->kind, TC_SHADER_RESOURCE_CONSTANT_BUFFER);
    CHECK_EQ(material->scope, TC_SHADER_RESOURCE_SCOPE_MATERIAL);
    CHECK_EQ(material->has_d3d11_placement, 1u);
    CHECK_EQ(material->d3d11.register_class, TC_SHADER_D3D11_REGISTER_B);
    CHECK_EQ(material->d3d11.register_index, 1u);

    const tc_shader_resource_binding* texture = tc_shader_find_resource_binding(shader, "albedo_texture");
    REQUIRE(texture != nullptr);
    CHECK_EQ(texture->kind, TC_SHADER_RESOURCE_TEXTURE);
    CHECK_EQ(texture->has_d3d11_placement, 1u);
    CHECK_EQ(texture->d3d11.register_class, TC_SHADER_D3D11_REGISTER_T);
    CHECK_EQ(texture->d3d11.register_index, 4u);
    CHECK_EQ(texture->d3d11_sampler_mode, TC_SHADER_D3D11_SAMPLER_EXPLICIT);
    CHECK_EQ(texture->d3d11_sampler_register_index, 0u);
    CHECK_EQ(texture->d3d11_scalar_sampler_for_texture_array, 1u);

    tgfx::BackendBindingPlan plan;
    std::string error;
    REQUIRE(tgfx::build_backend_binding_plan(tgfx::BackendType::D3D11,
                                             tc_shader_resource_bindings(shader),
                                             tc_shader_resource_binding_count(shader),
                                             plan,
                                             &error));
    REQUIRE(plan.entries.size() == 3);
    const auto split_entry =
        std::find_if(plan.entries.begin(), plan.entries.end(), [](const tgfx::BackendBindingPlanEntry& entry) {
            return entry.resource.name == "split_texture";
        });
    REQUIRE(split_entry != plan.entries.end());
    CHECK(split_entry->placement.d3d11.sampler_mode == tgfx::D3D11SamplerMode::None);
    const auto texture_entry =
        std::find_if(plan.entries.begin(), plan.entries.end(), [](const tgfx::BackendBindingPlanEntry& entry) {
            return entry.resource.name == "albedo_texture";
        });
    REQUIRE(texture_entry != plan.entries.end());
    CHECK(texture_entry->placement.d3d11.scalar_sampler_for_texture_array);
    CHECK(texture_entry->placement.d3d11.sampler_slot(15) == 0u);

    tc_shader_release_handle(handle);
}

#ifndef _WIN32
TEST_CASE("tgfx2 shader runtime loads resource layout sidecar") {
    namespace fs = std::filesystem;

    const auto unique = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::string shader_uuid = "layout-sidecar-shader-" + std::to_string(unique);
    const fs::path root = fs::temp_directory_path() / ("termin_tgfx2_layout_sidecar_" + std::to_string(unique));
    const fs::path artifact_root = root / "assets";
    const fs::path cache_root = root / "cache";
    const fs::path compiler = root / "fake_termin_shaderc.sh";
    fs::create_directories(root);

    {
        std::ofstream out(compiler, std::ios::binary);
        out << "#!/bin/sh\n"
            << "out=''\n"
            << "while [ \"$#\" -gt 0 ]; do\n"
            << "  if [ \"$1\" = '--output' ]; then shift; out=\"$1\"; fi\n"
            << "  shift\n"
            << "done\n"
            << "if [ -z \"$out\" ]; then exit 9; fi\n"
            << "mkdir -p \"$(dirname \"$out\")\"\n"
            << "printf 'SPIRV' > \"$out\"\n"
            << "cat > \"$out.layout.json\" <<'JSON'\n"
            << "{\n"
            << "  \"version\": 1,\n"
            << "  \"language\": \"slang\",\n"
            << "  \"target\": \"vulkan\",\n"
            << "  \"stage\": \"fragment\",\n"
            << "  \"resources\": [\n"
            << "    {\"name\": \"material\", \"kind\": \"constant_buffer\", \"scope\": \"material\", \"set\": 2, "
               "\"binding\": 7, \"stage_mask\": 2, \"size\": 16}\n"
            << "  ]\n"
            << "}\n"
            << "JSON\n";
    }
    fs::permissions(
        compiler, fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec, fs::perm_options::add);

    const char* fs_src = R"(
float4 main() : SV_Target {
    return float4(1.0, 0.0, 1.0, 1.0);
}
)";

    const tc_shader_create_desc shader_desc = {
        {"", fs_src, nullptr, "layout_sidecar_shader", nullptr, nullptr, nullptr, nullptr},
        shader_uuid.c_str(),
        TC_SHADER_LANGUAGE_SLANG,
        TC_SHADER_ARTIFACT_REQUIRED};
    tc_shader_handle handle = tc_shader_from_sources_desc(&shader_desc);
    CHECK(!tc_shader_handle_is_invalid(handle));
    termin::TcShaderEdit shader_draft(handle);
    tc_shader* shader = shader_draft.get();
    REQUIRE(shader != nullptr);

    tc_material_ubo_entry entry{};
    std::snprintf(entry.name, sizeof(entry.name), "%s", "u_strength");
    std::snprintf(entry.property_type, sizeof(entry.property_type), "%s", "Float");
    entry.offset = 0;
    entry.size = 4;
    tc_shader_set_material_ubo_layout(shader, &entry, 1, 16);

    termin::tgfx2_set_shader_artifact_root(artifact_root.string().c_str());
    termin::tgfx2_set_shader_cache_root(cache_root.string().c_str());
    termin::tgfx2_set_shader_compiler_path(compiler.string().c_str());
    termin::tgfx2_set_shader_dev_compile_enabled(true);

    std::vector<uint8_t> bytes;
    CHECK(termin::tgfx2_load_or_compile_shader_artifact_for_backend(
        shader, tgfx::BackendType::Vulkan, tgfx::ShaderStage::Fragment, bytes));

    const tc_shader_resource_binding* binding = tc_shader_find_resource_binding(shader, TC_SHADER_RESOURCE_MATERIAL);
    REQUIRE(binding != nullptr);
    CHECK(binding->kind == TC_SHADER_RESOURCE_CONSTANT_BUFFER);
    CHECK(binding->scope == TC_SHADER_RESOURCE_SCOPE_MATERIAL);
    CHECK(binding->set == 2u);
    CHECK(binding->binding == 7u);
    CHECK(binding->size == 16u);
    CHECK((binding->stage_mask & TC_SHADER_STAGE_FRAGMENT) != 0u);

    termin::tgfx2_set_shader_dev_compile_enabled(false);
    termin::tgfx2_set_shader_compiler_path("");
    termin::tgfx2_set_shader_cache_root("");
    termin::tgfx2_set_shader_artifact_root("");
    tc_shader_release_handle(handle);
    fs::remove_all(root);
}
#endif
