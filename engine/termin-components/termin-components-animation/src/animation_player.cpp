#include <cstring>
#include <cmath>
#include <utility>
#include <components/mesh_component.hpp>
#include <tc_inspect_cpp.hpp>
#include <tcbase/tc_log.hpp>
#include <termin/animation/animation_player.hpp>
#include <termin/entity/component_registry.hpp>
#include <termin/entity/entity.hpp>
#include <termin/render/skeleton_controller.hpp>

namespace termin {
    namespace {
        const tc_animation* resolve_animation_version(tc_animation_handle handle, uint32_t version) {
            const tc_animation* animation = tc_animation_get(handle);
            if (!animation || animation->header.version != version) {
                tc::Log::error("[AnimationPlayer] animation disappeared or changed during a callback");
                return nullptr;
            }
            return animation;
        }

        void apply_entity_transform(Entity entity,
                                    const Vec3* translation,
                                    const Quat* rotation,
                                    const Vec3* scale) {
            if (!entity.valid()) {
                return;
            }
            GeneralTransform3 transform = entity.transform();
            if (translation) {
                transform.set_local_position(*translation);
            }
            if (rotation) {
                transform.set_local_rotation(*rotation);
            }
            if (scale) {
                transform.set_local_scale(*scale);
            }
        }
    } // namespace

    AnimationPlayer::AnimationPlayer()
        : CxxComponent("AnimationPlayer") {
        _c.has_update = true;
    }

    void AnimationPlayer::register_type() {
        auto descriptor = ComponentTypeDescriptorBuilder::native<AnimationPlayer>(
            "AnimationPlayer", "termin-components-animation", "Component");
        descriptor.category("Animation");
        auto& inspect = descriptor.inspect();
        inspect.add_with_callbacks<AnimationPlayer, std::vector<animation::TcAnimationClip>>(
            "AnimationPlayer",
            "clips",
            "Animation Clips",
            "list[tc_animation_clip]",
            [](AnimationPlayer* self) -> const auto& { return self->clips; },
            [](AnimationPlayer* self, std::vector<animation::TcAnimationClip> value) {
                self->set_clips(std::move(value));
            });
        inspect.add_with_callbacks<AnimationPlayer, std::vector<Entity>>(
            "AnimationPlayer",
            "node_targets",
            "Node Targets",
            "list[entity]",
            [](AnimationPlayer* self) -> const auto& { return self->node_targets; },
            [](AnimationPlayer* self, std::vector<Entity> value) { self->set_node_targets(std::move(value)); });
        inspect.add_with_callbacks<AnimationPlayer, std::string>(
            "AnimationPlayer",
            "_current_clip_name",
            "Current Clip",
            "clip_selector",
            [](AnimationPlayer* self) -> const auto& { return self->_current_clip_name; },
            [](AnimationPlayer* self, const std::string& value) { self->set_current(value); });
        tc::stage_inspect_field(
            descriptor.inspect(), &AnimationPlayer::playing, "AnimationPlayer", "playing", "Playing", "bool");
        (void)descriptor.commit();
    }

    void AnimationPlayer::start() {
        CxxComponent::start();

        _rebuild_clips_map();
        _acquire_skeleton();
    }

    void AnimationPlayer::on_removed_from_entity() {
        _clear_channel_mapping();
        CxxComponent::on_removed_from_entity();
    }

    void AnimationPlayer::add_clip(const animation::TcAnimationClip& clip) {
        clips.push_back(clip);
        _index_clip(clips.size() - 1);
    }

    void AnimationPlayer::set_clips(std::vector<animation::TcAnimationClip> value) {
        _clear_channel_mapping();
        clips = std::move(value);
        _rebuild_clips_map();
    }

    void AnimationPlayer::set_node_targets(std::vector<Entity> value) {
        _clear_channel_mapping();
        node_targets = std::move(value);
    }

    void AnimationPlayer::_index_clip(size_t index) {
        const char* name = clips[index].name();
        if (!name || !name[0])
            return;
        _clips_map[name] = index;
        // A later clip of the same name wins, including after reordering.
        if (_current_clip_name == name) {
            if (_current_index >= 0)
                _clear_channel_mapping();
            _current_index = static_cast<int>(index);
        }
    }

    void AnimationPlayer::_rebuild_clips_map() {
        _clips_map.clear();
        _current_index = -1;
        // start() can follow an explicit seek on a paused player. Keep that
        // pose until the next sample, when we can also resolve newly added bones.
        _mapped_clip_version = 0;
        for (size_t i = 0; i < clips.size(); ++i)
            _index_clip(i);
    }

    void AnimationPlayer::_acquire_skeleton() {
        if (!entity().valid()) {
            tc::Log::warn("[AnimationPlayer::_acquire_skeleton] entity not valid");
            return;
        }

        SkeletonController* sc = entity().get_component<SkeletonController>();
        if (sc != nullptr) {
            _target_skeleton_controller.reset(sc);
        }
    }

    void AnimationPlayer::set_target_skeleton_controller(SkeletonController* controller) {
        _target_skeleton_controller.reset(controller);
        _mapped_clip_version = 0;
    }

    SkeletonInstance* AnimationPlayer::target_skeleton() const {
        SkeletonController* ctrl = _target_skeleton_controller.get();
        if (!ctrl) {
            return nullptr;
        }
        return ctrl->skeleton_instance();
    }

    void AnimationPlayer::set_current(const std::string& name) {
        if (_clips_map.empty() && !clips.empty()) {
            _rebuild_clips_map();
        }
        _current_clip_name = name;
        auto it = _clips_map.find(name);
        const int index = it != _clips_map.end() ? static_cast<int>(it->second) : -1;
        if (_current_index != index) {
            _clear_channel_mapping();
            _current_index = index;
        }
    }

    void AnimationPlayer::play(const std::string& name, bool restart) {
        if (_clips_map.empty() && !clips.empty()) {
            _rebuild_clips_map();
        }
        auto it = _clips_map.find(name);
        if (it == _clips_map.end()) {
            tc::Log::warn("[AnimationPlayer::play] clip '%s' not found", name.c_str());
            return;
        }

        int new_index = (int)it->second;
        if (_current_index != new_index || restart) {
            _clear_channel_mapping();
            time = 0.0;
        }

        _current_index = new_index;
        _current_clip_name = name;
        playing = true;
    }

    void AnimationPlayer::_clear_channel_mapping() {
        for (auto& mapping : _track_mappings) {
            if (mapping.applied_weights && mapping.node_entity.valid()) {
                if (auto* mesh = mapping.node_entity.get_component<MeshComponent>())
                    mesh->reset_animated_morph_weights();
            }
        }
        _channel_mappings.clear();
        _track_mappings.clear();
        _samples_buffer.clear();
        _weight_samples.clear();
        _mapped_clip_version = 0;
    }

    void AnimationPlayer::_build_channel_mapping() {
        _clear_channel_mapping();

        if (_current_index < 0 || _current_index >= (int)clips.size()) {
            return;
        }

        const tc_animation_handle handle = clips[_current_index].handle;
        const tc_animation* anim = tc_animation_get(handle);
        if (!anim) {
            return;
        }
        const uint32_t version = anim->header.version;

        TcSkeleton skeleton_owner;
        if (SkeletonInstance* skel_inst = target_skeleton()) {
            skeleton_owner = skel_inst->skeleton();
        }
        anim = resolve_animation_version(handle, version);
        if (!anim) {
            return;
        }

        if (anim->track_count > 0) {
            SkeletonController* skeleton_controller = _target_skeleton_controller.get();
            const size_t count = anim->track_count;
            _track_mappings.resize(count);
            for (size_t i = 0; i < count; ++i) {
                anim = resolve_animation_version(handle, version);
                if (!anim) {
                    return;
                }
                const tc_animation_track& track = anim->tracks[i];
                ChannelMapping& mapping = _track_mappings[i];
                if (track.target_node_index >= 0 &&
                    static_cast<size_t>(track.target_node_index) < node_targets.size()) {
                    mapping.node_entity = node_targets[static_cast<size_t>(track.target_node_index)];
                }
                if (track.path != TC_ANIMATION_PATH_WEIGHTS && skeleton_controller && mapping.node_entity.valid()) {
                    const std::vector<Entity>& bones = skeleton_controller->bone_entities;
                    for (size_t bone_index = 0; bone_index < bones.size(); ++bone_index) {
                        if (bones[bone_index] == mapping.node_entity) {
                            mapping.bone_index = static_cast<int>(bone_index);
                            break;
                        }
                    }
                }
                if (track.interpolation == TC_ANIMATION_INTERPOLATION_CUBIC_SPLINE) {
                    tc::Log::warn(
                        "[AnimationPlayer::_build_channel_mapping] track %zu target node %d "
                        "is preserved but playback for path=%u interpolation=%u is unsupported",
                        i,
                        track.target_node_index,
                        static_cast<unsigned>(track.path),
                        static_cast<unsigned>(track.interpolation));
                } else if (!mapping.node_entity.valid()) {
                    tc::Log::warn(
                        "[AnimationPlayer::_build_channel_mapping] no entity for track %zu target node %d",
                        i,
                        track.target_node_index);
                } else if (track.path == TC_ANIMATION_PATH_WEIGHTS) {
                    if (_weight_samples.size() < track.values.weights.component_count)
                        _weight_samples.resize(track.values.weights.component_count);
                    if (!mapping.node_entity.get_component<MeshComponent>()) {
                        tc::Log::warn("[AnimationPlayer::_build_channel_mapping] no MeshComponent for "
                                      "weight track %zu target node %d", i, track.target_node_index);
                    }
                }
                // A diagnostic callback can replace the targets or selection.
                if (_track_mappings.size() != count)
                    return;
            }
            if (resolve_animation_version(handle, version)) {
                _mapped_clip_version = version;
            }
            return;
        }

        // Build mapping from channel index to either bone index or imported node entity.
        const size_t count = anim->channel_count;
        _channel_mappings.resize(count);
        for (size_t i = 0; i < count; i++) {
            anim = resolve_animation_version(handle, version);
            if (!anim) {
                return;
            }
            const char* target_name = anim->channels[i].target_name;
            const bool has_target_name = target_name && target_name[0] != '\0';
            const tc_skeleton* skel = skeleton_owner.get();
            int bone_idx = (skel && has_target_name) ? tc_skeleton_find_bone(skel, target_name) : -1;
            _channel_mappings[i].bone_index = bone_idx;
            if (bone_idx < 0) {
                _channel_mappings[i].node_entity = _find_node_target(target_name);
                if (!_channel_mappings[i].node_entity.valid()) {
                    tc::Log::warn("[AnimationPlayer::_build_channel_mapping] no target for channel '%s'",
                                  target_name ? target_name : "<null>");
                    if (_channel_mappings.size() != count)
                        return;
                }
            }
        }

        // Resize samples buffer
        if (resolve_animation_version(handle, version)) {
            _samples_buffer.resize(count);
            _mapped_clip_version = version;
        }
    }

    void AnimationPlayer::update(float dt) {
        if (!playing || _current_index < 0) {
            return;
        }

        time += dt;

        _apply_current_clip(time);
    }

    void AnimationPlayer::update_bones_at_time(double t) {
        if (_current_index < 0 || _current_index >= (int)clips.size()) {
            tc::Log::warn("[AnimationPlayer::update_bones_at_time] no current clip: index=%d clips=%zu",
                          _current_index,
                          clips.size());
            return;
        }

        // Lazy skeleton acquisition (in case start() was called before SkeletonController existed)
        if (!_target_skeleton_controller.valid()) {
            _acquire_skeleton();
        }

        _apply_current_clip(t);
    }

    void AnimationPlayer::_apply_current_clip(double t) {
        if (_current_index < 0 || _current_index >= static_cast<int>(clips.size())) {
            return;
        }
        const tc_animation_handle handle = clips[_current_index].handle;
        if (!tc_animation_ensure_loaded(handle) ||
            _current_index < 0 || _current_index >= static_cast<int>(clips.size()) ||
            !tc_animation_handle_eq(handle, clips[_current_index].handle)) {
            return;
        }
        const tc_animation* anim = tc_animation_get(handle);
        if (_mapped_clip_version == 0 || _mapped_clip_version != anim->header.version) {
            _build_channel_mapping();
        }
        if (_mapped_clip_version == 0) {
            return;
        }
        anim = resolve_animation_version(handle, _mapped_clip_version);
        if (!anim) {
            return;
        }
        if (anim->track_count > 0) {
            _apply_tracks_at_time(handle, t);
            return;
        }
        size_t count = tc_animation_sample(anim, t, _samples_buffer.data());
        if (count > 0) {
            _apply_sample(_samples_buffer.data(), count);
        }
    }

    Entity AnimationPlayer::_find_node_target(const char* target_name) const {
        if (!target_name || target_name[0] == '\0') {
            return Entity();
        }

        for (const Entity& target : node_targets) {
            if (!target.valid()) {
                continue;
            }
            const char* name = target.name();
            if (name && std::strcmp(name, target_name) == 0) {
                return target;
            }
        }
        return Entity();
    }

    void AnimationPlayer::_apply_tracks_at_time(tc_animation_handle handle, double t_seconds) {
        const uint32_t version = _mapped_clip_version;
        const tc_animation* animation = resolve_animation_version(handle, version);
        if (!animation || animation->track_count == 0) {
            return;
        }
        const size_t count = animation->track_count;

        if (animation->loop && animation->duration > 0.0) {
            t_seconds = std::fmod(t_seconds, animation->duration);
            if (t_seconds < 0.0) {
                t_seconds += animation->duration;
            }
        }
        const double t_ticks = t_seconds * animation->tps;
        SkeletonController* skeleton_controller = _target_skeleton_controller.get();
        for (size_t i = 0; i < count && i < _track_mappings.size(); ++i) {
            animation = resolve_animation_version(handle, version);
            if (!animation) {
                return;
            }
            const tc_animation_track& track = animation->tracks[i];
            if (track.interpolation == TC_ANIMATION_INTERPOLATION_CUBIC_SPLINE) {
                continue;
            }

            ChannelMapping& mapping = _track_mappings[i];
            if (track.path == TC_ANIMATION_PATH_WEIGHTS) {
                // A component may have been replaced while its entity stayed alive.
                if (!mapping.node_entity.valid())
                    continue;
                auto* mesh = mapping.node_entity.get_component<MeshComponent>();
                if (!mesh)
                    continue;
                const size_t width = track.values.weights.component_count;
                if (!tc_animation_track_sample_weights(&track, t_ticks, _weight_samples.data(), width)) {
                    tc::Log::error("[AnimationPlayer::_apply_tracks_at_time] failed to sample weight track %zu", i);
                    continue;
                }
                if (mesh->set_animated_morph_weights(_weight_samples.data(), width)) {
                    mapping.applied_weights = true;
                } else {
                    tc::Log::error("[AnimationPlayer::_apply_tracks_at_time] failed to apply weight track %zu", i);
                }
                continue;
            }

            tc_animation_track_sample_result sample{};
            if (!tc_animation_track_sample(&track, t_ticks, &sample)) {
                tc::Log::error("[AnimationPlayer::_apply_tracks_at_time] failed to sample track %zu", i);
                continue;
            }

            if (mapping.bone_index >= 0 && !skeleton_controller) {
                continue;
            }
            const Entity target = mapping.bone_index >= 0
                                      ? skeleton_controller->bone_entity(mapping.bone_index)
                                      : mapping.node_entity;
            switch (sample.path) {
            case TC_ANIMATION_PATH_TRANSLATION:
                apply_entity_transform(target, &sample.value.translation, nullptr, nullptr);
                break;
            case TC_ANIMATION_PATH_ROTATION:
                apply_entity_transform(target, nullptr, &sample.value.rotation, nullptr);
                break;
            case TC_ANIMATION_PATH_SCALE:
                apply_entity_transform(target, nullptr, nullptr, &sample.value.scale);
                break;
            case TC_ANIMATION_PATH_WEIGHTS:
                break;
            }
        }
    }

    void AnimationPlayer::_apply_sample(const tc_channel_sample* samples, size_t count) {
        if (!samples) {
            tc::Log::warn("[AnimationPlayer::_apply_sample] samples=null");
            return;
        }

        if (count == 0) {
            tc::Log::warn("[AnimationPlayer::_apply_sample] count=0");
            return;
        }

        if (_channel_mappings.empty()) {
            tc::Log::warn("[AnimationPlayer::_apply_sample] _channel_mappings is empty! count=%zu", count);
            return;
        }

        SkeletonController* skeleton_controller = _target_skeleton_controller.get();
        for (size_t i = 0; i < count && i < _channel_mappings.size(); ++i) {
            const tc_channel_sample& ch = samples[i];
            const Vec3* tr_ptr = ch.has_translation ? &ch.translation : nullptr;
            const Quat* rot_ptr = ch.has_rotation ? &ch.rotation : nullptr;

            Vec3 sc{1.0, 1.0, 1.0};
            const Vec3* sc_ptr = nullptr;
            if (ch.has_scale) {
                sc = {ch.scale, ch.scale, ch.scale};
                sc_ptr = &sc;
            }

            const ChannelMapping& mapping = _channel_mappings[i];
            if (mapping.bone_index >= 0) {
                if (skeleton_controller) {
                    apply_entity_transform(
                        skeleton_controller->bone_entity(mapping.bone_index), tr_ptr, rot_ptr, sc_ptr);
                }
                continue;
            }
            apply_entity_transform(mapping.node_entity, tr_ptr, rot_ptr, sc_ptr);
        }
    }

} // namespace termin
