#include <components/mesh_component.hpp>
#include <core/tc_scene.h>
#include <geom/tc_vec3f.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <span>
#include <tc_inspect_cpp.hpp>
#include <tcbase/tc_log.hpp>
#include <termin/tc_scene.hpp>

namespace termin {

    struct MeshComponent::MorphCache {
        TcMesh output = TcMesh::adopt(tc_mesh_create(nullptr));
        tc_mesh_handle source = tc_mesh_handle_invalid();
        uint32_t version = 0;
        std::vector<float> weights;
    };

    namespace {

        bool try_rotation_from_euler_degrees(const tc_vec3& euler_degrees, Quat& rotation) {
            constexpr double deg2rad = 3.14159265358979323846 / 180.0;
            return Quat::try_from_euler(Vec3{euler_degrees.x * deg2rad,
                                             euler_degrees.y * deg2rad,
                                             euler_degrees.z * deg2rad},
                                        rotation);
        }

        Mat44f non_finite_matrix() {
            Mat44f result;
            const float nan = std::numeric_limits<float>::quiet_NaN();
            for (float& value : result.data) {
                value = nan;
            }
            return result;
        }

    } // namespace

    void MeshComponent::register_type() {
        auto descriptor = ComponentTypeDescriptorBuilder::native<MeshComponent>(
            "MeshComponent", "termin-components-mesh", "Component");
        auto& inspect = descriptor.inspect();
        if (!inspect.find_field("MeshComponent", "mesh_generated")) {
            tc::InspectFieldSpec spec =
                tc::inspect_field_spec("MeshComponent", "mesh_generated", "Generated Mesh", "bool");
            spec.is_inspectable = false;
            inspect.add_with_callbacks<MeshComponent, bool>(
                spec,
                [](MeshComponent* c) { return c->mesh_is_generated(); },
                [](MeshComponent* c, bool generated) { c->_set_mesh_generated_from_serialization(generated); });
        }
        if (!inspect.find_field("MeshComponent", "mesh")) {
            inspect.add_with_callbacks<MeshComponent, TcMesh>(
                "MeshComponent",
                "mesh",
                "Mesh",
                "tc_mesh",
                [](MeshComponent* c) -> TcMesh& { return c->mesh; },
                [](MeshComponent* c, const TcMesh& value) {
                    if (c->mesh_is_generated() && !value.is_valid()) {
                        c->set_generated_mesh(value);
                    } else {
                        c->set_mesh(value);
                    }
                });
        }
        if (!inspect.find_field("MeshComponent", "morph_weights")) {
            inspect.add_with_callbacks<MeshComponent, std::vector<float>>(
                "MeshComponent", "morph_weights", "Morph Weights", "list[float]",
                [](MeshComponent* c) -> const auto& { return c->morph_weights(); },
                [](MeshComponent* c, std::vector<float> weights) { c->set_morph_weights(std::move(weights)); });
        }
        if (!inspect.find_field("MeshComponent", "mesh_offset_enabled")) {
            inspect.add_with_callbacks<MeshComponent, bool>(
                "MeshComponent",
                "mesh_offset_enabled",
                "Mesh Offset",
                "bool",
                [](MeshComponent* c) { return c->mesh_offset_enabled; },
                [](MeshComponent* c, bool value) { c->set_mesh_offset_enabled(value); });
        }
        if (!inspect.find_field("MeshComponent", "mesh_offset_position")) {
            inspect.add_with_callbacks<MeshComponent, tc_vec3>(
                "MeshComponent",
                "mesh_offset_position",
                "Offset Position",
                "vec3",
                [](MeshComponent* c) -> tc_vec3& { return c->mesh_offset_position; },
                [](MeshComponent* c, const tc_vec3& value) { c->set_mesh_offset_position(value); });
        }
        if (!inspect.find_field("MeshComponent", "mesh_offset_euler")) {
            inspect.add_with_callbacks<MeshComponent, tc_vec3>(
                "MeshComponent",
                "mesh_offset_euler",
                "Offset Rotation",
                "vec3",
                [](MeshComponent* c) -> tc_vec3& { return c->mesh_offset_euler; },
                [](MeshComponent* c, const tc_vec3& value) { c->set_mesh_offset_euler(value); });
        }
        if (!inspect.find_field("MeshComponent", "mesh_offset_scale")) {
            inspect.add_with_callbacks<MeshComponent, tc_vec3>(
                "MeshComponent",
                "mesh_offset_scale",
                "Offset Scale",
                "vec3",
                [](MeshComponent* c) -> tc_vec3& { return c->mesh_offset_scale; },
                [](MeshComponent* c, const tc_vec3& value) { c->set_mesh_offset_scale(value); });
        }
        (void)descriptor.commit();
    }

    MeshComponent::MeshComponent()
        : CxxComponent("MeshComponent") {}

    MeshComponent::~MeshComponent() = default;

    void MeshComponent::set_morph_weights(std::vector<float> weights) {
        if (!std::all_of(weights.begin(), weights.end(), [](float w) { return std::isfinite(w); })) {
            tc::Log::error("[MeshComponent] non-finite morph weights");
            return;
        }
        _morph_weights = std::move(weights);
        auto scene = entity().scene();
        if (scene.valid())
            scene.request_render();
    }

    bool MeshComponent::set_animated_morph_weights(const float* weights, size_t count) {
        if (!weights || !count ||
            !std::all_of(weights, weights + count, [](float w) { return std::isfinite(w); })) {
            tc::Log::error("[MeshComponent] invalid animated morph weights");
            return false;
        }
        if (std::equal(weights, weights + count, _animated_morph_weights.begin(), _animated_morph_weights.end()))
            return true;
        _animated_morph_weights.assign(weights, weights + count);
        auto scene = entity().scene();
        if (scene.valid())
            scene.request_render();
        return true;
    }

    void MeshComponent::reset_animated_morph_weights() {
        if (_animated_morph_weights.empty())
            return;
        _animated_morph_weights.clear();
        auto scene = entity().scene();
        if (scene.valid())
            scene.request_render();
    }

    // Work in mesh-local space. Skinning sees ordinary interleaved vertices
    // and unchanged joint indices, bone weights, UVs and material sections.
    static bool blend_attribute(tc_mesh_data_builder& output, const char* name, const tc_vec3f* deltas,
                                std::span<const float> weights, bool normalize) {
        const auto* attribute = tc_vertex_layout_find(&output.layout, name);
        if (!attribute)
            return normalize; // A position-only layout has no normals.
        if (attribute->type != TC_ATTRIB_FLOAT32 || attribute->size != 3 ||
            attribute->offset + sizeof(tc_vec3f) > output.layout.stride)
            return false;
        auto* dst = static_cast<unsigned char*>(output.vertices) + attribute->offset;
        for (size_t i = 0; i < output.vertex_count; ++i, dst += output.layout.stride) {
            tc_vec3f base;
            std::memcpy(&base, dst, sizeof(base));
            tc_vec3f result = base;
            for (size_t t = 0; t < weights.size(); ++t) {
                if (weights[t] != 0)
                    result = tc_vec3f_add(result, tc_vec3f_scale(deltas[t * output.vertex_count + i], weights[t]));
            }
            if (!std::isfinite(result.x) || !std::isfinite(result.y) || !std::isfinite(result.z))
                return false;
            if (normalize)
                result = tc_vec3f_normalized_or(result, base, 1.e-8f);
            std::memcpy(dst, &result, sizeof(result));
        }
        return true;
    }

    TcMeshRead MeshComponent::morphed_geometry(const tc_mesh& source) {
        const auto& overrides = _animated_morph_weights.empty() ? _morph_weights : _animated_morph_weights;
        const std::span<const float> weights = overrides.empty()
            ? std::span<const float>(source.morph_weights, source.morph_target_count)
            : std::span<const float>(overrides);
        if (weights.size() != source.morph_target_count) {
            tc::Log::error("[MeshComponent] mesh '%s' has %zu morph targets but received %zu weights",
                           source.header.uuid, source.morph_target_count, weights.size());
            return {};
        }
        if (std::all_of(weights.begin(), weights.end(), [](float w) { return w == 0; }))
            return TcMeshRead::retain(&source);
        if (!_morph_cache)
            _morph_cache = std::make_unique<MorphCache>();
        auto& cache = *_morph_cache;
        if (tc_mesh_handle_eq(cache.source, source.handle) && cache.version == source.header.version &&
            std::equal(weights.begin(), weights.end(), cache.weights.begin(), cache.weights.end()))
            return cache.output.read();

        // Always start from the retained rest pose, including when seeking
        // backwards. Older render snapshots may still own the previous output.
        TcMeshCreateInfo info;
        info.data = {source.vertices, source.vertex_count, source.indices, source.index_count, &source.layout};
        info.submeshes = source.submeshes;
        info.submesh_count = source.submesh_count;
        info.draw_mode = static_cast<tc_draw_mode>(source.draw_mode);
        auto draft = TcMeshDraft::from_interleaved(info);
        auto& data = draft.data;
        if (!data.vertices || !blend_attribute(data, "position", source.morph_positions, weights, false) ||
            !blend_attribute(data, "normal", source.morph_normals, weights, true) ||
            !tc_mesh_data_builder_commit(cache.output.handle, cache.output.version(), &data, nullptr)) {
            tc::Log::error("[MeshComponent] failed to deform mesh '%s'", source.header.uuid);
            return {};
        }
        cache.source = source.handle;
        cache.version = source.header.version;
        cache.weights.assign(weights.begin(), weights.end());
        return cache.output.read();
    }

    void MeshComponent::on_added() {
        CxxComponent::on_added();
        _publish_mesh_changed();
    }

    tc_value MeshComponent::serialize_data() const {
        tc_value data = CxxComponent::serialize_data();
        if (_mesh_generated && data.type == TC_VALUE_DICT) {
            tc_value_dict_set(&data, "mesh", TcMesh().serialize_to_value());
        }
        return data;
    }

    void MeshComponent::deserialize_data(const tc_value* data, tc_scene_handle scene) {
        if (!data || data->type != TC_VALUE_DICT) {
            CxxComponent::deserialize_data(data, scene);
            return;
        }

        tc_value* generated_value = tc_value_dict_get(const_cast<tc_value*>(data), "mesh_generated");
        const bool generated = generated_value && generated_value->type == TC_VALUE_BOOL && generated_value->data.b;
        if (!generated) {
            CxxComponent::deserialize_data(data, scene);
            return;
        }

        // Generated geometry is reconstructed by its provider component. Filter
        // the transient handle before generic inspect deserialization so field
        // registration order cannot accidentally resolve it as an asset.
        _mesh_generated = true;
        tc_value filtered = tc_value_copy(data);
        tc_value_dict_set(&filtered, "mesh", TcMesh().serialize_to_value());
        CxxComponent::deserialize_data(&filtered, scene);
        tc_value_free(&filtered);
    }

    void MeshComponent::set_mesh(const TcMesh& value) {
        _set_mesh(value, false);
    }

    void MeshComponent::set_generated_mesh(const TcMesh& value) {
        _set_mesh(value, true);
    }

    void MeshComponent::_set_mesh(const TcMesh& value, bool generated) {
        if (!tc_mesh_handle_eq(mesh.handle, value.handle))
            _morph_cache.reset();
        mesh = value;
        _mesh_generated = generated;
        notify_mesh_changed();
    }

    void MeshComponent::_set_mesh_generated_from_serialization(bool generated) {
        _mesh_generated = generated;
    }

    void MeshComponent::notify_mesh_changed() {
        ++_mesh_revision;
        _publish_mesh_changed();

        TcSceneRef owner_scene = entity().scene();
        if (owner_scene.valid()) {
            owner_scene.request_render();
        }
    }

    void MeshComponent::_publish_mesh_changed() {
        Entity owner = entity();
        if (!owner.valid()) {
            return;
        }

        TcSceneRef owner_scene = owner.scene();
        if (!owner_scene.valid()) {
            return;
        }

        MeshComponentChangedEvent payload{
            _c.owner,
            _mesh_revision,
        };
        tc_event event{
            TC_EVENT_MESH_COMPONENT_CHANGED,
            this,
            &payload,
            sizeof(payload),
            0,
        };
        tc_scene_publish_event(owner_scene._h, &event);
    }

    void MeshComponent::set_mesh_by_name(const std::string& name) {
        tc_mesh_handle h = tc_mesh_find_by_name(name.c_str());
        if (tc_mesh_handle_is_invalid(h)) {
            set_mesh(TcMesh());
            return;
        }
        set_mesh(TcMesh(h));
    }

    void MeshComponent::set_mesh_offset_enabled(bool value) {
        if (mesh_offset_enabled == value) {
            return;
        }
        mesh_offset_enabled = value;
        notify_mesh_changed();
    }

    void MeshComponent::set_mesh_offset_position(const tc_vec3& value) {
        mesh_offset_position = value;
        notify_mesh_changed();
    }

    void MeshComponent::set_mesh_offset_euler(const tc_vec3& value) {
        Quat rotation;
        if (!try_rotation_from_euler_degrees(value, rotation)) {
            tc::Log::error("MeshComponent::set_mesh_offset_euler: offset Euler angles must be finite");
            return;
        }
        mesh_offset_euler = value;
        notify_mesh_changed();
    }

    void MeshComponent::set_mesh_offset_scale(const tc_vec3& value) {
        mesh_offset_scale = value;
        notify_mesh_changed();
    }

    Mat44f MeshComponent::get_mesh_offset_matrix() const {
        if (!mesh_offset_enabled) {
            return Mat44f::identity();
        }

        Quat rotation;
        if (!try_rotation_from_euler_degrees(mesh_offset_euler, rotation)) {
            tc::Log::error("MeshComponent::get_mesh_offset_matrix: offset Euler angles must be finite");
            return non_finite_matrix();
        }

        Vec3 pos(mesh_offset_position.x, mesh_offset_position.y, mesh_offset_position.z);
        Vec3 scl(mesh_offset_scale.x, mesh_offset_scale.y, mesh_offset_scale.z);
        return Mat44f::compose(pos, rotation, scl);
    }

} // namespace termin
