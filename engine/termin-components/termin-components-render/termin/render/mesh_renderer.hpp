#pragma once

#include <memory>
#include <string>
#include <vector>

#include <components/mesh_component.hpp>
#include <tc_value.h>
#include <termin/entity/component.hpp>
#include <termin/entity/component_registry.hpp>
#include <termin/geom/mat44.hpp>
#include <termin/render/drawable.hpp>
#include <termin/render/render_context.hpp>
#include <tgfx/tgfx_material_handle.hpp>
#include <tgfx/tgfx_mesh_handle.hpp>

namespace termin {

    class ENTITY_API MeshRenderer : public Component, public Drawable {
    public:
        TcMaterial material;
        // Inspect and resource discovery see the durable sources. Rendering
        // and scripting resolve each local copy through material_for_slot.
        std::vector<TcMaterial> materials;
        bool cast_shadow = true;
        bool contact_shadows = true;
        float contact_shadow_radius = 0.0f; // Zero: derive from feet, no implicit contact for ordinary meshes.
        bool static_batching = false;
        bool visible_in_camera = true;
        bool bake_static = false;
        // Relative to the scene density. Zero keeps this mesh in the ray
        // tracer but leaves it on the ordinary probe receiver path.
        float lightmap_scale = 1.0f;
        bool _override_material = false;
        TcMaterial _overridden_material;
        tc_value _pending_override_data = {TC_VALUE_NIL, {}};

    private:
        MeshComponent* _mesh_component = nullptr;
        struct SlotOverride;
        std::vector<std::unique_ptr<SlotOverride>> _slot_overrides;

        void bind_mesh_component();
        TcMeshRead current_mesh_read() const;
        enum class MaterialAccess { Frame, Synchronous };
        tc_material_handle active_material_handle(MaterialAccess access) const;
        const TcMaterial& material_for_slot(size_t slot, MaterialAccess access) const;
        tc_material_handle material_handle_for_slot(size_t slot, MaterialAccess access) const;
        tc_phase_mask phase_mask_for_geometry(const tc_mesh* mesh, const tc_material* selected) const;
        tc_mesh_handle current_mesh_handle() const;
        void ensure_override_material_ready(MaterialAccess access);
        static void ensure_instance(const TcMaterial& source, TcMaterial& instance, tc_value& pending,
                                    MaterialAccess access, const char* name);
        bool allows_phase(tc_phase_mask phase) const {
            return phase == TC_PHASE_SHADOW ? cast_shadow : visible_in_camera;
        }
        template <typename Visit>
        bool visit_material_phases(const tc_render_item_collect_context& context, Visit&& visit);

    protected:
        virtual void populate_mesh_render_item(tc_render_item& item);
        // Called once, immediately before the first item of each collection.
        // Empty collections and material enumeration do not prepare draw payloads.
        virtual void prepare_mesh_render_items();

    public:
        explicit MeshRenderer(const char* type_name = "MeshRenderer");
        virtual ~MeshRenderer();

        static void register_type();

        TcMesh& get_mesh();
        const TcMesh& get_mesh() const;
        MeshComponent* mesh_component() const {
            return _mesh_component;
        }

        TcMaterial get_material() const;
        TcMaterial get_base_material() const {
            return material;
        }
        TcMaterial& get_material_ref() {
            return material;
        }
        const TcMaterial& get_material_ref() const {
            return material;
        }
        size_t material_slot_count() const {
            return materials.size();
        }
        TcMaterial get_material_for_slot(size_t slot) const;
        std::vector<TcMaterial> get_material_slots() const;
        TcMaterial get_material_for_submesh(size_t submesh_index) const;
        void set_material_slot(size_t slot, const TcMaterial& mat);
        TcMaterial create_material_slot_instance(size_t slot, const TcMaterial& source, const std::string& name);
        tc_value serialize_material_slots() const;
        void deserialize_material_slots(const tc_value* value);
        void set_material(const TcMaterial& mat);
        void set_material_by_name(const std::string& name);
        bool override_material() const {
            return _override_material;
        }
        void set_override_material(bool value);

        TcMaterial get_overridden_material() const;

        tc_phase_mask get_phase_mask() const override;
        void on_added() override;
        void start() override;
        void on_editor_start() override;
        void on_scene_active() override;
        void deserialize_data(const tc_value* data, tc_scene_handle scene = TC_SCENE_HANDLE_INVALID) override;
        Mat44f get_model_matrix(const Entity& entity) const override;
        bool collect_materials(const tc_render_item_collect_context& context, tc_material_sink& sink) override;
        void collect_contact_shadows(ContactShadowCollector& contacts) const override;
        bool collect_render_items(const tc_render_item_collect_context& context, tc_render_item_sink& sink) override;
        tc_value get_override_data() const;
        void set_override_data(const tc_value* val);
        void try_create_override_material();
    };

} // namespace termin
