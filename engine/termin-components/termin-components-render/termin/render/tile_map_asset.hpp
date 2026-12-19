#pragma once

#include <compare>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <tcbase/trent/trent.h>
#include <termin/export.hpp>
#include <termin/render/asset_2d_source.hpp>
#include <termin/geom/vec2.hpp>

namespace termin {

    struct CellCoord {
        int32_t x = 0;
        int32_t y = 0;
        auto operator<=>(const CellCoord&) const = default;
    };

    struct TileDefinition {
        std::string sprite_uuid;
        nos::trent collision;
        nos::trent metadata;
    };

    struct TileSetAsset {
        std::string uuid;
        std::string name;
        std::string source_path;
        std::map<std::string, TileDefinition> tiles;
        uint64_t version = 0;
        bool loaded = false;
    };

    struct TileCell {
        std::string tile;
        bool flip_x = false;
        bool flip_y = false;
        int rotation = 0; // Quarter turns about local +Y.
        bool operator==(const TileCell&) const = default;
    };

    struct TileMapChunk {
        std::map<CellCoord, TileCell> cells; // Chunk-local coordinates.
        uint64_t revision = 0;
    };

    struct TileMapLayer {
        std::string name;
        int sorting_layer = 0;
        int order_in_layer = 0;
        bool visible = true;
        std::map<CellCoord, TileMapChunk> chunks;
    };

    struct TileMapAsset {
        static constexpr int chunk_size = 16;
        std::string uuid;
        std::string name;
        std::string source_path;
        std::string tileset_uuid;
        Vec2 cell_size{1, 1};
        std::vector<TileMapLayer> layers;
        uint64_t generation = 0; // Changes when the entire descriptor is replaced.
        uint64_t revision = 0;   // Unique stamp for each edited chunk.
        bool loaded = false;
    };

    ENTITY_API TileSetAsset parse_tile_set(const nos::trent& descriptor);
    ENTITY_API TileMapAsset parse_tile_map(const nos::trent& descriptor);

    class ENTITY_API TcTileSetAsset {
        friend class detail::Asset2dRegistry<TileSetAsset, TcTileSetAsset>;
        std::shared_ptr<TileSetAsset> asset_;
        explicit TcTileSetAsset(std::shared_ptr<TileSetAsset> asset) : asset_(std::move(asset)) {}

    public:
        TcTileSetAsset() = default;
        static TcTileSetAsset declare(const std::string& uuid, const std::string& name, const std::string& source_path = {});
        static TcTileSetAsset from_uuid(const std::string& uuid);
        static std::shared_ptr<Asset2dSource<TcTileSetAsset>> provide(
            const std::string& uuid, const std::string& name, std::function<void(TcTileSetAsset&)> initialize);
        void update(TileSetAsset parsed);
        const TileSetAsset* get() const { return asset_.get(); }
        bool is_valid() const { return bool(asset_); }
        bool is_loaded() const { return asset_ && asset_->loaded; }
        bool load_json(const std::string& text);
        std::string to_json() const;
        void unload();
    };

    class ENTITY_API TcTileMapAsset {
        friend class detail::Asset2dRegistry<TileMapAsset, TcTileMapAsset>;
        std::shared_ptr<TileMapAsset> asset_;
        explicit TcTileMapAsset(std::shared_ptr<TileMapAsset> asset) : asset_(std::move(asset)) {}
        bool can_edit(size_t layer, const TileCell& value) const;

    public:
        TcTileMapAsset() = default;
        static TcTileMapAsset declare(const std::string& uuid, const std::string& name, const std::string& source_path = {});
        static TcTileMapAsset from_uuid(const std::string& uuid);
        static std::shared_ptr<Asset2dSource<TcTileMapAsset>> provide(
            const std::string& uuid, const std::string& name, std::function<void(TcTileMapAsset&)> initialize);
        void update(TileMapAsset parsed);
        const TileMapAsset* get() const { return asset_.get(); }
        bool is_valid() const { return bool(asset_); }
        bool is_loaded() const { return asset_ && asset_->loaded; }
        bool load_json(const std::string& text);
        std::string to_json() const;
        void unload();

        const TileCell* cell(size_t layer, CellCoord coord) const;
        bool set_cell(size_t layer, CellCoord coord, const TileCell& value);
        bool fill(size_t layer, CellCoord coord, const TileCell& value);
        int add_layer(const std::string& name, int sorting_layer = 0, int order_in_layer = 0);
        bool set_layer(size_t layer, const std::string& name, int sorting_layer, int order_in_layer, bool visible);
    };

} // namespace termin
