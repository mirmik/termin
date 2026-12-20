#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

#include <termin/bootstrap/bootstrap.hpp>
#ifndef TERMIN_RUNTIME_MINIMAL_ONLY
#include <termin/engine/engine_core.hpp>
#endif
#include <termin/runtime/termin_runtime_api.h>
#include <termin/tc_scene.hpp>

extern "C" {
#include <core/tc_scene_extension.h>
}

namespace termin::runtime {

    inline constexpr std::uint32_t RUNTIME_PACKAGE_SCHEMA_VERSION = 4;

    struct RuntimePackageResourceKeepalive;

    struct RuntimePackageBytes {
        std::shared_ptr<const void> owner;
        const std::uint8_t* data = nullptr;
        std::size_t size = 0;

        std::span<const std::uint8_t> view() const {
            return {data, size};
        }
        explicit operator bool() const {
            return static_cast<bool>(owner);
        }
    };

    // Read-only package boundary used by RuntimePackageLoader. Paths are always
    // portable, package-relative paths; implementations own containment and
    // integrity validation.
    class TERMIN_RUNTIME_API RuntimePackageReader {
    public:
        virtual ~RuntimePackageReader() = default;
        virtual RuntimePackageBytes read(std::string_view path) const = 0;
        virtual bool contains(std::string_view path) const = 0;
        virtual std::string describe(std::string_view path) const = 0;
        virtual std::string materialized_path(std::string_view path) const = 0;
    };

    TERMIN_RUNTIME_API std::shared_ptr<RuntimePackageReader>
    open_runtime_package_directory(const std::string& root_path);

    TERMIN_RUNTIME_API std::shared_ptr<RuntimePackageReader>
    open_runtime_package_blob(std::shared_ptr<const std::vector<std::uint8_t>> blob,
                              std::string label = "runtime-package.blob");

    // The package that owns this scene, or null for a source-project scene.
    // The returned reader remains usable independently of the scene lifetime.
    TERMIN_RUNTIME_API std::shared_ptr<RuntimePackageReader> scene_package_reader(tc_scene_handle scene);

    struct RuntimePackageLoadOptions {
        // Extensions required by the runtime host. They are attached to every
        // packaged scene before components are deserialized.
        std::vector<tc_scene_ext_type_id> scene_extensions;
        // Full remains the native-compatible default. Minimal registers only the
        // core scene domain and rejects package content that needs omitted types.
        bootstrap::RuntimeBootstrapProfile bootstrap_profile = bootstrap::RuntimeBootstrapProfile::Full;
#ifndef TERMIN_RUNTIME_MINIMAL_ONLY
        // Index scenes and declare resource handles. The host owns the scenes
        // it supplies to populate_scene. The default still owns eager scenes.
        bool on_demand = false;
#endif
    };

    struct ShaderRuntimeConfiguration {
        std::string artifact_root;
        std::string builtin_shader_root;
        std::string cache_root;
        std::string compiler_path;
        bool dev_compile_enabled = false;
        std::shared_ptr<RuntimePackageReader> resource_provider;
    };

    struct RuntimePackageScene {
        std::string identity;
        std::string package_path;
        TcSceneRef scene;
    };

    struct RuntimePackageWorldControllerSelection {
        std::string module;
        std::string type;

        bool operator==(const RuntimePackageWorldControllerSelection& other) const noexcept {
            return module == other.module && type == other.type;
        }
    };

    struct RuntimePackageLoadResult {
        bool ok = false;
        std::string message;
        std::string entry_scene_identity;
        std::vector<std::string> layer_names;
        std::vector<std::string> flag_names;
        std::optional<RuntimePackageWorldControllerSelection> world_controller;
        std::vector<RuntimePackageScene> scenes;
        // Convenience alias for the entry in ``scenes``.
        TcSceneRef scene;
        std::shared_ptr<RuntimePackageResourceKeepalive> resources;
        ShaderRuntimeConfiguration shader_runtime;

        TERMIN_RUNTIME_API TcSceneRef find_scene(const std::string& identity) const;
#ifndef TERMIN_RUNTIME_MINIMAL_ONLY
        // In on-demand mode scenes contains identities and paths only. Keep
        // resources alive until all scene jobs and execution objects are gone.
        TERMIN_RUNTIME_API void
        populate_scene(const std::string& identity, tc_scene_handle scene, std::stop_token stop) const;
        // For automatic transitions only. Snapshot the scene on its owner,
        // run returned work on the resource executor and publish on the owner.
        TERMIN_RUNTIME_API EngineCore::SceneResourceWork plan_scene_resources(tc_scene_handle scene,
                                                                              ResourceSet& additions) const;
#endif
        // Destroy every scene loaded by this package, then release its canonical
        // resources. Runtime hosts must first destroy execution objects (for
        // example RenderPipeline instances) that retain package resources.
        TERMIN_RUNTIME_API void destroy();
    };

    class TERMIN_RUNTIME_API RuntimePackageLoader {
    public:
        // Preflight before choosing a graphics device. Returns the host's candidates
        // in preference order, filtered by the manifest. Throws if none match.
        // Packages without target_requirements place no restrictions on the host.
        static std::vector<std::string> compatible_backends(const RuntimePackageReader& reader,
                                                            std::string_view os,
                                                            std::string_view arch,
                                                            std::vector<std::string> candidates);
        RuntimePackageLoadResult load(std::shared_ptr<RuntimePackageReader> reader,
                                      const RuntimePackageLoadOptions& options = {});
        RuntimePackageLoadResult load(const std::string& root_path, const RuntimePackageLoadOptions& options = {});
    };

    TERMIN_RUNTIME_API RuntimePackageLoadResult load_runtime_package(const std::string& root_path,
                                                                     const RuntimePackageLoadOptions& options = {});

} // namespace termin::runtime
