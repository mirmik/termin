#pragma once

#include <exception>
#include <map>
#include <mutex>
#include <stdexcept>
#include <string>
#include <utility>

#include <tcbase/tc_log.h>
#include <termin/render/asset_2d_source.hpp>

namespace termin::detail {

    // Editor assets are explicitly declared and mutable. Package sources own
    // private candidates, published only once and only after validation.
    template <class Asset, class Handle> class Asset2dRegistry {
        using Source = Asset2dSource<Handle>;
        struct State {
            std::mutex mutex;
            std::map<std::string, std::shared_ptr<Asset>> declared;
            std::multimap<std::string, std::weak_ptr<Source>> sources;
        };
        std::shared_ptr<State> state_ = std::make_shared<State>();

        struct Slot final : Source {
            std::shared_ptr<State> state;
            typename decltype(State::sources)::iterator position;
            std::once_flag once;
            std::function<Handle()> load;
            Handle result;
            std::exception_ptr failure;

            ~Slot() override {
                if (state) {
                    std::lock_guard lock(state->mutex);
                    state->sources.erase(position);
                }
            }

            Handle get() override {
                std::call_once(once, [&] {
                    try {
                        result = load();
                        if (!result.is_loaded())
                            throw std::runtime_error("loader returned an unloaded asset");
                    } catch (const std::exception& e) {
                        failure = std::current_exception();
                        tc_log_error("[2D asset] '%s': %s", position->first.c_str(), e.what());
                    } catch (...) {
                        failure = std::current_exception();
                        tc_log_error("[2D asset] '%s': unknown loader failure", position->first.c_str());
                    }
                    load = {};
                });
                if (failure)
                    std::rethrow_exception(failure);
                return result;
            }
        };

    public:
        std::shared_ptr<Source>
        provide(const std::string& uuid, const std::string& name, std::function<void(Handle&)> initialize) {
            if (uuid.empty() || !initialize)
                throw std::invalid_argument("2D asset provider requires a UUID and a loader");
            auto slot = std::make_shared<Slot>();
            slot->load = [uuid, name, initialize = std::move(initialize)] {
                auto asset = std::make_shared<Asset>();
                asset->uuid = uuid;
                asset->name = name.empty() ? uuid : name;
                Handle handle(std::move(asset));
                initialize(handle);
                return handle;
            };
            std::lock_guard lock(state_->mutex);
            slot->position = state_->sources.emplace(uuid, slot);
            slot->state = state_;
            return slot;
        }

        std::shared_ptr<Asset> declare(const std::string& uuid, const std::string& name, const std::string& path) {
            if (uuid.empty()) {
                tc_log_error("[2D asset] cannot declare an asset with an empty UUID");
                return {};
            }
            std::lock_guard lock(state_->mutex);
            auto& asset = state_->declared[uuid];
            if (!asset) {
                asset = std::make_shared<Asset>();
                asset->uuid = uuid;
                asset->name = uuid;
            }
            if (!name.empty())
                asset->name = name;
            if (!path.empty())
                asset->source_path = path;
            return asset;
        }

        Handle find(const std::string& uuid) {
            std::shared_ptr<Source> source;
            {
                std::lock_guard lock(state_->mutex);
                const auto [begin, end] = state_->sources.equal_range(uuid);
                for (auto it = end; it != begin && !source;)
                    source = (--it)->second.lock();
                if (!source) {
                    const auto it = state_->declared.find(uuid);
                    return it == state_->declared.end() ? Handle{} : Handle(it->second);
                }
            }
            // Never run package code under the registry mutex. get() logs a
            // failure once, while render-time lookups return an invalid handle.
            try {
                return source->get();
            } catch (...) {
                return {};
            }
        }

        void clear_declared() {
            std::lock_guard lock(state_->mutex);
            state_->declared.clear();
        }
    };

} // namespace termin::detail
