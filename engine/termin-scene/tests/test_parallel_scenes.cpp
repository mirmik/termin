#include <core/tc_scene.h>
#include <inspect/tc_runtime_type_registry.h>
#include <tc_profiler.h>
#include <tcbase/tc_log.h>
#include <tcbase/tc_string.h>
#include <tcbase/tc_uuid.h>
#include <termin/entity/unknown_component.hpp>
#include <termin_scene/internal/tc_scene_ownership.h>

#include <barrier>
#include <cassert>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

namespace {
    constexpr int rounds = 640; // Grow both local entity pools and the shared interner.
    constexpr auto type = "UnknownComponent";

    struct Observations {
        std::vector<std::string> ids;
        std::vector<const char*> names;
        std::unordered_set<void*> retained;
    };

    void check_snapshot(tc_scene_handle current, tc_scene_handle loading, size_t entities, bool returned) {
        size_t count = 0;
        auto* infos = tc_scene_pool_get_all_info(&count);
        assert(infos && count == 2 && tc_scene_pool_count() == count);
        bool seen_current = false, seen_loading = false;
        for (size_t i = 0; i < count; ++i) {
            const auto& info = infos[i];
            if (tc_scene_handle_eq(current, info.handle)) {
                assert(!seen_current && info.details_available && info.entity_count == entities);
                assert(info.name && std::strcmp(info.name, "playing") == 0);
                seen_current = true;
            } else {
                assert(!seen_loading && tc_scene_handle_eq(loading, info.handle));
                assert(info.details_available == returned);
                if (returned) {
                    assert(info.entity_count == rounds && info.name &&
                           info.name == "shared-name-" + std::to_string(rounds - 1));
                } else {
                    assert(!info.name && !info.entity_count && !info.pending_count &&
                           !info.update_count && !info.fixed_update_count);
                }
                seen_loading = true;
            }
        }
        std::free(infos);
        assert(seen_current && seen_loading);
    }

    // Both sides use the same registered native factory. Only the caller
    // drives an active scene, inspects allocations and owns the frame profiler.
    void populate(tc_scene_handle scene, bool active, std::barrier<>& step, Observations& out,
                  tc_scene_handle loading = TC_SCENE_HANDLE_INVALID) {
        auto* pool = tc_scene_entity_pool(scene);
        for (int i = 0; i < rounds; ++i) {
            step.arrive_and_wait();
            char uuid[37];
            const bool generated = tc_generate_uuid(uuid);
            assert(generated);
            out.ids.emplace_back(uuid);

            auto name = "shared-name-" + std::to_string(i);
            out.names.push_back(tc_intern_string(name.c_str()));
            if (!active)
                tc_scene_pool_set_name(scene, name.c_str());
            const auto entity = tc_entity_pool_alloc(pool, name.c_str());
            assert(tc_entity_id_valid(entity));
            out.ids.emplace_back(tc_entity_pool_uuid(pool, entity));
            const double position[] = {double(i), active ? 1.0 : -1.0, 0.0};
            tc_entity_pool_set_local_position(pool, entity, position);

            auto* component = tc_component_registry_create(type);
            assert(component);
            const bool attached = tc_entity_pool_add_component_checked(pool, entity, component);
            assert(attached && tc_scene_handle_eq(component->lifecycle_scene, scene));
            out.ids.emplace_back(tc_component_get_source_id(component));
            assert(tc_runtime_type_registry_instance_is_current(&component->runtime_type_link));
            if (i % 2 == 0) {
                tc_entity_pool_remove_component(pool, entity, component);
            } else {
                out.retained.insert(component);
            }
            tc_runtime_type_record_info info{};
            const bool found = tc_runtime_type_registry_get_info(type, &info);
            assert(found && info.instance_count >= out.retained.size());
            assert(tc_component_registry_instance_count(type) >= out.retained.size());

            if (i == 0) tc_log_info("parallel scene %s", active ? "update" : "build");
            if (active) {
                tc_profiler_begin_frame();
                tc_scene_update(scene, 0.01);
                tc_profiler_end_frame();
                check_snapshot(scene, loading, i + 1, false);
            }
        }
    }

    void check_ids(const Observations& result, std::unordered_set<std::string>& unique) {
        for (const auto& id : result.ids) {
            assert(id.size() == 36 && id[14] == '4' && std::strchr("89ab", id[19]));
            assert(id[8] == '-' && id[13] == '-' && id[18] == '-' && id[23] == '-');
            const bool inserted = unique.insert(id).second;
            assert(inserted);
        }
    }
}

int main() {
    termin::register_builtin_scene_component_types();
    // Pool creation and UUID generation must not disturb application RNGs.
    std::srand(4286);
    const int first_random = std::rand();
    std::srand(4286);
    const auto current = tc_scene_new_named("playing");
    const auto room = tc_scene_new_named("loading");
    int job = 0;
    const bool delegated = tc_scene_delegate(room, &job);
    assert(delegated && tc_scene_alive(current) && tc_scene_alive(room));
    tc_scene_set_mode(current, TC_SCENE_MODE_PLAY);

    int updates = 0;
    tc_component_vtable callbacks{};
    callbacks.update = [](tc_component* c, float) { ++*static_cast<int*>(c->body); };
    tc_component probe{};
    tc_component_init(&probe, &callbacks);
    probe.body = &updates;
    tc_scene_register_component(current, &probe);

    tc_profiler_set_enabled(true);
    const bool capturing = tc_log_capture_start(4);
    assert(capturing);
    const auto before = tc_intern_string_get_stats();
    Observations playing, loading;
    std::barrier step(2);
    std::thread worker([&] { populate(room, false, step, loading); });
    populate(current, true, step, playing, room);
    worker.join();

    assert(std::rand() == first_random);
    assert(updates == rounds);
    assert(tc_profiler_history_count() > 0 && tc_profiler_history_at(0)->section_count > 0);
    tc_profiler_set_enabled(false);
    tc_profiler_clear_history();
    tc_log_record messages[4]{};
    uint64_t dropped = 0;
    const auto count = tc_log_capture_drain(messages, 4, &dropped);
    assert(count == 2 && dropped == 0);
    const std::unordered_set<std::string> logged{messages[0].message, messages[1].message};
    assert(logged.contains("parallel scene build") && logged.contains("parallel scene update"));
    tc_log_capture_stop();

    assert(tc_scene_get_mode(room) == TC_SCENE_MODE_INACTIVE);
    assert(!tc_scene_can_attach(room));
    const bool returned = tc_scene_release_owner(room, &job);
    assert(returned && tc_scene_can_attach(room));
    check_snapshot(current, room, rounds, true);
    assert(tc_scene_entity_count(current) == rounds && tc_scene_entity_count(room) == rounds);
    assert(tc_intern_string_get_stats().bucket_count > before.bucket_count);
    assert(playing.names == loading.names);
    for (int i = 0; i < rounds; ++i) {
        const auto name = "shared-name-" + std::to_string(i);
        assert(playing.names[i] == tc_intern_string(name.c_str()));
    }
    std::unordered_set<std::string> ids;
    check_ids(playing, ids);
    check_ids(loading, ids);

    // Enumerating raw instances is only valid after the two owners synchronize.
    auto expected = playing.retained;
    expected.insert(loading.retained.begin(), loading.retained.end());
    assert(expected.size() == rounds && tc_component_registry_instance_count(type) == rounds);
    tc_runtime_type_registry_foreach_instance(type, [](void* instance, void* data) {
        auto& remaining = *static_cast<std::unordered_set<void*>*>(data);
        const auto removed = remaining.erase(instance);
        assert(removed == 1);
        return true;
    }, &expected);
    assert(expected.empty());

    tc_scene_free(room);
    assert(!tc_scene_alive(room) && tc_component_registry_instance_count(type) == playing.retained.size());
    tc_scene_free(current);
    assert(tc_component_registry_instance_count(type) == 0);
    tc_scene_pool_shutdown();
    tc_entity_pool_registry_shutdown();
    tc_runtime_type_registry_clear();
    tc_intern_cleanup();
}
