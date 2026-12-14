#include <termin/render/tile_map_renderer_2d.hpp>

#include <array>
#include <cstring>
#include <map>
#include <vector>

#include <tc_inspect_cpp.hpp>
#include <tcbase/tc_log.hpp>
#include <termin/entity/component_registry.hpp>
#include <termin/render/render_camera.hpp>
#include <termin/render/sprite_asset.hpp>
#include <termin/render/tile_map_asset.hpp>
#include <termin/render/world2d_quad_geometry.hpp>
#include <termin/tc_scene.hpp>
#include <tgfx/tgfx_texture_handle.hpp>

#include "sprite_reference_kind.hpp"

namespace termin {
    namespace {
        struct TileVisual {
            TcSpriteAsset sprite;
            TcTexture texture;
            uint32_t version = 0;
            bool failed = false;

            bool refresh(const std::string& sprite_uuid) {
                if (!sprite.is_valid()) sprite = TcSpriteAsset::from_uuid(sprite_uuid);
                const auto old_handle = texture.handle;
                const auto old_version = version;
                version = sprite.version();
                if (!sprite.is_loaded()) {
                    texture = {};
                } else if (old_version != version || !texture.is_valid()) {
                    texture = TcTexture::from_uuid(sprite.get()->texture_uuid);
                }
                if (!texture.is_valid()) {
                    if (!failed)
                        tc::Log::error("[TileMapRenderer2D] sprite '%s' or its texture is unavailable", sprite_uuid.c_str());
                    failed = true;
                } else {
                    failed = false;
                }
                return old_version != version || !tc_texture_handle_eq(old_handle, texture.handle);
            }
        };

        struct CachedTile {
            Mat44f model;
            tc_render_item_world_quad_payload quad;
        };

        struct CachedChunk {
            uint64_t revision = UINT64_MAX;
            std::vector<CachedTile> tiles;
        };

        Mat44f tile_transform(Vec2 size, double x, double y, int quarter_turns) {
            // Rotate the unit quad before scaling so a non-square cell stays
            // inside its footprint when rotated.
            static constexpr std::array<float, 4> cosine{1, 0, -1, 0};
            static constexpr std::array<float, 4> sine{0, 1, 0, -1};
            const float c = cosine[quarter_turns];
            const float s = sine[quarter_turns];
            Mat44f model = Mat44f::translation(
                static_cast<float>((x + 0.5) * size.x), 0.0f, static_cast<float>((y + 0.5) * size.y));
            model(0, 0) = c * static_cast<float>(size.x);
            model(0, 2) = -s * static_cast<float>(size.y);
            model(2, 0) = s * static_cast<float>(size.x);
            model(2, 2) = c * static_cast<float>(size.y);
            return model;
        }

        World2DQuadRect chunk_bounds(CellCoord chunk, Vec2 size) {
            const double x = static_cast<double>(chunk.x) * TileMapAsset::chunk_size;
            const double y = static_cast<double>(chunk.y) * TileMapAsset::chunk_size;
            return {x * size.x, y * size.y,
                    (x + TileMapAsset::chunk_size) * size.x, (y + TileMapAsset::chunk_size) * size.y};
        }

        void build_chunk(CachedChunk& cached,
                         const TileMapAsset& map,
                         CellCoord chunk_position,
                         const TileMapChunk& chunk,
                         const std::map<std::string, TileVisual>& visuals) {
            cached.tiles.clear();
            cached.tiles.reserve(chunk.cells.size());
            const double x = static_cast<double>(chunk_position.x) * TileMapAsset::chunk_size;
            const double y = static_cast<double>(chunk_position.y) * TileMapAsset::chunk_size;
            for (const auto& [cell, tile] : chunk.cells) {
                const auto found = visuals.find(tile.tile);
                if (found == visuals.end()) {
                    tc::Log::error("[TileMapRenderer2D] map '%s' uses unknown tile '%s'",
                                   map.uuid.c_str(), tile.tile.c_str());
                    continue;
                }
                const auto& visual = found->second;
                if (!visual.texture.is_valid()) continue;

                const auto& sprite = *visual.sprite.get();
                tc_render_item_world_quad_payload quad{};
                // Cached tiles outlive a frame. Only the sink retains pixels.
                quad.texture_handle = visual.texture.handle;
                quad.min_x = quad.min_z = -0.5f;
                quad.max_x = quad.max_z = 0.5f;
                quad.u0 = static_cast<float>(sprite.region.x) / sprite.source_width;
                quad.v0 = static_cast<float>(sprite.region.y) / sprite.source_height;
                quad.u1 = static_cast<float>(sprite.region.x + sprite.region.width) / sprite.source_width;
                quad.v1 = static_cast<float>(sprite.region.y + sprite.region.height) / sprite.source_height;
                if (tile.flip_x) std::swap(quad.u0, quad.u1);
                if (tile.flip_y) std::swap(quad.v0, quad.v1);
                quad.tint = {1, 1, 1, 1};
                quad.sampling = sprite.sampling == SpriteSampling::Nearest
                    ? TC_WORLD_QUAD_SAMPLING_NEAREST : TC_WORLD_QUAD_SAMPLING_LINEAR;
                cached.tiles.push_back({tile_transform(map.cell_size, x + cell.x, y + cell.y, tile.rotation), quad});
            }
            cached.revision = chunk.revision;
        }
    } // namespace

    struct TileMapRenderer2D::RenderCache {
        uint64_t map_generation = UINT64_MAX;
        uint64_t map_revision = UINT64_MAX;
        uint64_t tileset_version = UINT64_MAX;
        std::vector<std::map<CellCoord, CachedChunk>> layers;
        std::map<std::string, TileVisual> visuals;
        size_t rebuilt_chunks = 0;
        bool missing_asset_reported = false;

        void sync(const TileMapAsset& map, const TileSetAsset& set) {
            bool invalidate_chunks = map_generation != map.generation;
            if (invalidate_chunks || tileset_version != set.version) {
                visuals.clear();
                for (const auto& [id, _] : set.tiles) visuals.try_emplace(id);
                tileset_version = set.version;
                invalidate_chunks = true;
            }
            for (const auto& [id, tile] : set.tiles) {
                if (visuals.at(id).refresh(tile.sprite_uuid)) invalidate_chunks = true;
            }
            if (invalidate_chunks) layers.clear();
            layers.resize(map.layers.size());
            if (!invalidate_chunks && map_revision != map.revision) {
                for (size_t layer = 0; layer < layers.size(); ++layer) {
                    const auto& chunks = map.layers[layer].chunks;
                    std::erase_if(layers[layer], [&](const auto& cached) { return !chunks.contains(cached.first); });
                }
            }
            map_generation = map.generation;
            map_revision = map.revision;
        }
    };

    TileMapRenderer2D::TileMapRenderer2D(const char* type_name)
        : Component(type_name), cache_(std::make_unique<RenderCache>()) {
        install_drawable_vtable(&_c);
    }

    TileMapRenderer2D::~TileMapRenderer2D() = default;

    void TileMapRenderer2D::register_type() {
        register_sprite_reference_kind("tile_map_asset");
        auto descriptor = ComponentTypeDescriptorBuilder::native<TileMapRenderer2D>(
            "TileMapRenderer2D", "termin-components-render", "Component");
        descriptor.category("Rendering/2D");
        descriptor.inspect().add_with_callbacks<TileMapRenderer2D, std::string>(
            "TileMapRenderer2D", "tilemap", "Tile Map", "tile_map_asset",
            [](TileMapRenderer2D* self) -> std::string& { return self->tilemap_uuid_; },
            [](TileMapRenderer2D* self, const std::string& uuid) { self->set_tilemap_uuid(uuid); });
        (void)descriptor.commit();
    }

    void TileMapRenderer2D::set_tilemap_uuid(const std::string& uuid) {
        if (uuid == tilemap_uuid_) return;
        tilemap_uuid_ = uuid;
        *cache_ = RenderCache{};
        const auto scene = entity().scene();
        if (scene.valid()) tc_scene_request_render(scene.handle());
    }

    tc_value TileMapRenderer2D::serialize_data() const {
        tc_value data = Component::serialize_data();
        if (data.type == TC_VALUE_DICT && !tilemap_uuid_.empty()) {
            tc_value ref = tc_value_dict_new();
            tc_value_dict_set(&ref, "type", tc_value_string("uuid"));
            tc_value_dict_set(&ref, "kind", tc_value_string("tile_map_asset"));
            tc_value_dict_set(&ref, "uuid", tc_value_string(tilemap_uuid_.c_str()));
            tc_value_dict_set(&data, "tilemap", ref);
        }
        return data;
    }

    void TileMapRenderer2D::deserialize_data(const tc_value* data, tc_scene_handle scene) {
        if (!data || data->type != TC_VALUE_DICT) {
            Component::deserialize_data(data, scene);
            return;
        }
        tc_value filtered = tc_value_copy(data);
        auto* ref = tc_value_dict_get(&filtered, "tilemap");
        if (ref && ref->type == TC_VALUE_DICT) {
            const auto* uuid = tc_value_dict_get(ref, "uuid");
            if (uuid && uuid->type == TC_VALUE_STRING && uuid->data.s) {
                tc_value_dict_set(&filtered, "tilemap", tc_value_string(uuid->data.s));
            } else {
                tc::Log::error("[TileMapRenderer2D] serialized tile map reference has no UUID");
                tc_value_dict_set(&filtered, "tilemap", tc_value_string(""));
            }
        }
        Component::deserialize_data(&filtered, scene);
        tc_value_free(&filtered);
    }

    tc_phase_mask TileMapRenderer2D::get_phase_mask() const {
        return tilemap_uuid_.empty() ? TC_PHASE_NONE : (TC_PHASE_TRANSPARENT | TC_PHASE_ID);
    }

    bool TileMapRenderer2D::collect_materials(const tc_render_item_collect_context&, tc_material_sink& sink) {
        if (!sink.emit) {
            tc::Log::error("[TileMapRenderer2D] material sink is null");
            return false;
        }
        return true;
    }

    bool TileMapRenderer2D::collect_render_items(const tc_render_item_collect_context& context,
                                                  tc_render_item_sink& sink) {
        cache_->rebuilt_chunks = 0;
        if (!sink.emit) {
            tc::Log::error("[TileMapRenderer2D] render item sink is null");
            return false;
        }
        if (tilemap_uuid_.empty() || (context.phase != TC_PHASE_NONE && context.phase != TC_PHASE_TRANSPARENT &&
                                      context.phase != TC_PHASE_ID))
            return true;

        const auto map = TcTileMapAsset::from_uuid(tilemap_uuid_);
        const auto set = map.is_loaded() ? TcTileSetAsset::from_uuid(map.get()->tileset_uuid) : TcTileSetAsset{};
        if (!map.is_loaded() || !set.is_loaded()) {
            if (!cache_->missing_asset_reported)
                tc::Log::error("[TileMapRenderer2D] tile map '%s' or its tileset is unavailable", tilemap_uuid_.c_str());
            cache_->missing_asset_reported = true;
            return true;
        }
        cache_->missing_asset_reported = false;
        cache_->sync(*map.get(), *set.get());

        const Entity owner = entity();
        const Mat44f model = get_model_matrix(owner);
        const auto* camera = static_cast<const RenderCamera*>(context.camera);
        const Mat44f clip = camera ? camera->projection.to_float() * camera->view.to_float() * model : Mat44f{};
        const uint64_t runtime_id = owner.runtime_id();
        const uint64_t tie_breaker = runtime_id != 0 ? runtime_id : owner.pick_id();
        for (size_t layer_index = 0; layer_index < map.get()->layers.size(); ++layer_index) {
            const auto& layer = map.get()->layers[layer_index];
            if (!layer.visible) continue;
            auto& cache_layer = cache_->layers[layer_index];
            for (const auto& [key, chunk] : layer.chunks) {
                if (camera && world2d_quad_outside_frustum(chunk_bounds(key, map.get()->cell_size), clip))
                    continue;
                auto& cached = cache_layer[key];
                if (cached.revision != chunk.revision) {
                    build_chunk(cached, *map.get(), key, chunk, cache_->visuals);
                    ++cache_->rebuilt_chunks;
                }
                for (const auto& tile : cached.tiles) {
                    tc_render_item item{};
                    item.kind = TC_RENDER_ITEM_KIND_WORLD_QUAD;
                    item.flags = TC_RENDER_ITEM_FLAG_HAS_MODEL_MATRIX;
                    item.material = tc_material_handle_invalid();
                    item.material_phase_index = SIZE_MAX;
                    const Mat44f tile_model = model * tile.model;
                    std::memcpy(item.model_matrix, tile_model.data, sizeof(item.model_matrix));
                    item.payload.world_quad = tile.quad;
                    item.payload.world_quad.sorting_layer = layer.sorting_layer;
                    item.payload.world_quad.order_in_layer = layer.order_in_layer;
                    item.payload.world_quad.spatial_depth = tile_model(3, 1);
                    item.payload.world_quad.stable_tie_breaker = tie_breaker;
                    if (!sink.emit(&item, sink.user_data)) return false;
                }
            }
        }
        return true;
    }

    size_t TileMapRenderer2D::last_rebuilt_chunk_count() const {
        return cache_->rebuilt_chunks;
    }
} // namespace termin
