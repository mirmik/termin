#include "termin/scene/scene_manager.hpp"
#include "termin/scene/internal/scene_candidate.hpp"

#include <filesystem>
#include <exception>
#include <fstream>
#include <sstream>

extern "C" {
#include "core/tc_scene_extension.h"
#include "tc_profiler.h"
#include <tcbase/tc_log.h>
#include <tcbase/tc_uuid.h>
}

namespace termin {
    namespace {
        const char* role_name(SceneRole role) {
            return role == SceneRole::Authoring ? "authoring" : "runtime";
        }

        // A callback can erase the current entry, rehash the map or reuse a key
        // for another generation. Only visit bindings that survive until their turn.
        auto scene_bindings(const auto& scenes) {
            std::vector<std::pair<SceneKey, tc_scene_handle>> bindings;
            bindings.reserve(scenes.size());
            for (const auto& [key, record] : scenes) {
                if (!record.closing) bindings.emplace_back(key, record.handle);
            }
            return bindings;
        }
    }

    std::size_t SceneKeyHash::operator()(const SceneKey& key) const noexcept {
        const auto identity_hash = std::hash<std::string>{}(key.identity);
        const auto role_hash = std::hash<std::uint8_t>{}(static_cast<std::uint8_t>(key.role));
        return identity_hash ^ (role_hash + 0x9e3779b9U + (identity_hash << 6U) + (identity_hash >> 2U));
    }

    SceneManager::SceneManager() = default;
    SceneManager::~SceneManager() { shutdown(); }

    void SceneManager::shutdown() {
        // Unlike an ordinary group close, the final pass must leave no new
        // registrations with a work callback pointing to this manager.
        _shutting_down = true;
        close_all_scenes();
    }

    tc_scene_handle SceneManager::create_scene(const SceneKey& key,
                                               const std::vector<tc_scene_ext_type_id>& extensions) {
        if (key.identity.empty()) {
            tc_log(TC_LOG_ERROR, "[SceneManager] create_scene: empty scene identity");
            return TC_SCENE_HANDLE_INVALID;
        }
        if (has_scene(key)) {
            tc_log(TC_LOG_ERROR, "[SceneManager] create_scene: scene '%s' (%s) already exists",
                   key.identity.c_str(), role_name(key.role));
            return TC_SCENE_HANDLE_INVALID;
        }
        const tc_scene_handle handle = tc_scene_new();
        if (!tc_scene_handle_valid(handle)) {
            tc_log(TC_LOG_ERROR, "[SceneManager] create_scene: failed to create scene '%s'", key.identity.c_str());
            return TC_SCENE_HANDLE_INVALID;
        }
        tc_scene_set_name(handle, key.identity.c_str());
        for (tc_scene_ext_type_id type_id : extensions) {
            if (!tc_scene_ext_attach(handle, type_id)) {
                tc_log(TC_LOG_ERROR, "[SceneManager] failed to attach scene extension %llu to scene '%s'",
                       (unsigned long long)type_id, key.identity.c_str());
            }
        }
        if (!register_scene(key, handle)) {
            tc_log(TC_LOG_ERROR, "[SceneManager] create_scene: failed to register scene '%s' (%s)",
                   key.identity.c_str(), role_name(key.role));
            tc_scene_free(handle);
            return TC_SCENE_HANDLE_INVALID;
        }
        return handle;
    }

    bool SceneManager::close_scene(const SceneKey& key) {
        auto it = _scenes.find(key);
        if (it == _scenes.end()) {
            tc_log(TC_LOG_ERROR, "[SceneManager] close_scene: scene '%s' (%s) not found",
                   key.identity.c_str(), role_name(key.role));
            return false;
        }
        auto& record = it->second;
        if (record.closing) {
            tc_log_error("[SceneManager] close_scene: scene '%s' (%s) is already closing",
                         key.identity.c_str(), role_name(key.role));
            return false;
        }
        const tc_scene_handle handle = record.handle;
        // A reference to this entry survives rehash. Its iterator does not.
        const SceneKey registered_key = it->first;
        record.closing = true;
        try {
            invoke_before_scene_close(registered_key);
            if (_before_scene_destroy_guard) _before_scene_destroy_guard(handle);
        } catch (...) {
            record.closing = false;
            throw;
        }
        _scenes.erase(registered_key);
        tc_scene_set_work_callback(handle, nullptr, nullptr);
        tc_scene_free(handle);
        notify_work_changed();
        return true;
    }

    bool SceneManager::close_scene(tc_scene_handle scene) {
        const auto key = key_of(scene);
        if (!key) {
            tc_log(TC_LOG_ERROR, "[SceneManager] close_scene: scene handle is not registered");
            return false;
        }
        return close_scene(*key);
    }

    void SceneManager::close_all_scenes() {
        for (const auto& [key, handle] : scene_bindings(_scenes)) {
            if (tc_scene_handle_eq(get_scene(key), handle)) close_scene(key);
        }
    }

    void SceneManager::close_scenes(SceneRole role) {
        for (const auto& [key, handle] : scene_bindings(_scenes)) {
            if (key.role == role && tc_scene_handle_eq(get_scene(key), handle)) close_scene(key);
        }
    }

    bool SceneManager::register_scene(const SceneKey& key, tc_scene_handle scene) {
        return register_scene_impl(key, scene, nullptr);
    }

    bool SceneManager::publish_scene(const SceneKey& key, SceneCandidate&& candidate) {
        return register_scene_impl(key, candidate.handle(), &candidate);
    }

    bool SceneManager::register_scene_impl(const SceneKey& key, tc_scene_handle scene, SceneCandidate* candidate,
                                           bool notify) {
        if (_shutting_down) {
            tc_log_error("[SceneManager] register_scene: cannot register '%s' during shutdown", key.identity.c_str());
            return false;
        }
        if (key.identity.empty()) {
            tc_log(TC_LOG_ERROR, "[SceneManager] register_scene: empty scene identity");
            return false;
        }
        if (!tc_scene_alive(scene)) {
            tc_log(TC_LOG_ERROR, "[SceneManager] register_scene: invalid or dead handle for scene '%s' (%s)",
                   key.identity.c_str(), role_name(key.role));
            return false;
        }
        if (!candidate && !tc_scene_pool_is_published(scene)) {
            tc_log_error("[SceneManager] register_scene: scene '%s' requires its private owner", key.identity.c_str());
            return false;
        }
        if (has_scene(key)) {
            tc_log(TC_LOG_ERROR, "[SceneManager] register_scene: scene '%s' (%s) already exists",
                   key.identity.c_str(), role_name(key.role));
            return false;
        }
        if (const auto existing = key_of(scene)) {
            tc_log(TC_LOG_ERROR, "[SceneManager] register_scene: handle is already registered as '%s' (%s)",
                   existing->identity.c_str(), role_name(existing->role));
            return false;
        }
        // Allocate first. From insertion to publication there are no external
        // calls, so rollback cannot expose a binding or emit a spurious wake.
        auto entry = _scenes.emplace(key, SceneRecord{scene, {}}).first;
        if (candidate && !candidate->publish()) {
            _scenes.erase(entry);
            tc_log_error("[SceneManager] register_scene: invalid candidate for '%s'", key.identity.c_str());
            return false;
        }
        tc_scene_set_work_callback(scene, [](void* owner) {
            static_cast<SceneManager*>(owner)->notify_work_changed();
        }, this);
        if (notify) notify_work_changed();
        return true;
    }

    bool SceneManager::unregister_scene(const SceneKey& key) {
        const auto it = _scenes.find(key);
        if (it == _scenes.end()) {
            tc_log(TC_LOG_ERROR, "[SceneManager] unregister_scene: scene '%s' (%s) not found",
                   key.identity.c_str(), role_name(key.role));
            return false;
        }
        if (it->second.closing) {
            tc_log_error("[SceneManager] unregister_scene: scene '%s' (%s) is closing",
                         key.identity.c_str(), role_name(key.role));
            return false;
        }
        tc_scene_set_work_callback(it->second.handle, nullptr, nullptr);
        _scenes.erase(it);
        notify_work_changed();
        return true;
    }

    bool SceneManager::rekey_scene(const SceneKey& source, const SceneKey& destination) {
        if (destination.identity.empty()) {
            tc_log(TC_LOG_ERROR, "[SceneManager] rekey_scene: empty destination identity");
            return false;
        }
        auto source_it = _scenes.find(source);
        if (source_it == _scenes.end()) {
            tc_log(TC_LOG_ERROR, "[SceneManager] rekey_scene: source scene '%s' (%s) not found",
                   source.identity.c_str(), role_name(source.role));
            return false;
        }
        if (source == destination) return true;
        if (source_it->second.closing || _shutting_down) {
            tc_log_error("[SceneManager] rekey_scene: scene '%s' (%s) is closing",
                         source.identity.c_str(), role_name(source.role));
            return false;
        }
        if (source.role != destination.role) {
            tc_log(TC_LOG_ERROR, "[SceneManager] rekey_scene: cannot change scene role from %s to %s",
                   role_name(source.role), role_name(destination.role));
            return false;
        }
        if (_scenes.contains(destination)) {
            tc_log(TC_LOG_ERROR, "[SceneManager] rekey_scene: destination scene '%s' (%s) already exists",
                   destination.identity.c_str(), role_name(destination.role));
            return false;
        }

        auto node = _scenes.extract(source_it);
        node.key() = destination;
        _scenes.insert(std::move(node));
        return true;
    }

    tc_scene_handle SceneManager::get_scene(const SceneKey& key) const {
        const auto it = _scenes.find(key);
        return it != _scenes.end() ? it->second.handle : TC_SCENE_HANDLE_INVALID;
    }

    tc_scene_handle SceneManager::elevate_scene(const SceneKey& key) {
        const tc_scene_handle existing = get_scene(key);
        if (tc_scene_alive(existing)) {
            return existing;
        }
        if (key.identity.empty()) {
            tc_log(TC_LOG_ERROR, "[SceneManager] elevate_scene: empty scene identity");
            return TC_SCENE_HANDLE_INVALID;
        }
        if (!_scene_elevator) {
            tc_log(TC_LOG_ERROR,
                   "[SceneManager] elevate_scene: no provider can materialize scene '%s' (%s)",
                   key.identity.c_str(),
                   role_name(key.role));
            return TC_SCENE_HANDLE_INVALID;
        }
        if (!_elevating_scenes.emplace(key).second) {
            tc_log(TC_LOG_ERROR,
                   "[SceneManager] elevate_scene: recursive elevation of scene '%s' (%s)",
                   key.identity.c_str(),
                   role_name(key.role));
            return TC_SCENE_HANDLE_INVALID;
        }

        bool provided = false;
        try {
            provided = _scene_elevator(key);
        } catch (const std::exception& error) {
            tc_log(TC_LOG_ERROR,
                   "[SceneManager] elevate_scene: provider failed for scene '%s' (%s): %s",
                   key.identity.c_str(),
                   role_name(key.role),
                   error.what());
        } catch (...) {
            tc_log(TC_LOG_ERROR,
                   "[SceneManager] elevate_scene: provider failed for scene '%s' (%s) with an unknown exception",
                   key.identity.c_str(),
                   role_name(key.role));
        }
        _elevating_scenes.erase(key);
        if (!provided) {
            tc_log(TC_LOG_ERROR,
                   "[SceneManager] elevate_scene: provider could not materialize scene '%s' (%s)",
                   key.identity.c_str(),
                   role_name(key.role));
            return TC_SCENE_HANDLE_INVALID;
        }

        const tc_scene_handle materialized = get_scene(key);
        if (!tc_scene_alive(materialized)) {
            tc_log(TC_LOG_ERROR,
                   "[SceneManager] elevate_scene: provider reported success without registering scene '%s' (%s)",
                   key.identity.c_str(),
                   role_name(key.role));
            return TC_SCENE_HANDLE_INVALID;
        }
        return materialized;
    }

    bool SceneManager::has_scene(const SceneKey& key) const { return _scenes.contains(key); }

    const SceneKey* SceneManager::registered_key(tc_scene_handle scene) const noexcept {
        if (!tc_scene_alive(scene)) return nullptr;
        for (const auto& [key, record] : _scenes) {
            if (tc_scene_handle_eq(scene, record.handle)) return &key;
        }
        return nullptr;
    }

    bool SceneManager::is_registered(tc_scene_handle scene) const noexcept {
        return registered_key(scene) != nullptr;
    }

    std::optional<SceneKey> SceneManager::key_of(tc_scene_handle scene) const {
        if (const auto* key = registered_key(scene)) return *key;
        return std::nullopt;
    }

    std::vector<ManagedSceneInfo> SceneManager::scene_entries() const {
        std::vector<ManagedSceneInfo> result;
        result.reserve(_scenes.size());
        for (const auto& [key, record] : _scenes) result.push_back({key, record.handle, record.path});
        return result;
    }

    bool SceneManager::configure_entity_classification(const std::vector<std::string>& layer_names,
                                                       const std::vector<std::string>& flag_names,
                                                       std::string* error) {
        std::string local_error;
        std::string* diagnostic = error ? error : &local_error;
        if (!_entity_classification.configure(layer_names, flag_names, diagnostic)) {
            tc_log(TC_LOG_ERROR,
                   "[SceneManager] configure_entity_classification rejected: %s",
                   diagnostic->c_str());
            return false;
        }
        return true;
    }

    const EntityClassificationRegistry& SceneManager::entity_classification() const noexcept {
        return _entity_classification;
    }

    EntityClassificationRegistry& SceneManager::entity_classification() noexcept {
        return _entity_classification;
    }

    std::string SceneManager::get_scene_path(const SceneKey& key) const {
        const auto it = _scenes.find(key);
        return it != _scenes.end() ? it->second.path : "";
    }

    std::string SceneManager::get_scene_path(tc_scene_handle scene) const {
        const auto key = key_of(scene);
        return key ? get_scene_path(*key) : "";
    }

    bool SceneManager::set_scene_path(const SceneKey& key, const std::string& path) {
        auto it = _scenes.find(key);
        if (it == _scenes.end()) {
            tc_log(TC_LOG_ERROR, "[SceneManager] set_scene_path: scene '%s' (%s) not found",
                   key.identity.c_str(), role_name(key.role));
            return false;
        }
        it->second.path = path;
        tc_scene_set_source_path(it->second.handle, path.empty() ? nullptr : path.c_str());
        return true;
    }

    bool SceneManager::set_scene_path(tc_scene_handle scene, const std::string& path) {
        const auto key = key_of(scene);
        if (!key) {
            tc_log(TC_LOG_ERROR, "[SceneManager] set_scene_path: scene handle is not registered");
            return false;
        }
        return set_scene_path(*key, path);
    }

    tc_scene_mode SceneManager::get_mode(const SceneKey& key) const {
        const auto it = _scenes.find(key);
        return it == _scenes.end() ? TC_SCENE_MODE_INACTIVE : tc_scene_get_mode(it->second.handle);
    }

    tc_scene_mode SceneManager::get_mode(tc_scene_handle scene) const {
        const auto key = key_of(scene);
        return key ? get_mode(*key) : TC_SCENE_MODE_INACTIVE;
    }

    bool SceneManager::set_mode(const SceneKey& key, tc_scene_mode mode) {
        const auto it = _scenes.find(key);
        if (it == _scenes.end()) {
            tc_log(TC_LOG_ERROR, "[SceneManager] set_mode: scene '%s' (%s) not found",
                   key.identity.c_str(), role_name(key.role));
            return false;
        }
        tc_scene_set_mode(it->second.handle, mode);
        return true;
    }

    bool SceneManager::set_mode(tc_scene_handle scene, tc_scene_mode mode) {
        const auto key = key_of(scene);
        if (!key) {
            tc_log(TC_LOG_ERROR, "[SceneManager] set_mode: scene handle is not registered");
            return false;
        }
        return set_mode(*key, mode);
    }

    bool SceneManager::has_play_scenes() const {
        for (const auto& [key, record] : _scenes) {
            (void)key;
            if (tc_scene_get_mode(record.handle) == TC_SCENE_MODE_PLAY) return true;
        }
        return false;
    }

    tc_scene_work_state SceneManager::work_state() const {
        tc_scene_work_state result{};
        result.render_requested = _render_requested || _frame_requested;
        for (const auto& [key, record] : _scenes) {
            const auto state = tc_scene_get_work_state(record.handle);
            result.pending_update |= state.pending_update;
            result.continuous_update |= state.continuous_update;
            result.render_requested |= state.render_requested;
        }
        return result;
    }

    void SceneManager::set_work_callback(std::function<void()> callback) {
        _work_changed = callback ? std::make_shared<std::function<void()>>(std::move(callback)) : nullptr;
    }

    void SceneManager::notify_work_changed() {
        // Observers run after commit. Never unwind a scene lifecycle operation
        // through a C callback, even when the observer replaces itself.
        try {
            const auto callback = _work_changed;
            if (callback) (*callback)();
        } catch (...) {
            tc_log_error("[SceneManager] Work notification failed");
        }
    }

    bool SceneManager::tick(double dt) {
        const bool profile = tc_profiler_enabled();
        for (const auto& [key, handle] : scene_bindings(_scenes)) {
            if (!tc_scene_handle_eq(get_scene(key), handle)) continue;
            const tc_scene_mode mode = tc_scene_get_mode(handle);
            if (mode == TC_SCENE_MODE_INACTIVE) continue;
            std::string section;
            if (profile) {
                section = (mode == TC_SCENE_MODE_STOP ? "Scene Editor Update: " : "Scene Update: ") + key.identity;
                tc_profiler_begin_section(section.c_str());
            }
            if (mode == TC_SCENE_MODE_STOP) tc_scene_editor_update(handle, dt);
            else if (mode == TC_SCENE_MODE_PLAY) tc_scene_update(handle, dt);
            if (profile) tc_profiler_end_section();
        }
        bool scene_requested = false;
        for (const auto& [key, record] : _scenes) {
            (void)key;
            scene_requested = tc_scene_consume_render_request(record.handle) || scene_requested;
        }
        _render_all_this_tick = consume_render_request();
        const bool frame_requested = std::exchange(_frame_requested, false);
        return has_play_scenes() || _render_all_this_tick || frame_requested || scene_requested;
    }

    void SceneManager::request_render() { _render_requested = true; notify_work_changed(); }
    void SceneManager::request_frame() { _frame_requested = true; notify_work_changed(); }
    bool SceneManager::consume_render_request() {
        const bool requested = _render_requested;
        _render_requested = false;
        return requested;
    }

    std::string SceneManager::read_json_file(const std::string& path) {
        std::ifstream file(path);
        if (!file.is_open()) {
            tc_log(TC_LOG_ERROR, "[SceneManager] read_json_file: failed to open '%s'", path.c_str());
            return "";
        }
        std::stringstream buffer;
        buffer << file.rdbuf();
        return buffer.str();
    }

    bool SceneManager::write_json_file(const std::string& path, const std::string& json) {
        const std::filesystem::path filepath(path);
        char save_id[TC_UUID_SIZE];
        if (!tc_generate_uuid(save_id)) return false;
        const auto temp_path = filepath.parent_path() / (std::string(".termin-scene-") + save_id + ".tmp");
        std::ofstream file(temp_path);
        if (!file.is_open()) {
            tc_log(TC_LOG_ERROR, "[SceneManager] write_json_file: failed to create temp file for '%s'", path.c_str());
            return false;
        }
        file << json;
        file.close();
        std::error_code ec;
        if (file) {
            std::filesystem::rename(temp_path, filepath, ec);
            if (!ec)
                return true;
            tc_log(TC_LOG_ERROR, "[SceneManager] write_json_file: failed to rename temp file to '%s': %s",
                   path.c_str(), ec.message().c_str());
        } else {
            tc_log(TC_LOG_ERROR, "[SceneManager] write_json_file: failed to write to '%s'", temp_path.string().c_str());
        }
        std::filesystem::remove(temp_path, ec);
        if (ec)
            tc_log_error("[SceneManager] failed to remove '%s': %s", temp_path.string().c_str(), ec.message().c_str());
        return false;
    }

    void SceneManager::set_on_after_render(AfterRenderCallback callback) { _on_after_render = std::move(callback); }
    void SceneManager::set_on_before_scene_close(BeforeSceneCloseCallback callback) {
        _on_before_scene_close = std::move(callback);
    }
    void SceneManager::set_before_scene_destroy_guard(BeforeSceneDestroyGuard guard) {
        _before_scene_destroy_guard = std::move(guard);
    }
    void SceneManager::set_scene_elevator(SceneElevationCallback callback) {
        _scene_elevator = std::move(callback);
    }
    void SceneManager::invoke_after_render() { if (_on_after_render) _on_after_render(); }
    void SceneManager::invoke_before_scene_close(const SceneKey& key) {
        if (_on_before_scene_close) _on_before_scene_close(key);
    }
} // namespace termin
