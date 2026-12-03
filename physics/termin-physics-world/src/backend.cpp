#include <termin/physics_world/backend.hpp>

#include <algorithm>
#include <map>
#include <mutex>
#include <string>

#include <tcbase/tc_log.hpp>

namespace termin::physics_world {
    namespace {
        struct Registration {
            WorldBackendFactory factory;
            const WorldBackendRegistration* owner;
        };

        // Member destruction order keeps the registration busy until deletion
        // has returned from the backend's module-local destructor.
        struct LiveWorld {
            std::shared_ptr<Registration> registration;
            std::unique_ptr<WorldBackend> instance;
        };

        struct BackendRegistry {
            std::mutex mutex;
            std::map<std::string, std::shared_ptr<Registration>, std::less<>> factories;

            auto find_owner(const WorldBackendRegistration* owner) {
                return std::find_if(factories.begin(), factories.end(),
                                    [owner](const auto& pair) { return pair.second->owner == owner; });
            }
        };

        BackendRegistry& registry() {
            static BackendRegistry value;
            return value;
        }

        bool register_factory(std::string_view id, WorldBackendFactory factory, const WorldBackendRegistration* owner) {
            if (id.empty() || !factory) {
                return false;
            }
            auto& store = registry();
            const std::lock_guard lock(store.mutex);
            if (owner && store.find_owner(owner) != store.factories.end()) {
                return false;
            }
            return store.factories.emplace(id, std::make_shared<Registration>(factory, owner)).second;
        }
    }

    bool register_world_backend(std::string_view id, WorldBackendFactory factory) {
        return register_factory(id, factory, nullptr);
    }

    bool WorldBackendRegistration::register_factory(std::string_view id, WorldBackendFactory factory) {
        return physics_world::register_factory(id, factory, this);
    }

    bool WorldBackendRegistration::try_unregister() {
        auto& store = registry();
        const std::lock_guard lock(store.mutex);
        const auto found = store.find_owner(this);
        if (found == store.factories.end()) {
            return true;
        }
        if (found->second.use_count() > 1) {
            return false;
        }
        store.factories.erase(found);
        return true;
    }

    std::shared_ptr<WorldBackend> acquire_world_backend(std::string_view id) {
        std::shared_ptr<Registration> registration;
        {
            auto& store = registry();
            const std::lock_guard lock(store.mutex);
            const auto found = store.factories.find(id);
            if (found == store.factories.end()) {
                return nullptr;
            }
            registration = found->second;
        }
        try {
            auto instance = registration->factory();
            if (!instance) {
                return nullptr;
            }
            auto* backend = instance.get();
            auto live = std::make_shared<LiveWorld>(std::move(registration), std::move(instance));
            return std::shared_ptr<WorldBackend>(std::move(live), backend);
        } catch (const std::exception& e) {
            tc::Log::error("[PhysicsWorld] factory '%.*s' failed: %s", static_cast<int>(id.size()), id.data(), e.what());
        } catch (...) {
            tc::Log::error("[PhysicsWorld] factory '%.*s' raised an unknown exception", static_cast<int>(id.size()), id.data());
        }
        return nullptr;
    }
}
