#include "runtime_package_scene_assets.hpp"

#include "runtime_package_manifest.hpp"

#include <stdexcept>
#include <unordered_set>
#include <utility>
#include <vector>

#include <core/tc_scene.h>
#include <tcbase/tc_log.h>
#include <tcbase/tc_resource.h>

#ifndef TERMIN_RUNTIME_RENDER_ONLY
#include "runtime_package_rigs.hpp"
#include <termin/render/skeleton_controller.hpp>
#ifdef TERMIN_BOOTSTRAP_HAS_ANIMATION_COMPONENTS
#include <termin/animation/animation_player.hpp>
#endif
#endif
#ifdef TERMIN_BOOTSTRAP_HAS_NAVMESH_COMPONENTS
#include <termin/navmesh/detour_navmesh_asset_utils.hpp>
#include <termin/navmesh/detour_pathfinding_world_component.hpp>
#include <termin/navmesh/navmesh_keeper_component.hpp>
#endif

namespace termin::runtime::detail {

#ifdef TERMIN_BOOTSTRAP_HAS_NAVMESH_COMPONENTS
    namespace {
        // Detour's reader accepts a standalone destination. Its metadata uses
        // thread-safe string interning, while tiles and the graph are private.
        struct NavMeshDraft {
            tc_navmesh data{};

            NavMeshDraft() = default;
            NavMeshDraft(const NavMeshDraft&) = delete;
            NavMeshDraft& operator=(const NavMeshDraft&) = delete;

            ~NavMeshDraft() {
                tc_navmesh_clear_tiles(&data);
            }

            void publish(tc_navmesh_handle handle) {
                tc_navmesh* target = tc_navmesh_get(handle);
                if (!target)
                    throw std::runtime_error("navmesh declaration expired");
                // Swap only the payload. Keep the registry's generation,
                // identity, references and monotonically increasing versions.
                if (data.name)
                    target->name = data.name;
                target->agent_type = data.agent_type;
                target->coordinate_system = data.coordinate_system;
                std::swap(target->tiles, data.tiles);
                std::swap(target->tile_count, data.tile_count);
                std::swap(target->surface, data.surface);
                std::swap(target->surface_bytes, data.surface_bytes);
                std::swap(target->free_surface, data.free_surface);
                ++target->tile_version;
                ++target->version;
                target->is_loaded = 1;
            }
        };
    } // namespace
#endif

    // Native registry callbacks are synchronous. Each declaration owns a stable
    // context independently of vector growth and a reader for its whole lifetime.
    struct PackageSceneAssets::Entry : std::enable_shared_from_this<Entry> {
        std::shared_ptr<RuntimePackageReader> reader;
        std::string type, uuid, name, path;
        bool loading = false;
#ifndef TERMIN_RUNTIME_RENDER_ONLY
        animation::TcAnimationClip clip;
        TcSkeleton skeleton;
#endif
#ifdef TERMIN_BOOTSTRAP_HAS_NAVMESH_COMPONENTS
        tc_navmesh_handle navmesh = tc_navmesh_handle_invalid();
#endif

        Entry(std::shared_ptr<RuntimePackageReader> source, const nos::trent& entry)
            : reader(std::move(source)),
              type(string_field(entry, "type")),
              uuid(string_field(entry, "uuid")),
              name(string_field(entry, "name", uuid)),
              path(string_field(entry, "path")) {}

        void bind() {
            if (uuid.empty() || uuid.size() >= TC_UUID_SIZE || uuid.find('\0') != std::string::npos || path.empty() ||
                name.find('\0') != std::string::npos || (name.empty() && type != "navmesh"))
                throw std::runtime_error("invalid " + type + " declaration: " + path);
#ifndef TERMIN_RUNTIME_RENDER_ONLY
            if (type == "animation_clip") {
                clip = animation::TcAnimationClip(
                    tc_animation_declare_with_loader(uuid.c_str(), name.c_str(), load, this));
                if (!clip.is_valid())
                    throw std::runtime_error("cannot declare animation clip " + uuid);
                return;
            }
            if (type == "skeleton") {
                skeleton = TcSkeleton(tc_skeleton_declare_with_loader(uuid.c_str(), name.c_str(), load, this));
                if (!skeleton.is_valid())
                    throw std::runtime_error("cannot declare skeleton " + uuid);
                return;
            }
#endif
#ifdef TERMIN_BOOTSTRAP_HAS_NAVMESH_COMPONENTS
            if (type == "navmesh") {
                navmesh = tc_navmesh_declare_with_loader(uuid.c_str(), name.c_str(), load, this);
                if (!tc_navmesh_is_valid(navmesh))
                    throw std::runtime_error("cannot declare navmesh " + uuid);
                return;
            }
#endif
            throw std::runtime_error("runtime profile does not support " + type + " resources");
        }

        ~Entry() {
#ifndef TERMIN_RUNTIME_RENDER_ONLY
            // Handles may outlive this package. Remove only our own declarations
            // from lookup before releasing the owning references.
            if (clip.is_valid())
                tc_animation_unpublish(clip.handle);
            if (skeleton.is_valid())
                tc_skeleton_unpublish(skeleton.native_handle());
#endif
#ifdef TERMIN_BOOTSTRAP_HAS_NAVMESH_COMPONENTS
            if (tc_navmesh_is_valid(navmesh) && !tc_navmesh_destroy(navmesh))
                tc_log_error("RuntimePackageLoader: failed to release navmesh '%s'", uuid.c_str());
#endif
        }

        struct State {
            tc_handle handle;
            uint32_t version;
            bool loaded;
        };

        State state() const {
#ifndef TERMIN_RUNTIME_RENDER_ONLY
            if (type == "animation_clip" && tc_handle_eq(clip.handle, tc_animation_find(uuid.c_str()))) {
                if (const auto* data = clip.get())
                    return {clip.handle, data->header.version, data->header.is_loaded != 0};
            }
            if (type == "skeleton" && tc_handle_eq(skeleton.native_handle(), tc_skeleton_find(uuid.c_str()))) {
                if (const auto* data = skeleton.get())
                    return {skeleton.native_handle(), data->header.version, data->header.is_loaded != 0};
            }
#endif
#ifdef TERMIN_BOOTSTRAP_HAS_NAVMESH_COMPONENTS
            if (type == "navmesh" && tc_handle_eq(navmesh, tc_navmesh_find(uuid.c_str()))) {
                if (const auto* data = tc_navmesh_get(navmesh))
                    return {navmesh, data->version, data->is_loaded != 0};
            }
#endif
            throw std::runtime_error("package declaration expired: " + uuid);
        }

        // Worker and publication closures must be safe to *discard* on either
        // thread. Holding a strong Entry here would release native registry
        // handles on the worker if the package went away during cancellation.
        struct Request {
            std::weak_ptr<Entry> target;
            std::string type, uuid, name, path;
            State expected;

            EngineCore::ScenePublication prepare([[maybe_unused]] const RuntimePackageReader& source,
                                                 [[maybe_unused]] std::stop_token stop) const {
                try {
#ifdef TERMIN_BOOTSTRAP_HAS_NAVMESH_COMPONENTS
                    if (type == "navmesh") {
                        auto text = read_text_file(source, path);
                        if (stop.stop_requested())
                            return {};
                        auto draft = std::make_shared<NavMeshDraft>();
                        tc_resource_copy_uuid(draft->data.uuid, sizeof(draft->data.uuid), uuid.c_str(), "NavMeshDraft");
                        read_detour_navmesh(text, &draft->data);
                        return [draft, handle = expected.handle] { draft->publish(handle); };
                    }
#endif
#ifndef TERMIN_RUNTIME_RENDER_ONLY
                    const auto payload = source.read(path);
                    if (stop.stop_requested())
                        return {};
                    return prepare_package_rig(type, uuid, name, payload.view(), stop);
#else
                    throw std::runtime_error("unsupported resource type " + type);
#endif
                } catch (const std::exception& error) {
                    throw std::runtime_error("cannot prepare " + path + ": " + error.what());
                }
            }

            // Only called on the registry owner. A first-use lookup may have
            // populated the same slot while the scene worker was busy.
            bool needs_publication() const {
                auto entry = target.lock();
                if (!entry)
                    throw std::runtime_error("package retired while preparing " + path);
                const State current = entry->state();
                if (!tc_handle_eq(current.handle, expected.handle))
                    throw std::runtime_error("resource replaced while preparing " + path);
                if (current.loaded)
                    return false;
                if (current.version != expected.version)
                    throw std::runtime_error("resource changed while preparing " + path);
                return true;
            }
        };

        Request snapshot(State expected) {
            return {weak_from_this(), type, uuid, name, path, expected};
        }

        static bool load(const char* requested, void* context) noexcept {
            auto entry = static_cast<Entry*>(context)->weak_from_this().lock();
            if (!entry || entry->loading || entry->uuid != requested) {
                tc_log_error("RuntimePackageLoader: recursive or stale load of '%s'", requested);
                return false;
            }
            entry->loading = true;
            try {
                const auto request = entry->snapshot(entry->state());
                auto publish = request.prepare(*entry->reader, {});
                if (request.needs_publication())
                    publish();
                entry->loading = false;
                return true;
            } catch (const std::exception& ex) {
                tc_log_error(
                    "RuntimePackageLoader: cannot load '%s' (%s): %s", requested, entry->path.c_str(), ex.what());
            } catch (...) {
                tc_log_error("RuntimePackageLoader: unknown error loading '%s' (%s)", requested, entry->path.c_str());
            }
            entry->loading = false;
            return false;
        }
    };

    PackageSceneAssets::PackageSceneAssets(std::shared_ptr<RuntimePackageReader> reader)
        : reader_(std::move(reader)) {
        if (!reader_)
            throw std::invalid_argument("package scene assets require a reader");
    }

    PackageSceneAssets::~PackageSceneAssets() = default;

    void PackageSceneAssets::declare(const nos::trent& entry) {
        auto declaration = std::make_shared<Entry>(reader_, entry);
        declaration->bind();
        if (!entries_.emplace(declaration->uuid, declaration).second)
            throw std::runtime_error("duplicate package scene resource " + declaration->uuid);
    }

    namespace {
#if !defined(TERMIN_RUNTIME_RENDER_ONLY) || defined(TERMIN_BOOTSTRAP_HAS_NAVMESH_COMPONENTS)
        template <class Component, class Visit>
        void visit_components(tc_scene_handle scene, const char* type, Visit visit) {
            for (auto* raw = tc_scene_first_component_of_type(scene, type); raw; raw = raw->type_next) {
                if (auto* component = dynamic_cast<Component*>(CxxComponent::from_tc(raw)))
                    visit(*component);
            }
        }
#endif
    } // namespace

    EngineCore::SceneResourceWork PackageSceneAssets::plan_scene([[maybe_unused]] tc_scene_handle scene) {
        std::vector<Entry::Request> requests;
        std::unordered_set<Entry*> selected;
        [[maybe_unused]] auto include = [&](const char* type, const std::string& uuid, tc_handle handle) {
            const auto found = entries_.find(uuid);
            if (found == entries_.end() || found->second->type != type)
                throw std::runtime_error(std::string("missing package ") + type + " declaration: " + uuid);
            auto& entry = *found->second;
            const auto state = entry.state();
            if (!tc_handle_eq(handle, state.handle))
                throw std::runtime_error("scene references a retired package resource: " + uuid);
            if (!state.loaded && selected.insert(&entry).second)
                requests.push_back(entry.snapshot(state));
        };
#ifndef TERMIN_RUNTIME_RENDER_ONLY
#ifdef TERMIN_BOOTSTRAP_HAS_ANIMATION_COMPONENTS
        visit_components<AnimationPlayer>(scene, "AnimationPlayer", [&](const AnimationPlayer& player) {
            for (const auto& clip : player.clips) {
                if (!tc_animation_handle_is_invalid(clip.handle) && !tc_animation_is_loaded(clip.handle))
                    include("animation_clip", clip.uuid(), clip.handle);
            }
        });
#endif
        visit_components<SkeletonController>(scene, "SkeletonController", [&](const SkeletonController& controller) {
            const auto& skeleton = controller.skeleton;
            if (skeleton.has_handle() && !skeleton.is_loaded())
                include("skeleton", skeleton.uuid(), skeleton.native_handle());
        });
#endif
#ifdef TERMIN_BOOTSTRAP_HAS_NAVMESH_COMPONENTS
        auto prepare_navmesh = [&](const auto& component) {
            const auto& uuid = component.navmesh_uuid;
            if (uuid.empty())
                return;
            const auto handle = tc_navmesh_find(uuid.c_str());
            if (tc_navmesh_handle_is_invalid(handle) || !tc_navmesh_is_loaded(handle))
                include("navmesh", uuid, handle);
        };
        visit_components<NavMeshKeeperComponent>(scene, "NavMeshKeeperComponent", prepare_navmesh);
        visit_components<DetourPathfindingWorldComponent>(scene, "DetourPathfindingWorldComponent", prepare_navmesh);
#endif
        if (requests.empty())
            return {};
        auto batch = std::make_shared<const std::vector<Entry::Request>>(std::move(requests));
        return [reader = reader_, batch](std::stop_token stop) -> EngineCore::ScenePublication {
            std::vector<EngineCore::ScenePublication> drafts;
            drafts.reserve(batch->size());
            for (const auto& request : *batch) {
                if (stop.stop_requested())
                    return {};
                drafts.push_back(request.prepare(*reader, stop));
            }
            if (stop.stop_requested())
                return {};
            return [batch, drafts = std::move(drafts), stop] {
                if (stop.stop_requested())
                    return;
                // Validate the entire selection before writing the first pool.
                // A publication can itself call out to logging or other code,
                // so re-check each target immediately before committing it.
                for (const auto& request : *batch)
                    request.needs_publication();
                for (size_t i = 0; i < batch->size(); ++i) {
                    if ((*batch)[i].needs_publication())
                        drafts[i]();
                }
            };
        };
    }

} // namespace termin::runtime::detail
