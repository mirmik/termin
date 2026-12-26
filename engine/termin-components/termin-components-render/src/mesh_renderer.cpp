#include <termin/render/mesh_renderer.hpp>
#include <termin/render/view_lighting.hpp>

#include <core/tc_scene_render_state.h>
#include <algorithm>
#include <limits>
#include <stdexcept>

#include <tc_inspect_cpp.hpp>
#include <tcbase/tc_log.hpp>

namespace termin {

    namespace {

        bool is_builtin_symbolic_texture(const char* uuid, const char* name) {
            const char* values[] = {
                "__white_1x1__",
                "__white_srgb_1x1__",
                "__normal_1x1__",
            };
            for (const char* value : values) {
                if ((uuid && std::strcmp(uuid, value) == 0) || (name && std::strcmp(name, value) == 0)) {
                    return true;
                }
            }
            return false;
        }

        tc_value make_mesh_renderer_inspector_layout_field(const char* path,
                                                           const char* widget = nullptr,
                                                           const char* visible_if = nullptr) {
            tc_value item = tc_value_dict_new();
            tc_value_dict_set(&item, "kind", tc_value_string("field"));
            tc_value_dict_set(&item, "path", tc_value_string(path));
            if (widget && widget[0]) {
                tc_value_dict_set(&item, "widget", tc_value_string(widget));
            }
            if (visible_if && visible_if[0]) {
                tc_value_dict_set(&item, "visible_if", tc_value_string(visible_if));
            }
            return item;
        }

        tc_value make_mesh_renderer_inspector_section(const char* label) {
            tc_value item = tc_value_dict_new();
            tc_value_dict_set(&item, "kind", tc_value_string("section"));
            tc_value_dict_set(&item, "label", tc_value_string(label));
            return item;
        }

        tc_value make_mesh_renderer_inspector_metadata() {
            tc_value inspector = tc_value_dict_new();

            tc_value fields = tc_value_dict_new();
            tc_value overridden = tc_value_dict_new();
            tc_value_dict_set(&overridden, "visible_if", tc_value_string("_override_material"));
            tc_value_dict_set(&overridden, "widget", tc_value_string("inline_material"));
            tc_value_dict_set(&fields, "_overridden_material", overridden);
            tc_value_dict_set(&inspector, "fields", fields);

            tc_value layout = tc_value_list_new();
            tc_value_list_push(&layout, make_mesh_renderer_inspector_layout_field("material"));
            tc_value_list_push(&layout, make_mesh_renderer_inspector_layout_field("visible_in_camera"));
            tc_value_list_push(&layout, make_mesh_renderer_inspector_layout_field("cast_shadow"));
            tc_value_list_push(&layout, make_mesh_renderer_inspector_layout_field("contact_shadows"));
            tc_value_list_push(&layout, make_mesh_renderer_inspector_layout_field("contact_shadow_radius"));
            tc_value_list_push(&layout, make_mesh_renderer_inspector_layout_field("bake_static"));
            tc_value_list_push(&layout, make_mesh_renderer_inspector_layout_field("lightmap_scale", nullptr, "bake_static"));
            tc_value_list_push(&layout, make_mesh_renderer_inspector_layout_field("static_batching"));
            tc_value_list_push(&layout, make_mesh_renderer_inspector_section("Material Override"));
            tc_value_list_push(&layout, make_mesh_renderer_inspector_layout_field("_override_material"));
            tc_value_list_push(&layout,
                               make_mesh_renderer_inspector_layout_field(
                                   "_overridden_material", "inline_material", "_override_material"));
            tc_value_dict_set(&inspector, "layout", layout);

            return inspector;
        }

        void register_mesh_renderer_inspect_fields(tc::InspectFacetBuilder& inspect) {
            if (!inspect.find_field("MeshRenderer", "material")) {
                tc::stage_inspect_field(
                    inspect, &MeshRenderer::material, "MeshRenderer", "material", "Material", "tc_material");
            }
            if (!inspect.find_field("MeshRenderer", "cast_shadow")) {
                tc::stage_inspect_field(
                    inspect, &MeshRenderer::cast_shadow, "MeshRenderer", "cast_shadow", "Cast Shadow", "bool");
            }
            if (!inspect.find_field("MeshRenderer", "contact_shadows")) {
                tc::stage_inspect_field(inspect, &MeshRenderer::contact_shadows,
                    "MeshRenderer", "contact_shadows", "Contact Shadows", "bool");
                tc::stage_inspect_field(inspect, &MeshRenderer::contact_shadow_radius,
                    "MeshRenderer", "contact_shadow_radius", "Contact Radius (m)", "float");
            }
            if (!inspect.find_field("MeshRenderer", "visible_in_camera")) {
                tc::stage_inspect_field(inspect, &MeshRenderer::visible_in_camera,
                    "MeshRenderer", "visible_in_camera", "Visible in Camera", "bool");
            }
            if (!inspect.find_field("MeshRenderer", "bake_static")) {
                tc::stage_inspect_field(inspect, &MeshRenderer::bake_static,
                    "MeshRenderer", "bake_static", "Bake Static Lighting", "bool");
            }
            if (!inspect.find_field("MeshRenderer", "lightmap_scale")) {
                tc::stage_inspect_field(inspect, &MeshRenderer::lightmap_scale,
                    "MeshRenderer", "lightmap_scale", "Lightmap Scale (0 = probes)", "float");
            }
            if (!inspect.find_field("MeshRenderer", "static_batching")) {
                tc::stage_inspect_field(inspect, &MeshRenderer::static_batching,
                    "MeshRenderer", "static_batching", "Static Batching", "bool");
            }
            if (!inspect.find_field("MeshRenderer", "_override_material")) {
                inspect.add_with_callbacks<MeshRenderer, bool>(
                    "MeshRenderer",
                    "_override_material",
                    "Override Material",
                    "bool",
                    [](MeshRenderer* self) -> bool& { return self->_override_material; },
                    [](MeshRenderer* self, const bool& value) {
                        if (self) {
                            self->set_override_material(value);
                        }
                    });
            }
            if (!inspect.find_field("MeshRenderer", "materials")) {
                inspect.add_serializable<MeshRenderer>(
                    "materials",
                    [](MeshRenderer* self) { return self->serialize_material_slots(); },
                    [](MeshRenderer* self, const tc_value* val) { self->deserialize_material_slots(val); },
                    "list[tc_material]", &MeshRenderer::materials);
            }
            if (!inspect.find_field("MeshRenderer", "_overridden_material")) {
                inspect.add_with_accessors<MeshRenderer, TcMaterial>(
                    "MeshRenderer",
                    "_overridden_material",
                    "Overridden Material",
                    "tc_material",
                    [](MeshRenderer* self) -> TcMaterial { return self ? self->_overridden_material : TcMaterial(); },
                    [](MeshRenderer* self, TcMaterial value) {
                        if (self) {
                            self->_overridden_material = value;
                        }
                    },
                    false,
                    true);
            }
            if (!inspect.find_field("MeshRenderer", "_overridden_material_data")) {
                inspect.add_serializable<MeshRenderer>(
                    "_overridden_material_data",
                    [](MeshRenderer* self) -> tc_value { return self ? self->get_override_data() : tc_value_nil(); },
                    [](MeshRenderer* self, const tc_value* val) {
                        if (self) {
                            self->set_override_data(val);
                        }
                    });
            }

            tc_value metadata = make_mesh_renderer_inspector_metadata();
            inspect.set_metadata_key("inspector", &metadata);
            tc_value_free(&metadata);
        }

    } // namespace

    struct MeshRenderer::SlotOverride {
        TcMaterial instance;
        tc_value pending = tc_value_nil();

        ~SlotOverride() { tc_value_free(&pending); }
    };

    static void apply_material_overrides(TcMaterial& instance, tc_value& pending);
    static tc_value serialize_material_overrides(const TcMaterial& material, const TcMaterial& instance,
                                                 const tc_value& pending);

    MeshRenderer::MeshRenderer(const char* type_name)
        : Component(type_name) {
        install_drawable_vtable(&_c);
        tc_drawable_set_lightmap_source(&_c, [](void* userdata) {
            auto* self = static_cast<MeshRenderer*>(static_cast<Drawable*>(userdata));
            // Resolve again at publication: the scene can change while the
            // worker holds its snapshots. Never retain a component in the plan.
            auto* geometry = self->bake_static && self->lightmap_scale > 0
                                 ? self->entity().get_component<MeshComponent>() : nullptr;
            return geometry ? geometry->mesh.handle : tc_mesh_handle_invalid();
        });
    }

    void MeshRenderer::register_type() {
        auto descriptor = ComponentTypeDescriptorBuilder::native<MeshRenderer>(
            "MeshRenderer", "termin-components-render", "Component");
        descriptor.category("Rendering").require("MeshComponent");
        register_mesh_renderer_inspect_fields(descriptor.inspect());
        (void)descriptor.commit();
    }

    MeshRenderer::~MeshRenderer() {
        tc_value_free(&_pending_override_data);
    }

    TcMesh& MeshRenderer::get_mesh() {
        bind_mesh_component();
        if (!_mesh_component) {
            tc::Log::error("[MeshRenderer] get_mesh() requires MeshComponent on the same entity");
            throw std::runtime_error("MeshRenderer no longer owns mesh; use MeshComponent");
        }
        return _mesh_component->mesh;
    }

    const TcMesh& MeshRenderer::get_mesh() const {
        const_cast<MeshRenderer*>(this)->bind_mesh_component();
        if (!_mesh_component) {
            tc::Log::error("[MeshRenderer] get_mesh() requires MeshComponent on the same entity");
            throw std::runtime_error("MeshRenderer no longer owns mesh; use MeshComponent");
        }
        return _mesh_component->mesh;
    }

    void MeshRenderer::bind_mesh_component() {
        if (_mesh_component) {
            return;
        }
        Entity owner = entity();
        if (!owner.valid()) {
            return;
        }
        _mesh_component = owner.get_component<MeshComponent>();
    }

    TcMeshRead MeshRenderer::current_mesh_read() const {
        return TcMeshRead::read_loaded(current_mesh_handle());
    }

    tc_mesh_handle MeshRenderer::current_mesh_handle() const {
        const_cast<MeshRenderer*>(this)->bind_mesh_component();
        if (_mesh_component) {
            return _mesh_component->mesh.handle;
        }
        return tc_mesh_handle_invalid();
    }

    TcMaterial MeshRenderer::get_material() const {
        return TcMaterial(active_material_handle(MaterialAccess::Synchronous));
    }

    tc_material_handle MeshRenderer::active_material_handle(MaterialAccess access) const {
        if (!_override_material)
            return material.handle;
        const_cast<MeshRenderer*>(this)->ensure_override_material_ready(access);
        // Never substitute the base material while its override is pending.
        return _overridden_material.handle;
    }

    TcMaterial MeshRenderer::get_material_for_slot(size_t slot) const {
        return TcMaterial(material_handle_for_slot(slot, MaterialAccess::Synchronous));
    }

    const TcMaterial& MeshRenderer::material_for_slot(size_t slot, MaterialAccess access) const {
        if (slot >= _slot_overrides.size() || !_slot_overrides[slot])
            return materials[slot];
        auto& local = *_slot_overrides[slot];
        if (!local.instance.is_valid()) {
            const auto* name = tc_value_dict_get(&local.pending, "name");
            ensure_instance(materials[slot], local.instance, local.pending, access,
                            name && name->type == TC_VALUE_STRING ? name->data.s : nullptr);
        }
        return local.instance;
    }

    std::vector<TcMaterial> MeshRenderer::get_material_slots() const {
        std::vector<TcMaterial> result;
        result.reserve(materials.size());
        for (size_t i = 0; i < materials.size(); ++i)
            result.push_back(material_for_slot(i, MaterialAccess::Synchronous));
        return result;
    }

    tc_material_handle MeshRenderer::material_handle_for_slot(size_t slot, MaterialAccess access) const {
        if (slot < materials.size() && materials[slot].is_valid()) {
            return material_for_slot(slot, access).handle;
        }
        if (slot == 0) {
            return active_material_handle(access);
        }

        tc::Log::warn("[MeshRenderer] Missing material slot %zu for renderer on entity '%s'; using renderer material",
                      slot,
                      entity().valid() && entity().name() ? entity().name() : "<no-entity>");
        return active_material_handle(access);
    }

    TcMaterial MeshRenderer::get_material_for_submesh(size_t submesh_index) const {
        auto mesh = current_mesh_read();
        if (!mesh) {
            return get_material();
        }
        const tc_submesh* submesh = tc_mesh_get_submesh(mesh.get(), submesh_index);
        if (!submesh) {
            tc::Log::warn("[MeshRenderer] Missing submesh %zu for mesh '%s'; using renderer material",
                          submesh_index,
                          mesh->header.name ? mesh->header.name : mesh->header.uuid);
            return get_material();
        }
        return get_material_for_slot(submesh->material_slot);
    }

    void MeshRenderer::set_material_slot(size_t slot, const TcMaterial& mat) {
        if (materials.size() <= slot) {
            materials.resize(slot + 1);
        }
        materials[slot] = mat;
        if (slot < _slot_overrides.size())
            _slot_overrides[slot].reset();
    }

    TcMaterial MeshRenderer::create_material_slot_instance(size_t slot, const TcMaterial& source,
                                                           const std::string& name) {
        auto local = std::make_unique<SlotOverride>();
        ensure_instance(source, local->instance, local->pending, MaterialAccess::Synchronous, name.c_str());
        if (!local->instance.is_valid()) {
            tc::Log::error("[MeshRenderer] Cannot create instance for material slot %zu", slot);
            return {};
        }
        set_material_slot(slot, source);
        if (_slot_overrides.size() <= slot)
            _slot_overrides.resize(slot + 1);
        _slot_overrides[slot] = std::move(local);
        return _slot_overrides[slot]->instance;
    }

    tc_value MeshRenderer::serialize_material_slots() const {
        tc_value result = tc_value_list_new();
        for (size_t i = 0; i < materials.size(); ++i) {
            tc_value ref = materials[i].serialize_to_value();
            if (i < _slot_overrides.size() && _slot_overrides[i]) {
                const auto& local = *_slot_overrides[i];
                auto data = serialize_material_overrides(materials[i], local.instance, local.pending);
                if (local.instance.is_valid())
                    tc_value_dict_set(&data, "name", tc_value_string(local.instance.name()));
                tc_value_dict_set(&ref, "instance", data);
            }
            tc_value_list_push(&result, ref);
        }
        return result;
    }

    void MeshRenderer::deserialize_material_slots(const tc_value* value) {
        materials.clear();
        _slot_overrides.clear();
        if (!value)
            return;
        if (value->type != TC_VALUE_LIST) {
            tc::Log::error("[MeshRenderer] 'materials' serialized field must be a list");
            return;
        }
        const size_t count = tc_value_list_size(value);
        materials.resize(count);
        for (size_t i = 0; i < count; ++i) {
            auto* ref = tc_value_list_get(const_cast<tc_value*>(value), i);
            materials[i].deserialize_from(ref);
            if (!ref || ref->type != TC_VALUE_DICT)
                continue;
            const auto* data = tc_value_dict_get(ref, "instance");
            if (!data)
                continue;
            if (data->type != TC_VALUE_DICT || !materials[i].is_valid()) {
                tc::Log::error("[MeshRenderer] Invalid material instance at slot %zu", i);
                continue;
            }
            // Preserve the payload even when saved before the first draw.
            _slot_overrides.resize(i + 1);
            _slot_overrides[i] = std::make_unique<SlotOverride>();
            _slot_overrides[i]->pending = tc_value_copy(data);
        }
    }

    void MeshRenderer::set_material(const TcMaterial& mat) {
        material = mat;
        _overridden_material = TcMaterial();
    }

    void MeshRenderer::set_material_by_name(const std::string& name) {
        tc_material_handle h = tc_material_find_by_name(name.c_str());
        set_material(TcMaterial(h));
    }

    void MeshRenderer::set_override_material(bool value) {
        if (value == _override_material) {
            return;
        }

        _override_material = value;
        _overridden_material = TcMaterial();
    }

    TcMaterial MeshRenderer::get_overridden_material() const {
        if (_override_material) {
            return get_material();
        }
        return TcMaterial();
    }

    void MeshRenderer::try_create_override_material() {
        ensure_override_material_ready(MaterialAccess::Synchronous);
    }

    void MeshRenderer::ensure_override_material_ready(MaterialAccess access) {
        ensure_instance(material, _overridden_material, _pending_override_data, access, nullptr);
    }

    void MeshRenderer::ensure_instance(const TcMaterial& material, TcMaterial& instance, tc_value& pending,
                                       MaterialAccess access, const char* name) {
        if (instance.is_valid() || !material.is_valid())
            return;
        const auto source = access == MaterialAccess::Frame ? material.read_for_frame() : material.read_loaded();
        if (!source)
            return;
        instance = TcMaterial::adopt(tc_material_copy_version(source.get(), nullptr));
        if (instance.is_valid()) {
            if (name)
                instance.set_name(name);
            else
                instance.set_name((std::string(source->header.name) + "_override").c_str());
            apply_material_overrides(instance, pending);
            if (pending.type != TC_VALUE_NIL)
                instance = {}; // Publication failed. Retry with all overrides on a later visit.
        }
    }

    static double tc_val_as_double(const tc_value* v) {
        if (!v)
            return 0.0;
        switch (v->type) {
        case TC_VALUE_INT:
            return static_cast<double>(v->data.i);
        case TC_VALUE_FLOAT:
            return static_cast<double>(v->data.f);
        case TC_VALUE_DOUBLE:
            return v->data.d;
        default:
            return 0.0;
        }
    }

    static bool tc_val_is_number(const tc_value* value) {
        return value &&
               (value->type == TC_VALUE_INT || value->type == TC_VALUE_FLOAT || value->type == TC_VALUE_DOUBLE);
    }

    static tc_value serialize_uniform_value(const tc_uniform_value& uniform) {
        switch (uniform.type) {
        case TC_UNIFORM_BOOL:
            return tc_value_bool(uniform.data.i != 0);
        case TC_UNIFORM_INT:
            return tc_value_int(uniform.data.i);
        case TC_UNIFORM_FLOAT:
            return tc_value_float(uniform.data.f);
        case TC_UNIFORM_VEC2: {
            tc_value v = tc_value_list_new();
            tc_value_list_push(&v, tc_value_float(uniform.data.v2[0]));
            tc_value_list_push(&v, tc_value_float(uniform.data.v2[1]));
            return v;
        }
        case TC_UNIFORM_VEC3: {
            tc_value v = tc_value_list_new();
            tc_value_list_push(&v, tc_value_float(uniform.data.v3[0]));
            tc_value_list_push(&v, tc_value_float(uniform.data.v3[1]));
            tc_value_list_push(&v, tc_value_float(uniform.data.v3[2]));
            return v;
        }
        case TC_UNIFORM_VEC4: {
            tc_value v = tc_value_list_new();
            tc_value_list_push(&v, tc_value_float(uniform.data.v4[0]));
            tc_value_list_push(&v, tc_value_float(uniform.data.v4[1]));
            tc_value_list_push(&v, tc_value_float(uniform.data.v4[2]));
            tc_value_list_push(&v, tc_value_float(uniform.data.v4[3]));
            return v;
        }
        case TC_UNIFORM_SRGB_COLOR:
        case TC_UNIFORM_LINEAR_COLOR: {
            tc_value v = tc_value_dict_new();
            tc_value_dict_set(
                &v, "kind", tc_value_string(uniform.type == TC_UNIFORM_SRGB_COLOR ? "SrgbColor" : "LinearColor"));
            tc_value components = tc_value_list_new();
            if (uniform.type == TC_UNIFORM_SRGB_COLOR) {
                const tc_srgb_color color = uniform.data.srgb_color;
                tc_value_list_push(&components, tc_value_float(color.r));
                tc_value_list_push(&components, tc_value_float(color.g));
                tc_value_list_push(&components, tc_value_float(color.b));
                tc_value_list_push(&components, tc_value_float(color.a));
            } else {
                const tc_linear_color color = uniform.data.linear_color;
                tc_value_list_push(&components, tc_value_float(color.r));
                tc_value_list_push(&components, tc_value_float(color.g));
                tc_value_list_push(&components, tc_value_float(color.b));
                tc_value_list_push(&components, tc_value_float(color.a));
            }
            tc_value_dict_set(&v, "value", components);
            return v;
        }
        default:
            return tc_value_nil();
        }
    }

    static void apply_material_overrides(TcMaterial& instance, tc_value& pending) {
        if (pending.type == TC_VALUE_NIL || !instance.is_valid())
            return;

        auto mat = instance.edit();
        if (!mat)
            return;

        // Use the same per-phase selections as .material. Selecting the mark
        // restores its registered mask, blend/depth state and priority together.
        if (auto* marks = tc_value_dict_get(&pending, "phase_marks")) {
            if (marks->type != TC_VALUE_LIST || tc_value_list_size(marks) > mat->phase_count) {
                tc_log_error("MeshRenderer: invalid phase_marks for material with %zu phases", mat->phase_count);
            } else {
                for (size_t i = 0; i < tc_value_list_size(marks); ++i) {
                    const auto* mark = tc_value_list_get(marks, i);
                    if (!mark || mark->type != TC_VALUE_STRING || !mark->data.s) {
                        tc_log_error("MeshRenderer: expected a string in phase_marks[%zu]", i);
                    } else if (mark->data.s[0] && !tc_material_phase_select_mark(&mat->phases[i], mark->data.s)) {
                        tc_log_error("MeshRenderer: rejected override phase_marks[%zu] = '%s'", i, mark->data.s);
                    }
                }
            }
        }

        if (auto* cull = tc_value_dict_get(&pending, "phase_cull")) {
            if (cull->type != TC_VALUE_LIST || tc_value_list_size(cull) > mat->phase_count) {
                tc_log_error("MeshRenderer: invalid phase_cull for material with %zu phases", mat->phase_count);
            } else {
                for (size_t i = 0; i < tc_value_list_size(cull); ++i) {
                    const auto* value = tc_value_list_get(cull, i);
                    if (value->type == TC_VALUE_BOOL)
                        tc_material_phase_set_cull(&mat->phases[i], value->data.b);
                    else if (value->type != TC_VALUE_NIL)
                        tc_log_error("MeshRenderer: expected a boolean or null in phase_cull[%zu]", i);
                }
            }
        }

        tc_value* phases_uniforms = tc_value_dict_get(&pending, "phases_uniforms");
        if (phases_uniforms && phases_uniforms->type == TC_VALUE_LIST) {
            size_t phase_count = std::min(tc_value_list_size(phases_uniforms), mat->phase_count);
            for (size_t i = 0; i < phase_count; ++i) {
                tc_value* phase_uniforms = tc_value_list_get(phases_uniforms, i);
                if (!phase_uniforms || phase_uniforms->type != TC_VALUE_DICT)
                    continue;

                tc_material_phase* phase = &mat->phases[i];
                size_t uniform_count = tc_value_dict_size(phase_uniforms);
                for (size_t j = 0; j < uniform_count; ++j) {
                    const char* key = nullptr;
                    tc_value* val = tc_value_dict_get_at(phase_uniforms, j, &key);
                    if (!key || !val)
                        continue;

                    tc_uniform_type schema_type = TC_UNIFORM_NONE;
                    for (uint32_t uniform_index = 0; uniform_index < phase->uniform_count; ++uniform_index) {
                        if (std::strcmp(phase->uniforms[uniform_index].name, key) == 0) {
                            schema_type = static_cast<tc_uniform_type>(phase->uniforms[uniform_index].type);
                            break;
                        }
                    }
                    if (val->type == TC_VALUE_DICT) {
                        tc_value* kind = tc_value_dict_get(val, "kind");
                        tc_value* payload = tc_value_dict_get(val, "value");
                        if (!kind || kind->type != TC_VALUE_STRING || !payload || payload->type != TC_VALUE_LIST) {
                            tc_log_error("MeshRenderer: invalid typed uniform override '%s'", key);
                            continue;
                        }
                        const char* kind_name = kind->data.s;
                        tc_uniform_type requested = std::strcmp(kind_name, "SrgbColor") == 0 ? TC_UNIFORM_SRGB_COLOR
                                                    : std::strcmp(kind_name, "LinearColor") == 0
                                                        ? TC_UNIFORM_LINEAR_COLOR
                                                    : std::strcmp(kind_name, "Vec4") == 0 ? TC_UNIFORM_VEC4
                                                                                          : TC_UNIFORM_NONE;
                        if (requested == TC_UNIFORM_NONE || schema_type != requested ||
                            tc_value_list_size(payload) != 4) {
                            tc_log_error("MeshRenderer: typed uniform override '%s' does not match material schema",
                                         key);
                            continue;
                        }
                        float values[4] = {};
                        bool valid_components = true;
                        for (size_t component = 0; component < 4; ++component) {
                            const tc_value* item = tc_value_list_get(payload, component);
                            if (!tc_val_is_number(item)) {
                                valid_components = false;
                                break;
                            }
                            values[component] = static_cast<float>(tc_val_as_double(item));
                        }
                        if (!valid_components || !tc_material_phase_set_uniform(phase, key, requested, values))
                            tc_log_error("MeshRenderer: failed to apply typed uniform override '%s'", key);
                        continue;
                    }

                    if (val->type == TC_VALUE_BOOL) {
                        if (schema_type != TC_UNIFORM_BOOL) {
                            tc_log_error("MeshRenderer: boolean override '%s' does not match material schema", key);
                            continue;
                        }
                        int v = val->data.b ? 1 : 0;
                        if (!tc_material_phase_set_uniform(phase, key, TC_UNIFORM_BOOL, &v))
                            tc_log_error("MeshRenderer: failed to apply boolean uniform override '%s'", key);
                    } else if (val->type == TC_VALUE_INT || val->type == TC_VALUE_FLOAT ||
                               val->type == TC_VALUE_DOUBLE) {
                        if (schema_type == TC_UNIFORM_INT && val->type == TC_VALUE_INT) {
                            int v = static_cast<int>(val->data.i);
                            if (!tc_material_phase_set_uniform(phase, key, TC_UNIFORM_INT, &v))
                                tc_log_error("MeshRenderer: failed to apply integer uniform override '%s'", key);
                        } else if (schema_type == TC_UNIFORM_FLOAT) {
                            float v = static_cast<float>(tc_val_as_double(val));
                            if (!tc_material_phase_set_uniform(phase, key, TC_UNIFORM_FLOAT, &v))
                                tc_log_error("MeshRenderer: failed to apply float uniform override '%s'", key);
                        } else {
                            tc_log_error("MeshRenderer: scalar override '%s' does not match material schema", key);
                        }
                    } else if (val->type == TC_VALUE_LIST) {
                        size_t lst_size = tc_value_list_size(val);
                        // Before color uniforms had semantic types, scene overrides persisted
                        // authored Color values as bare Vec4 arrays. The old editor color picker
                        // authored those components in sRGB. Use the current material schema to
                        // migrate that one unambiguous legacy representation; a bare array is not
                        // accepted for LinearColor because its encoding cannot be inferred.
                        const bool legacy_srgb_color = lst_size == 4 && schema_type == TC_UNIFORM_SRGB_COLOR;
                        const tc_uniform_type requested = legacy_srgb_color ? TC_UNIFORM_SRGB_COLOR
                                                          : lst_size == 2   ? TC_UNIFORM_VEC2
                                                          : lst_size == 3   ? TC_UNIFORM_VEC3
                                                          : lst_size == 4   ? TC_UNIFORM_VEC4
                                                                            : TC_UNIFORM_NONE;
                        if (requested == TC_UNIFORM_NONE || schema_type != requested) {
                            tc_log_error("MeshRenderer: vector override '%s' does not match material schema", key);
                            continue;
                        }
                        float values[4] = {};
                        bool valid_components = true;
                        for (size_t component = 0; component < lst_size; ++component) {
                            const tc_value* item = tc_value_list_get(val, component);
                            if (!tc_val_is_number(item)) {
                                valid_components = false;
                                break;
                            }
                            values[component] = static_cast<float>(tc_val_as_double(item));
                        }
                        if (!valid_components || !tc_material_phase_set_uniform(phase, key, requested, values))
                            tc_log_error("MeshRenderer: failed to apply vector uniform override '%s'", key);
                    } else {
                        tc_log_error("MeshRenderer: unsupported persisted uniform override '%s'", key);
                    }
                }
            }
        }

        tc_value* phases_textures = tc_value_dict_get(&pending, "phases_textures");
        if (phases_textures && phases_textures->type == TC_VALUE_LIST) {
            size_t phase_count = std::min(tc_value_list_size(phases_textures), mat->phase_count);
            for (size_t i = 0; i < phase_count; ++i) {
                tc_value* phase_textures = tc_value_list_get(phases_textures, i);
                if (!phase_textures || phase_textures->type != TC_VALUE_DICT)
                    continue;

                tc_material_phase* phase = &mat->phases[i];
                size_t tex_count = tc_value_dict_size(phase_textures);
                for (size_t j = 0; j < tex_count; ++j) {
                    const char* key = nullptr;
                    tc_value* val = tc_value_dict_get_at(phase_textures, j, &key);
                    if (!key || !val || val->type != TC_VALUE_DICT)
                        continue;

                    tc_value* uuid_val = tc_value_dict_get(val, "uuid");
                    if (uuid_val && uuid_val->type == TC_VALUE_STRING && uuid_val->data.s) {
                        std::string uuid = uuid_val->data.s;
                        tc_texture_handle tex_h = tc_texture_find(uuid.c_str());
                        tc_value* name_val = tc_value_dict_get(val, "name");
                        std::string name =
                            (name_val && name_val->type == TC_VALUE_STRING && name_val->data.s) ? name_val->data.s : "";
                        if (is_builtin_symbolic_texture(uuid.c_str(), name.c_str())) {
                            continue;
                        }
                        if (tc_texture_handle_is_invalid(tex_h) && !name.empty()) {
                            tex_h = tc_texture_find(name.c_str());
                        }
                        if (!tc_texture_handle_is_invalid(tex_h)) {
                            tc_material_phase_set_texture(phase, key, tex_h);
                        } else {
                            tc::Log::warn("[MeshRenderer] Texture not found: uuid=%s name=%s uniform=%s",
                                          uuid.c_str(),
                                          name.c_str(),
                                          key);
                        }
                    }
                }
            }
        }

        if (!mat.commit()) {
            tc::Log::error("[MeshRenderer] failed to publish material overrides");
            return;
        }
        tc_value_free(&pending);
        pending = tc_value_nil();
    }

    tc_phase_mask MeshRenderer::get_phase_mask() const {
        if (!visible_in_camera)
            return cast_shadow ? TC_PHASE_SHADOW : TC_PHASE_NONE;
        const auto mesh = TcMeshRead::for_frame(current_mesh_handle());
        const auto base = TcMaterialRead::read_for_frame(active_material_handle(MaterialAccess::Frame));
        tc_phase_mask mask = phase_mask_for_geometry(mesh.get(), base.get());
        for (size_t i = 0; i < materials.size(); ++i) {
            const auto selected = material_for_slot(i, MaterialAccess::Frame).read_for_frame();
            if (selected)
                mask |= phase_mask_for_geometry(nullptr, selected.get());
        }
        return mask;
    }

    tc_phase_mask MeshRenderer::phase_mask_for_geometry(const tc_mesh* mesh, const tc_material* selected) const {
        if (!visible_in_camera)
            return cast_shadow ? TC_PHASE_SHADOW : TC_PHASE_NONE;
        tc_phase_mask mask = TC_PHASE_NONE;
        if (selected) {
            for (size_t i = 0; i < selected->phase_count; ++i)
                mask |= selected->phases[i].phase;
        }
        if (mesh) {
            mask |= TC_PHASE_DEPTH | TC_PHASE_ID;
            if (tc_vertex_layout_find(&mesh->layout, "normal")) {
                mask |= TC_PHASE_NORMAL;
            }
        }
        if (cast_shadow) {
            mask |= TC_PHASE_SHADOW;
        } else {
            mask &= ~TC_PHASE_SHADOW;
        }
        return mask;
    }

    Mat44f MeshRenderer::get_model_matrix(const Entity& entity) const {
        Mat44f model = Drawable::get_model_matrix(entity);

        const_cast<MeshRenderer*>(this)->bind_mesh_component();
        if (_mesh_component) {
            return model * _mesh_component->get_mesh_offset_matrix();
        }

        return model;
    }

    void MeshRenderer::populate_mesh_render_item(tc_render_item& item) {
        // The CPU morph output has exact bounds but cannot use baked geometry,
        // static batches or cached shadows, even in the neutral pose.
        item.flags |= TC_RENDER_ITEM_FLAG_CONSERVATIVE_MESH_BOUNDS;
        if (item.payload.mesh.geometry && item.payload.mesh.geometry->morph_target_count)
            return;
        if (bake_static || static_batching)
            item.flags |= TC_RENDER_ITEM_FLAG_STATIC_SHADOW_CASTER;
        const bool opaque = item.material_phase && item.material_phase->phase == TC_PHASE_OPAQUE;
        if (bake_static && lightmap_scale > 0 && (opaque || static_batching)) {
            auto& payload = item.payload.mesh;
            size_t section = payload.submesh_index;
            const auto mapped = tc_scene_get_lightmap_mesh_for_geometry(
                entity().handle(), payload.geometry, &section);
            if (!tc_mesh_handle_is_invalid(mapped)) {
                if (opaque) {
                    payload.mesh_handle = mapped;
                    payload.geometry = nullptr;
                    payload.submesh_index = section;
                    item.flags |= TC_RENDER_ITEM_FLAG_LIGHTMAPPED;
                }
                // Depth and picking group adjacent phases by component and
                // geometry_id. Batching only the shadow phase would split them.
                return;
            }
        }
        if (static_batching) {
            item.flags |= TC_RENDER_ITEM_FLAG_STATIC_BATCH_ELIGIBLE;
        }
    }

    void MeshRenderer::collect_contact_shadows(ContactShadowCollector& contacts) const {
        if (!cast_shadow || !contact_shadows || !(contact_shadow_radius > 0)) return;
        const Vec3 origin = entity().transform().global_position();
        contacts.add(origin, origin, contact_shadow_radius);
    }

    void MeshRenderer::prepare_mesh_render_items() {}

    template <typename Visit>
    bool MeshRenderer::visit_material_phases(const tc_render_item_collect_context& context, Visit&& visit) {
        if ((!visible_in_camera && !cast_shadow) ||
            (context.phase != TC_PHASE_NONE && !allows_phase(context.phase))) {
            return true;
        }
        auto mesh = TcMeshRead::for_frame(current_mesh_handle());
        if (!mesh)
            return true; // Pending geometry is eligible on a subsequent frame.
        // Repeated slots, including distinct slots sharing one material, must
        // use the same publication even if a sink reloads it between emissions.
        // The usual single-material case needs no allocation.
        TcMaterialRead primary;
        std::vector<TcMaterialRead> others;
        auto select_material = [&](size_t slot) -> const tc_material* {
            const auto selected = material_handle_for_slot(slot, MaterialAccess::Frame);
            if (primary && tc_material_handle_eq(primary->self_handle, selected))
                return primary.get();
            for (const auto& read : others) {
                if (tc_material_handle_eq(read->self_handle, selected))
                    return read.get();
            }
            auto read = TcMaterialRead::read_for_frame(selected);
            if (!read)
                return nullptr;
            if (!primary) {
                primary = std::move(read);
                return primary.get();
            }
            others.push_back(std::move(read));
            return others.back().get();
        };
        const size_t submesh_count = mesh->submesh_count;
        for (size_t submesh_index = 0; submesh_index < submesh_count; ++submesh_index) {
            if (submesh_index > static_cast<size_t>(std::numeric_limits<int>::max())) {
                tc::Log::error("[MeshRenderer] mesh '%s' has too many submeshes for RenderItem geometry_id",
                               mesh->header.name ? mesh->header.name : mesh->header.uuid);
                return false;
            }
            const tc_submesh* submesh = tc_mesh_get_submesh(mesh.get(), submesh_index);
            if (!submesh) {
                tc::Log::error("[MeshRenderer] cannot collect materials: mesh '%s' has no submesh %zu (count=%zu)",
                               mesh->header.name ? mesh->header.name : mesh->header.uuid,
                               submesh_index,
                               mesh->submesh_count);
                continue;
            }
            if (submesh->index_count == 0) {
                continue;
            }
            const auto* mat = select_material(submesh->material_slot);
            if (!mat) {
                continue;
            }
            const tc_material_phase* phases[TC_MATERIAL_MAX_PHASES];
            const size_t count = context.phase == TC_PHASE_NONE
                ? std::min(mat->phase_count, static_cast<size_t>(TC_MATERIAL_MAX_PHASES))
                : tc_material_get_phases_for_phase(mat, context.phase, phases, TC_MATERIAL_MAX_PHASES);
            if (context.phase == TC_PHASE_NONE) {
                for (size_t i = 0; i < count; ++i) {
                    phases[i] = &mat->phases[i];
                }
            }
            // Phase-less geometry is a camera fallback in a full scene snapshot.
            // The shadow pass only consumes explicit shadow phases from that snapshot.
            if (count == 0 && allows_phase(context.phase) &&
                (context.flags & TC_RENDER_ITEM_COLLECT_FLAG_ALLOW_MISSING_MATERIAL_PHASE) != 0u) {
                if (!visit(*mesh, submesh_index, *mat, nullptr)) {
                    return false;
                }
            }
            for (size_t i = 0; i < count; ++i) {
                if (!allows_phase(phases[i]->phase)) {
                    continue;
                }
                if (!visit(*mesh, submesh_index, *mat, phases[i])) {
                    return false;
                }
            }
        }
        return true;
    }

    bool MeshRenderer::collect_materials(const tc_render_item_collect_context& context, tc_material_sink& sink) {
        if (!sink.emit) {
            tc::Log::error("[MeshRenderer] cannot emit materials: sink callback is null");
            return false;
        }
        return visit_material_phases(context, [&](const tc_mesh&, size_t, const tc_material& selected, const tc_material_phase*) {
            return sink.emit(selected.self_handle, sink.user_data);
        });
    }

    bool MeshRenderer::collect_render_items(const tc_render_item_collect_context& context, tc_render_item_sink& sink) {
        if (!sink.emit) {
            tc::Log::error("[MeshRenderer] cannot emit render items: sink callback is null");
            return false;
        }
        // Model and deformation payload preparation belongs exclusively to the full collector.
        Mat44f model;
        bool has_model = false;
        TcMeshRead morphed;
        return visit_material_phases(context, [&](const tc_mesh& mesh, size_t submesh_index,
                                                  const tc_material& selected,
                                                  const tc_material_phase* phase) {
            if (!has_model) {
                model = get_model_matrix(entity());
                if (mesh.morph_target_count || !_mesh_component->animated_morph_weights().empty() ||
                    !_mesh_component->morph_weights().empty()) {
                    morphed = _mesh_component->morphed_geometry(mesh);
                    if (!morphed)
                        return false;
                }
                prepare_mesh_render_items();
                has_model = true;
            }
            tc_render_item item{};
            item.kind = TC_RENDER_ITEM_KIND_MESH;
            item.flags = TC_RENDER_ITEM_FLAG_HAS_MODEL_MATRIX | TC_RENDER_ITEM_FLAG_HAS_COMPONENT_PHASES;
            item.geometry_id = static_cast<int>(submesh_index);
            item.material_phase = phase;
            item.material = selected.self_handle;
            item.material_phase_index = SIZE_MAX;
            if (phase) {
                item.flags |= TC_RENDER_ITEM_FLAG_HAS_MATERIAL_PHASE;
                item.material_phase_index = phase->owner_phase_index;
            }
            std::copy(model.data, model.data + 16, item.model_matrix);
            item.payload.mesh.mesh_handle = mesh.handle;
            item.payload.mesh.geometry = &mesh;
            item.payload.mesh.component_phases = phase_mask_for_geometry(&mesh, &selected);
            item.payload.mesh.submesh_index = submesh_index;
            populate_mesh_render_item(item);
            if (morphed) {
                item.payload.mesh.mesh_handle = morphed->handle;
                item.payload.mesh.geometry = morphed.get();
            }
            return sink.emit(&item, sink.user_data);
        });
    }

    void MeshRenderer::on_added() {
        Component::on_added();
        bind_mesh_component();
    }

    void MeshRenderer::start() {
        Component::start();
        bind_mesh_component();
    }

    void MeshRenderer::on_editor_start() {
        bind_mesh_component();
    }

    void MeshRenderer::on_scene_active() {
        bind_mesh_component();
    }

    void MeshRenderer::deserialize_data(const tc_value* data, tc_scene_handle scene) {
        Component::deserialize_data(data, scene);
        if (!data || data->type != TC_VALUE_DICT || !tc_value_dict_has(data, "materials")) {
            deserialize_material_slots(nullptr);
        }
        bind_mesh_component();
    }

    tc_value MeshRenderer::get_override_data() const {
        if (!_override_material && _pending_override_data.type == TC_VALUE_NIL)
            return tc_value_nil();
        return serialize_material_overrides(material, _overridden_material, _pending_override_data);
    }

    static tc_value serialize_material_overrides(const TcMaterial& material, const TcMaterial& instance,
                                                 const tc_value& pending) {
        if (pending.type != TC_VALUE_NIL)
            return tc_value_copy(&pending);
        const TcMaterial& source = instance.is_valid() ? instance : material;
        if (source.is_loaded()) {
            const auto mat = source.read();
            if (mat) {
                tc_value result = tc_value_dict_new();

                tc_value phases_uniforms = tc_value_list_new();
                tc_value phases_textures = tc_value_list_new();
                tc_value marks = tc_value_list_new();
                tc_value cull = tc_value_list_new();
                const auto base = material.read();
                bool changed_mark = false;
                bool changed_cull = false;

                for (size_t i = 0; i < mat->phase_count; ++i) {
                    const tc_material_phase& phase = mat->phases[i];
                    // Leave unchanged phases under control of the source asset.
                    const bool changed = !base || i >= base->phase_count ||
                                         std::strcmp(phase.phase_mark, base->phases[i].phase_mark) != 0;
                    tc_value_list_push(&marks, tc_value_string(changed ? phase.phase_mark : ""));
                    changed_mark |= changed;

                    // A mark can have its own culling default. Only persist
                    // overrides shared by all marks of the instance phase.
                    const bool enabled = phase.state.cull != 0;
                    const bool overridden = tc_material_phase_has_cull(&phase, enabled) &&
                        (!base || i >= base->phase_count || !tc_material_phase_has_cull(&base->phases[i], enabled));
                    tc_value_list_push(&cull, overridden ? tc_value_bool(enabled) : tc_value_nil());
                    changed_cull |= overridden;

                    tc_value phase_uniforms = tc_value_dict_new();
                    for (size_t j = 0; j < phase.uniform_count; ++j) {
                        const tc_uniform_value& uniform = phase.uniforms[j];
                        tc_value serialized = serialize_uniform_value(uniform);
                        if (serialized.type != TC_VALUE_NIL) {
                            tc_value_dict_set(&phase_uniforms, uniform.name, serialized);
                        }
                    }
                    tc_value_list_push(&phases_uniforms, phase_uniforms);

                    tc_value phase_textures = tc_value_dict_new();
                    for (size_t j = 0; j < phase.texture_count; ++j) {
                        const tc_material_texture& tex_binding = phase.textures[j];
                        if (tc_texture_handle_is_invalid(tex_binding.texture)) {
                            continue;
                        }

                        tc_texture_info tex{};
                        if (!tc_texture_get_info(tex_binding.texture, &tex))
                            continue;
                        if (is_builtin_symbolic_texture(tex.uuid, tex.name)) {
                            continue;
                        }

                        tc_value tex_value = tc_value_dict_new();
                        tc_value_dict_set(&tex_value, "type", tc_value_string("uuid"));
                        tc_value_dict_set(&tex_value, "kind", tc_value_string("texture"));
                        tc_value_dict_set(&tex_value, "uuid", tc_value_string(tex.uuid));
                        if (tex.name && tex.name[0]) {
                            tc_value_dict_set(&tex_value, "name", tc_value_string(tex.name));
                        }
                        tc_value_dict_set(&phase_textures, tex_binding.name, tex_value);
                    }
                    tc_value_list_push(&phases_textures, phase_textures);
                }

                tc_value_dict_set(&result, "phases_uniforms", phases_uniforms);
                tc_value_dict_set(&result, "phases_textures", phases_textures);
                if (changed_mark)
                    tc_value_dict_set(&result, "phase_marks", marks);
                else
                    tc_value_free(&marks);
                if (changed_cull)
                    tc_value_dict_set(&result, "phase_cull", cull);
                else
                    tc_value_free(&cull);
                return result;
            }
        }

        return tc_value_nil();
    }

    void MeshRenderer::set_override_data(const tc_value* val) {
        tc_value_free(&_pending_override_data);
        _pending_override_data = val ? tc_value_copy(val) : tc_value_nil();

        if (_override_material && _overridden_material.is_valid())
            apply_material_overrides(_overridden_material, _pending_override_data);
    }

} // namespace termin
