#pragma once

#include <memory>
#include <string>

#include <termin/entity/component.hpp>
#include <termin/render/drawable.hpp>

namespace termin {

    class ENTITY_API TileMapRenderer2D : public Component, public Drawable {
        struct RenderCache;
        std::unique_ptr<RenderCache> cache_;
        std::string tilemap_uuid_;

    public:
        explicit TileMapRenderer2D(const char* type_name = "TileMapRenderer2D");
        ~TileMapRenderer2D() override;

        static void register_type();
        const std::string& tilemap_uuid() const { return tilemap_uuid_; }
        void set_tilemap_uuid(const std::string& uuid);

        tc_value serialize_data() const override;
        void deserialize_data(const tc_value* data, tc_scene_handle scene = TC_SCENE_HANDLE_INVALID) override;
        tc_phase_mask get_phase_mask() const override;
        bool collect_materials(const tc_render_item_collect_context& context, tc_material_sink& sink) override;
        bool collect_render_items(const tc_render_item_collect_context& context, tc_render_item_sink& sink) override;

        size_t last_rebuilt_chunk_count() const;
    };

} // namespace termin
