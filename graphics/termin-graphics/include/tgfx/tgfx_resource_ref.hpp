#pragma once

#include <any>
#include <cstring>
#include <string_view>
#include <tgfx/resources/tc_graphics_resource.h>
#include <tgfx/tgfx_material_handle.hpp>
#include <tgfx/tgfx_mesh_handle.hpp>
#include <tgfx/tgfx_texture_handle.hpp>
#include <vector>

namespace termin {

    inline tc_graphics_resource resource_ref(const TcMesh& value) {
        return {TC_GRAPHICS_MESH, value.handle};
    }
    inline tc_graphics_resource resource_ref(const TcMaterial& value) {
        return {TC_GRAPHICS_MATERIAL, value.handle};
    }
    inline tc_graphics_resource resource_ref(const TcTexture& value) {
        return {TC_GRAPHICS_TEXTURE, value.handle};
    }

    inline tc_resource_load_result enqueue_resource(tc_graphics_resource ref, tc_resource_load_ticket** ticket) {
        switch (ref.kind) {
        case TC_GRAPHICS_MESH:
            return tc_mesh_enqueue_load(ref.handle, ticket);
        case TC_GRAPHICS_MATERIAL:
            return tc_material_enqueue_load(ref.handle, ticket);
        case TC_GRAPHICS_TEXTURE:
            return tc_texture_enqueue_load(ref.handle, ticket);
        }
        return TC_LOAD_FAILED;
    }

    // Error reporting must not load a record or resolve its UUID again.
    inline void resource_uuid(tc_graphics_resource ref, char (&uuid)[TC_UUID_SIZE]) {
        uuid[0] = '\0';
        switch (ref.kind) {
        case TC_GRAPHICS_MESH: {
            tc_mesh_info info{};
            if (tc_mesh_get_info(ref.handle, &info))
                std::memcpy(uuid, info.uuid, sizeof(uuid));
            break;
        }
        case TC_GRAPHICS_MATERIAL: {
            tc_material_info info{};
            if (tc_material_get_info(ref.handle, &info))
                std::memcpy(uuid, info.uuid, sizeof(uuid));
            break;
        }
        case TC_GRAPHICS_TEXTURE: {
            tc_texture_info info{};
            if (tc_texture_get_info(ref.handle, &info))
                std::memcpy(uuid, info.uuid, sizeof(uuid));
            break;
        }
        }
    }

    struct GraphicsResourceAdapter {
        tc_graphics_resource_kind kind;
        std::string_view field;
        std::string_view list;
        bool (*acquire)(tc_handle);
        bool (*release)(tc_handle);
        bool (*visit)(const std::any&, bool list, bool (*emit)(tc_graphics_resource, void*), void*);
    };

    template <class T>
    bool visit_graphics_refs(const std::any& value, bool list, bool (*emit)(tc_graphics_resource, void*), void* user) {
        if (!list)
            return emit(resource_ref(std::any_cast<const T&>(value)), user);
        for (const auto& item : std::any_cast<const std::vector<T>&>(value)) {
            if (!emit(resource_ref(item), user))
                return false;
        }
        return true;
    }

    inline const GraphicsResourceAdapter graphics_resource_adapters[] = {
        {TC_GRAPHICS_MESH, "tc_mesh", "list[tc_mesh]", tc_mesh_acquire, tc_mesh_release, visit_graphics_refs<TcMesh>},
        {TC_GRAPHICS_MATERIAL,
         "tc_material",
         "list[tc_material]",
         tc_material_acquire,
         tc_material_release,
         visit_graphics_refs<TcMaterial>},
        {TC_GRAPHICS_TEXTURE,
         "tc_texture",
         "list[tc_texture]",
         tc_texture_acquire,
         tc_texture_release_handle,
         visit_graphics_refs<TcTexture>},
    };

    inline const GraphicsResourceAdapter* graphics_resource_adapter(tc_graphics_resource_kind kind) {
        for (const auto& adapter : graphics_resource_adapters)
            if (adapter.kind == kind)
                return &adapter;
        return nullptr;
    }

    inline const GraphicsResourceAdapter* graphics_field_adapter(std::string_view kind) {
        for (const auto& adapter : graphics_resource_adapters)
            if (adapter.field == kind || adapter.list == kind)
                return &adapter;
        return nullptr;
    }

} // namespace termin
