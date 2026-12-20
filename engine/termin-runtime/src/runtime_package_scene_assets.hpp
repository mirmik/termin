#pragma once

#include <memory>
#include <string>
#include <unordered_map>

#include <tcbase/trent/trent.h>
#include <termin/engine/engine_core.hpp>
#include <termin/runtime/runtime_package.hpp>

namespace termin::runtime::detail {

    // The package owns the registry declarations. Scene components can retain
    // loaded handles after the UUIDs and their loaders have been unpublished.
    class PackageSceneAssets {
        struct Entry;
        std::shared_ptr<RuntimePackageReader> reader_;
        std::unordered_map<std::string, std::shared_ptr<Entry>> entries_;

    public:
        explicit PackageSceneAssets(std::shared_ptr<RuntimePackageReader> reader);
        ~PackageSceneAssets();
        PackageSceneAssets(const PackageSceneAssets&) = delete;
        PackageSceneAssets& operator=(const PackageSceneAssets&) = delete;

        void declare(const nos::trent& entry);
        EngineCore::SceneResourceWork plan_scene(tc_scene_handle scene);
    };

} // namespace termin::runtime::detail
