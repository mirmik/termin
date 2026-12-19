#include <termin/runtime/runtime_package.hpp>

#include "runtime_package_manifest.hpp"
#include "runtime_package_resources.hpp"

#include <array>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <unordered_set>
#include <utility>

#include <tcbase/tc_log.h>
#include <tcbase/trent/json.h>
#include <termin/bootstrap/bootstrap.hpp>
#include <termin/entity/entity_classification_registry.hpp>

extern "C" {
#include <core/tc_component.h>
}

namespace termin::runtime {

    namespace {

        using detail::dict_get;
        using detail::number_field;
        using detail::read_text_file;
        using detail::string_field;

        std::string resource_label(const nos::trent& entry) {
            const std::string type = string_field(entry, "type", "<missing-type>");
            const std::string path = string_field(entry, "path", "<missing-path>");
            return type + ":" + path;
        }

        void validate_minimal_entity_types(const nos::trent& entity, const std::string& scene_path) {
            const nos::trent* components = dict_get(entity, "components");
            if (components && components->is_list()) {
                for (const nos::trent& component : components->as_list()) {
                    const std::string type = string_field(component, "type");
                    if (!type.empty() && !tc_component_registry_has(type.c_str())) {
                        throw std::runtime_error("minimal runtime profile does not register component type '" + type +
                                                 "' required by packaged scene '" + scene_path + "'");
                    }
                }
            }
            const nos::trent* children = dict_get(entity, "children");
            if (children && children->is_list()) {
                for (const nos::trent& child : children->as_list()) {
                    validate_minimal_entity_types(child, scene_path);
                }
            }
        }

        void validate_minimal_scene(const nos::trent& scene, const std::string& scene_path) {
            const nos::trent* extensions = dict_get(scene, "extensions");
            if (extensions && extensions->is_dict() && !extensions->as_dict().empty()) {
                throw std::runtime_error("minimal runtime profile does not register scene extensions required by '" +
                                         scene_path + "'");
            }
            const nos::trent* entities = dict_get(scene, "entities");
            if (!entities || !entities->is_list()) {
                return;
            }
            for (const nos::trent& entity : entities->as_list()) {
                validate_minimal_entity_types(entity, scene_path);
            }
        }

        TcSceneRef load_runtime_scene(const std::shared_ptr<RuntimePackageReader>& reader,
                                      const std::string& rel_path,
                                      const RuntimePackageLoadOptions& options,
                                      TcSceneRef scene = {},
                                      std::stop_token stop = {}) {
            const std::string scene_json = read_text_file(*reader, rel_path);
            nos::trent scene_data;
            try {
                scene_data = nos::json::parse(scene_json);
            } catch (const std::exception& ex) {
                throw std::runtime_error("failed to parse packaged runtime scene '" + rel_path + "': " + ex.what());
            }
            if (options.bootstrap_profile == bootstrap::RuntimeBootstrapProfile::Minimal) {
                validate_minimal_scene(scene_data, rel_path);
            }
            if (stop.stop_requested())
                return {};
            const bool owned = !scene.valid();
            const auto uuid = string_field(scene_data, "uuid");
            if (owned)
                scene = TcSceneRef::create("runtime-scene", uuid);
            else if (!uuid.empty())
                scene.set_uuid(uuid);
            if (!scene.valid()) {
                throw std::runtime_error("failed to create runtime scene");
            }
            try {
                for (tc_scene_ext_type_id type_id : options.scene_extensions) {
                    if (tc_scene_ext_has(scene.handle(), type_id)) {
                        continue;
                    }
                    if (!tc_scene_ext_attach(scene.handle(), type_id)) {
                        const char* debug_name = tc_scene_ext_type_debug_name(type_id);
                        throw std::runtime_error("failed to attach required scene extension '" +
                                                 std::string(debug_name ? debug_name : "<unregistered>") + "' (" +
                                                 std::to_string(type_id) + ") to packaged scene '" + rel_path + "'");
                    }
                }
                detail::attach_package_reader(scene.handle(), reader);
                scene.set_source_path(reader->describe(rel_path));
                scene.load_from_data(scene_data);
            } catch (...) {
                if (owned)
                    scene.destroy();
                throw;
            }
            return scene;
        }

    } // namespace

    void RuntimePackageLoadResult::populate_scene(const std::string& identity,
                                                  tc_scene_handle handle,
                                                  std::stop_token stop) const {
        TcSceneRef target(handle);
        if (!resources || !detail::package_options(*resources).on_demand || !target.valid())
            throw std::runtime_error("package population requires an open catalog and a valid target scene");
        for (const auto& entry : scenes) {
            if (entry.identity == identity) {
                if (!stop.stop_requested())
                    load_runtime_scene(detail::package_reader(*resources),
                                       entry.package_path,
                                       detail::package_options(*resources),
                                       target,
                                       stop);
                return;
            }
        }
        throw std::runtime_error("unknown packaged scene '" + identity + "'");
    }

    TcSceneRef RuntimePackageLoadResult::find_scene(const std::string& identity) const {
        for (const RuntimePackageScene& packaged_scene : scenes) {
            if (packaged_scene.identity == identity) {
                return packaged_scene.scene;
            }
        }
        return TcSceneRef();
    }

    void RuntimePackageLoadResult::destroy() {
        for (RuntimePackageScene& packaged_scene : scenes) {
            if (packaged_scene.scene.valid()) {
                packaged_scene.scene.destroy();
            }
        }
        scenes.clear();
        scene = TcSceneRef();
        world_controller.reset();
        layer_names.clear();
        flag_names.clear();
        resources.reset();
        ok = false;
    }

    RuntimePackageLoadResult RuntimePackageLoader::load(std::shared_ptr<RuntimePackageReader> reader,
                                                        const RuntimePackageLoadOptions& options) {
        RuntimePackageLoadResult result;
        try {
            if (!reader)
                throw std::runtime_error("runtime package reader is null");
            termin::bootstrap::bootstrap_runtime(options.bootstrap_profile);
            if (!reader->contains("manifest.json")) {
                result.message = "manifest.json not found in " + reader->describe("manifest.json");
                tc_log_error("RuntimePackageLoader: %s", result.message.c_str());
                return result;
            }

            const nos::trent manifest = nos::json::parse(read_text_file(*reader, "manifest.json"));
            if (number_field(manifest, "version", 0.0) != static_cast<double>(RUNTIME_PACKAGE_SCHEMA_VERSION)) {
                result.message =
                    "runtime package manifest requires version " + std::to_string(RUNTIME_PACKAGE_SCHEMA_VERSION);
                tc_log_error("RuntimePackageLoader: %s", result.message.c_str());
                return result;
            }
            result.world_controller = detail::parse_world_controller_selection(manifest);
            detail::parse_entity_classification(manifest, result);
            const nos::trent* artifact_root_field = dict_get(manifest, "shader_artifact_root");
            std::string shader_root;
            if (artifact_root_field) {
                if (!artifact_root_field->is_string() || artifact_root_field->as_string().empty()) {
                    result.message = "shader_artifact_root must be a non-empty relative path when provided";
                    tc_log_error("RuntimePackageLoader: %s", result.message.c_str());
                    return result;
                }
                shader_root = artifact_root_field->as_string();
                reader->describe(shader_root + "/.path-check");
            }
            const std::string materialized_manifest = reader->materialized_path("manifest.json");
            if (!materialized_manifest.empty()) {
                std::filesystem::path materialized_root = std::filesystem::path(materialized_manifest).parent_path();
                if (!shader_root.empty())
                    materialized_root /= shader_root;
                result.shader_runtime.artifact_root = materialized_root.string();
                result.shader_runtime.cache_root =
                    (std::filesystem::path(materialized_manifest).parent_path() / ".shader-cache").string();
            } else {
                result.shader_runtime.artifact_root = shader_root;
                result.shader_runtime.resource_provider = reader;
            }
            const nos::trent* builtin_contract = dict_get(manifest, "builtin_shader_contract");
            if (builtin_contract) {
                if (!builtin_contract->is_dict()) {
                    result.message = "builtin_shader_contract must be an object when provided";
                    tc_log_error("RuntimePackageLoader: %s", result.message.c_str());
                    return result;
                }
                if (number_field(*builtin_contract, "version", 0.0) != 1.0) {
                    result.message = "builtin_shader_contract requires version 1";
                    tc_log_error("RuntimePackageLoader: %s", result.message.c_str());
                    return result;
                }
                const std::string catalog_path = string_field(*builtin_contract, "catalog");
                if (catalog_path.empty()) {
                    result.message = "builtin_shader_contract.catalog must be a non-empty relative path";
                    tc_log_error("RuntimePackageLoader: %s", result.message.c_str());
                    return result;
                }
                const nos::trent* builtin_shaders = dict_get(*builtin_contract, "shaders");
                if (!builtin_shaders || !builtin_shaders->is_list() || builtin_shaders->as_list().empty()) {
                    result.message = "builtin_shader_contract.shaders must be a non-empty list";
                    tc_log_error("RuntimePackageLoader: %s", result.message.c_str());
                    return result;
                }
                if (!reader->contains(catalog_path)) {
                    result.message = "builtin shader catalog not found: " + reader->describe(catalog_path);
                    tc_log_error("RuntimePackageLoader: %s", result.message.c_str());
                    return result;
                }
                const std::string materialized_catalog = reader->materialized_path(catalog_path);
                result.shader_runtime.builtin_shader_root =
                    materialized_catalog.empty() ? std::filesystem::path(catalog_path).parent_path().generic_string()
                                                 : std::filesystem::path(materialized_catalog).parent_path().string();
            }
            result.shader_runtime.dev_compile_enabled = false;

            const nos::trent* resources = dict_get(manifest, "resources");
            if (!resources || !resources->is_list()) {
                result.message = "manifest resources must be a list";
                tc_log_error("RuntimePackageLoader: %s", result.message.c_str());
                return result;
            }
            if (options.bootstrap_profile == bootstrap::RuntimeBootstrapProfile::Minimal &&
                !resources->as_list().empty()) {
                const std::string type = string_field(resources->as_list().front(), "type", "<missing>");
                result.message = "minimal runtime profile does not register resource type '" + type + "'";
                tc_log_error("RuntimePackageLoader: %s", result.message.c_str());
                return result;
            }
            auto keepalive = detail::make_resource_keepalive(reader, options);
            constexpr std::array<const char*, 16> resource_order = {"shader",
                                                                    "shader_program",
                                                                    "mesh",
                                                                    "texture",
                                                                    "audio_clip",
                                                                    "skeleton",
                                                                    "animation_clip",
                                                                    "navmesh",
                                                                    "sprite_asset",
                                                                    "sprite_animation_clip",
                                                                    "tile_set_asset",
                                                                    "tile_map_asset",
                                                                    "material",
                                                                    "pipeline",
                                                                    "foliage_data",
                                                                    "ui_document"};
            const auto& resource_list = resources->as_list();
            auto load_entry = [&](const nos::trent& resource) -> bool {
                std::string resource_error;
                if (detail::load_package_resource(resource, *keepalive, resource_error)) {
                    return true;
                }
                result.message = "failed to load resource " + resource_label(resource);
                if (!resource_error.empty()) {
                    result.message += ": " + resource_error;
                }
                tc_log_error("RuntimePackageLoader: %s", result.message.c_str());
                return false;
            };
            for (const char* ordered_type : resource_order) {
                for (const nos::trent& resource : resource_list) {
                    if (string_field(resource, "type") == ordered_type && !load_entry(resource)) {
                        return result;
                    }
                }
                if (std::string_view(ordered_type) == "shader_program" &&
                    !detail::publish_standalone_shaders(*keepalive, result.message)) {
                    return result;
                }
            }
            for (const nos::trent& resource : resource_list) {
                const std::string type = string_field(resource, "type");
                bool is_known = false;
                for (const char* ordered_type : resource_order) {
                    if (type == ordered_type) {
                        is_known = true;
                        break;
                    }
                }
                if (!is_known && !load_entry(resource)) {
                    return result;
                }
            }

            result.entry_scene_identity = string_field(manifest, "entry_scene");
            if (result.entry_scene_identity.empty()) {
                result.message = "manifest entry_scene identity is missing";
                tc_log_error("RuntimePackageLoader: %s", result.message.c_str());
                return result;
            }
            const nos::trent* scenes = dict_get(manifest, "scenes");
            if (!scenes || !scenes->is_list() || scenes->as_list().empty()) {
                result.message = "manifest scenes must be a non-empty list";
                tc_log_error("RuntimePackageLoader: %s", result.message.c_str());
                return result;
            }
            std::unordered_set<std::string> scene_identities;
            std::unordered_set<std::string> scene_paths;
            for (const nos::trent& entry : scenes->as_list()) {
                const std::string identity = string_field(entry, "identity");
                const std::string scene_path = string_field(entry, "path");
                if (identity.empty() || scene_path.empty()) {
                    throw std::runtime_error("runtime scene entries require non-empty identity and path");
                }
                detail::validate_scene_identity(identity);
                if (!scene_identities.insert(identity).second) {
                    throw std::runtime_error("duplicate runtime scene identity '" + identity + "'");
                }
                if (!scene_paths.insert(scene_path).second) {
                    throw std::runtime_error("duplicate runtime scene path '" + scene_path + "'");
                }
                result.scenes.push_back(RuntimePackageScene{
                    identity,
                    scene_path,
                    options.on_demand ? TcSceneRef{} : load_runtime_scene(reader, scene_path, options),
                });
            }
            result.scene = result.find_scene(result.entry_scene_identity);
            if (!scene_identities.contains(result.entry_scene_identity)) {
                throw std::runtime_error("entry scene '" + result.entry_scene_identity +
                                         "' is absent from manifest scenes");
            }
            detail::start_package_providers(*keepalive);
            result.ok = options.on_demand || result.scene.valid();
            result.message = result.ok ? "ok" : "scene is invalid";
            if (result.ok) {
                result.resources = std::move(keepalive);
                tc_log_info("RuntimePackageLoader: opened package '%s' scenes=%zu",
                            reader->describe("manifest.json").c_str(),
                            result.scenes.size());
            }
        } catch (const std::exception& ex) {
            result.destroy();
            result.message = ex.what();
            tc_log_error("RuntimePackageLoader: %s", result.message.c_str());
        }
        return result;
    }

    RuntimePackageLoadResult RuntimePackageLoader::load(const std::string& root_path,
                                                        const RuntimePackageLoadOptions& options) {
        RuntimePackageLoadResult result;
        try {
            return load(open_runtime_package_directory(root_path), options);
        } catch (const std::exception& ex) {
            result.message = ex.what();
            tc_log_error("RuntimePackageLoader: %s", result.message.c_str());
            return result;
        }
    }

    RuntimePackageLoadResult load_runtime_package(const std::string& root_path,
                                                  const RuntimePackageLoadOptions& options) {
        RuntimePackageLoader loader;
        return loader.load(root_path, options);
    }

} // namespace termin::runtime
