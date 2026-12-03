#include <termin/physics_world/backend.hpp>

#include <map>
#include <mutex>
#include <string>

namespace termin::physics_world {
    namespace {
        struct BackendRegistry {
            std::mutex mutex;
            std::map<std::string, WorldBackendFactory, std::less<>> factories;
        };

        BackendRegistry& registry() {
            static BackendRegistry value;
            return value;
        }
    }

    bool register_world_backend(std::string_view id, WorldBackendFactory factory) {
        if (id.empty() || factory == nullptr) {
            return false;
        }
        auto& store = registry();
        const std::lock_guard lock(store.mutex);
        return store.factories.emplace(id, factory).second;
    }

    std::unique_ptr<WorldBackend> create_world_backend(std::string_view id) {
        WorldBackendFactory factory = nullptr;
        {
            auto& store = registry();
            const std::lock_guard lock(store.mutex);
            const auto found = store.factories.find(id);
            if (found != store.factories.end()) {
                factory = found->second;
            }
        }
        return factory != nullptr ? factory() : nullptr;
    }
}
