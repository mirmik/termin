#include <termin/render/tile_map_asset.hpp>

#include <cmath>
#include <limits>
#include <mutex>
#include <set>
#include <stdexcept>

#include <tcbase/tc_log.h>
#include <tcbase/trent/json.h>

namespace termin {
    namespace {
        using Json = nos::trent;

        template <class Asset>
        struct AssetRegistry {
            std::mutex mutex;
            std::map<std::string, std::shared_ptr<Asset>> assets;

            std::shared_ptr<Asset> declare(const std::string& uuid,
                                           const std::string& name,
                                           const std::string& source_path) {
                if (uuid.empty()) {
                    tc_log_error("[Tile assets] cannot declare an asset with an empty UUID");
                    return {};
                }
                std::lock_guard lock(mutex);
                auto& asset = assets[uuid];
                if (!asset) {
                    asset = std::make_shared<Asset>();
                    asset->uuid = uuid;
                    asset->name = uuid;
                }
                if (!name.empty()) asset->name = name;
                if (!source_path.empty()) asset->source_path = source_path;
                return asset;
            }

            std::shared_ptr<Asset> find(const std::string& uuid) {
                std::lock_guard lock(mutex);
                const auto it = assets.find(uuid);
                return it == assets.end() ? nullptr : it->second;
            }
        };

        AssetRegistry<TileSetAsset> tilesets;
        AssetRegistry<TileMapAsset> tilemaps;

        void require(bool condition, const char* message) {
            if (!condition) throw std::invalid_argument(message);
        }

        const std::string& nonempty_string(const Json& value, const char* message) {
            require(value.is_string() && !value.as_string().empty(), message);
            return value.as_string();
        }

        int integer(const Json& value, int min, int max, const char* message) {
            require(value.is_numer(), message);
            const auto number = value.as_numer();
            require(number >= min && number <= max && std::trunc(number) == number, message);
            return static_cast<int>(number);
        }

        int optional_integer(const Json& object, const char* field) {
            return object.contains(field)
                ? integer(object[field], std::numeric_limits<int>::min(), std::numeric_limits<int>::max(), field)
                : 0;
        }

        bool optional_bool(const Json& object, const char* field, bool fallback = false) {
            if (!object.contains(field)) return fallback;
            require(object[field].is_bool(), field);
            return object[field].as_bool();
        }

        const std::string& reference(const Json& value, const char* kind) {
            require(value.is_dict() && value["type"].is_string() && value["type"].as_string() == "uuid" &&
                    value["kind"].is_string() && value["kind"].as_string() == kind, "invalid asset reference");
            return nonempty_string(value["uuid"], "asset reference has no UUID");
        }

        Json make_reference(const char* kind, const std::string& uuid) {
            Json ref(Json::type::dict);
            ref["type"] = "uuid";
            ref["kind"] = kind;
            ref["uuid"] = uuid;
            return ref;
        }

        Json make_descriptor(const char* format) {
            Json root(Json::type::dict);
            root["format"] = format;
            root["version"] = 1;
            return root;
        }

        void validate_descriptor(const Json& descriptor, const char* format) {
            require(descriptor.is_dict() && descriptor["format"].is_string() &&
                    descriptor["format"].as_string() == format, "unsupported format");
            integer(descriptor["version"], 1, 1, "unsupported format version");
        }

        constexpr int chunk_size = TileMapAsset::chunk_size;
        constexpr int min_cell = std::numeric_limits<int32_t>::min();
        constexpr int max_cell = std::numeric_limits<int32_t>::max();

        int chunk_axis(int coord) {
            const int quotient = coord / chunk_size;
            return coord % chunk_size < 0 ? quotient - 1 : quotient;
        }

        CellCoord chunk_coord(CellCoord coord) {
            return {chunk_axis(coord.x), chunk_axis(coord.y)};
        }

        CellCoord local_coord(CellCoord cell, CellCoord chunk) {
            return {cell.x - chunk.x * chunk_size, cell.y - chunk.y * chunk_size};
        }

        const TileCell* read_cell(const TileMapLayer& layer, CellCoord coord) {
            const auto chunk_key = chunk_coord(coord);
            const auto chunk = layer.chunks.find(chunk_key);
            if (chunk == layer.chunks.end()) return nullptr;
            const auto cell = chunk->second.cells.find(local_coord(coord, chunk_key));
            return cell == chunk->second.cells.end() ? nullptr : &cell->second;
        }

        bool cell_equals(const TileCell* cell, const TileCell& value) {
            return cell ? *cell == value : value.tile.empty();
        }

        bool write_cell(TileMapAsset& map, TileMapLayer& layer, CellCoord coord, const TileCell& value) {
            if (cell_equals(read_cell(layer, coord), value)) return false;
            const CellCoord chunk_key = chunk_coord(coord);
            const CellCoord local_key = local_coord(coord, chunk_key);
            auto& chunk = layer.chunks[chunk_key];
            if (value.tile.empty()) {
                chunk.cells.erase(local_key);
                if (chunk.cells.empty()) {
                    layer.chunks.erase(chunk_key);
                    ++map.revision;
                    return true;
                }
            } else {
                chunk.cells.insert_or_assign(local_key, value);
            }
            chunk.revision = ++map.revision;
            return true;
        }

        void write_coord(Json& record, CellCoord coord) {
            record["x"] = coord.x;
            record["y"] = coord.y;
        }

        CellCoord read_coord(const Json& record, int min, int max) {
            require(record.is_dict(), "tile coordinate must be an object");
            return {integer(record["x"], min, max, "tile coordinate x is invalid"),
                    integer(record["y"], min, max, "tile coordinate y is invalid")};
        }

        template <class Asset>
        void replace_descriptor(Asset& asset, Asset&& parsed) {
            parsed.uuid = asset.uuid;
            parsed.name = asset.name;
            parsed.source_path = asset.source_path;
            parsed.loaded = true;
            asset = std::move(parsed);
        }
    } // namespace

    TileSetAsset parse_tile_set(const Json& descriptor) {
        validate_descriptor(descriptor, "termin.tileset");
        require(descriptor["tiles"].is_list(), "tiles must be an array");
        TileSetAsset set;
        for (const auto& entry : descriptor["tiles"].as_list()) {
            require(entry.is_dict(), "tile must be an object");
            const auto& id = nonempty_string(entry["id"], "tile has no ID");
            TileDefinition tile;
            tile.sprite_uuid = reference(entry["sprite"], "sprite_asset");
            if (entry.contains("collision")) {
                require(entry["collision"].is_dict(), "tile collision must be an object");
                tile.collision = entry["collision"];
            }
            if (entry.contains("metadata")) {
                require(entry["metadata"].is_dict(), "tile metadata must be an object");
                tile.metadata = entry["metadata"];
            }
            require(set.tiles.emplace(id, std::move(tile)).second, "duplicate tile ID");
        }
        return set;
    }

    TileMapAsset parse_tile_map(const Json& descriptor) {
        validate_descriptor(descriptor, "termin.tilemap");
        TileMapAsset map;
        map.tileset_uuid = reference(descriptor["tileset"], "tile_set_asset");
        const auto& size = descriptor["cell_size"];
        require(size.is_list() && size.as_list().size() == 2, "cell_size must have two elements");
        const auto& dimensions = size.as_list();
        require(dimensions[0].is_numer() && dimensions[1].is_numer(), "cell dimensions must be numeric");
        map.cell_size = {static_cast<double>(dimensions[0].as_numer()), static_cast<double>(dimensions[1].as_numer())};
        require(std::isfinite(map.cell_size.x) && std::isfinite(map.cell_size.y) &&
                map.cell_size.x > 0 && map.cell_size.y > 0, "cell dimensions must be positive and finite");

        require(descriptor["layers"].is_list(), "layers must be an array");
        for (const auto& entry : descriptor["layers"].as_list()) {
            require(entry.is_dict(), "layer must be an object");
            TileMapLayer layer;
            layer.name = nonempty_string(entry["name"], "layer has no name");
            layer.sorting_layer = optional_integer(entry, "sorting_layer");
            layer.order_in_layer = optional_integer(entry, "order_in_layer");
            layer.visible = optional_bool(entry, "visible", true);
            require(entry["chunks"].is_list(), "chunks must be an array");
            for (const auto& chunk : entry["chunks"].as_list()) {
                const auto key = read_coord(chunk, min_cell / chunk_size, max_cell / chunk_size);
                require(chunk["cells"].is_list() && !chunk["cells"].as_list().empty(),
                        "chunk must contain at least one cell");
                TileMapChunk data;
                for (const auto& entry_cell : chunk["cells"].as_list()) {
                    const auto cell_key = read_coord(entry_cell, 0, chunk_size - 1);
                    TileCell value;
                    value.tile = nonempty_string(entry_cell["tile"], "cell has no tile ID");
                    value.flip_x = optional_bool(entry_cell, "flip_x");
                    value.flip_y = optional_bool(entry_cell, "flip_y");
                    if (entry_cell.contains("rotation"))
                        value.rotation = integer(entry_cell["rotation"], 0, 3, "rotation must be 0–3 quarter turns");
                    require(data.cells.emplace(cell_key, std::move(value)).second, "duplicate cell");
                }
                require(layer.chunks.emplace(key, std::move(data)).second, "duplicate chunk");
            }
            map.layers.push_back(std::move(layer));
        }
        return map;
    }

    TcTileSetAsset TcTileSetAsset::declare(const std::string& uuid, const std::string& name,
                                          const std::string& source_path) {
        return TcTileSetAsset(tilesets.declare(uuid, name, source_path));
    }

    TcTileSetAsset TcTileSetAsset::from_uuid(const std::string& uuid) {
        return TcTileSetAsset(tilesets.find(uuid));
    }

    bool TcTileSetAsset::load_json(const std::string& text) {
        try {
            require(is_valid(), "invalid asset handle");
            auto parsed = parse_tile_set(nos::json::parse(text));
            parsed.version = asset_->version + 1;
            replace_descriptor(*asset_, std::move(parsed));
            return true;
        } catch (const std::exception& e) {
            tc_log_error("[TileSetAsset] '%s': %s", asset_ ? asset_->uuid.c_str() : "", e.what());
            return false;
        }
    }

    std::string TcTileSetAsset::to_json() const {
        if (!is_loaded()) return {};
        Json descriptor = make_descriptor("termin.tileset");
        Json tiles(Json::type::list);
        for (const auto& [id, tile] : asset_->tiles) {
            Json entry(Json::type::dict);
            entry["id"] = id;
            entry["sprite"] = make_reference("sprite_asset", tile.sprite_uuid);
            entry["sprite"]["role"] = "sprite";
            if (!tile.collision.is_nil()) entry["collision"] = tile.collision;
            if (!tile.metadata.is_nil()) entry["metadata"] = tile.metadata;
            tiles.as_list().push_back(std::move(entry));
        }
        descriptor["tiles"] = std::move(tiles);
        return nos::json::dump(descriptor, 2);
    }

    void TcTileSetAsset::unload() {
        if (is_loaded()) {
            asset_->loaded = false;
            asset_->tiles.clear();
            ++asset_->version;
        }
    }

    TcTileMapAsset TcTileMapAsset::declare(const std::string& uuid, const std::string& name,
                                          const std::string& source_path) {
        return TcTileMapAsset(tilemaps.declare(uuid, name, source_path));
    }

    TcTileMapAsset TcTileMapAsset::from_uuid(const std::string& uuid) {
        return TcTileMapAsset(tilemaps.find(uuid));
    }

    bool TcTileMapAsset::load_json(const std::string& text) {
        try {
            require(is_valid(), "invalid asset handle");
            auto parsed = parse_tile_map(nos::json::parse(text));
            parsed.generation = asset_->generation + 1;
            replace_descriptor(*asset_, std::move(parsed));
            return true;
        } catch (const std::exception& e) {
            tc_log_error("[TileMapAsset] '%s': %s", asset_ ? asset_->uuid.c_str() : "", e.what());
            return false;
        }
    }

    std::string TcTileMapAsset::to_json() const {
        if (!is_loaded()) return {};
        Json descriptor = make_descriptor("termin.tilemap");
        descriptor["tileset"] = make_reference("tile_set_asset", asset_->tileset_uuid);
        Json size(Json::type::list);
        size.as_list().emplace_back(asset_->cell_size.x);
        size.as_list().emplace_back(asset_->cell_size.y);
        descriptor["cell_size"] = std::move(size);
        Json layers(Json::type::list);
        for (const auto& layer : asset_->layers) {
            Json entry(Json::type::dict);
            entry["name"] = layer.name;
            entry["sorting_layer"] = layer.sorting_layer;
            entry["order_in_layer"] = layer.order_in_layer;
            entry["visible"] = layer.visible;
            Json chunks(Json::type::list);
            for (const auto& [key, chunk] : layer.chunks) {
                Json record(Json::type::dict);
                write_coord(record, key);
                Json cells(Json::type::list);
                for (const auto& [cell_key, tile] : chunk.cells) {
                    Json cell(Json::type::dict);
                    write_coord(cell, cell_key);
                    cell["tile"] = tile.tile;
                    cell["flip_x"] = tile.flip_x;
                    cell["flip_y"] = tile.flip_y;
                    cell["rotation"] = tile.rotation;
                    cells.as_list().push_back(std::move(cell));
                }
                record["cells"] = std::move(cells);
                chunks.as_list().push_back(std::move(record));
            }
            entry["chunks"] = std::move(chunks);
            layers.as_list().push_back(std::move(entry));
        }
        descriptor["layers"] = std::move(layers);
        return nos::json::dump(descriptor, 2);
    }

    void TcTileMapAsset::unload() {
        if (is_loaded()) {
            asset_->loaded = false;
            asset_->layers.clear();
            ++asset_->generation;
        }
    }

    const TileCell* TcTileMapAsset::cell(size_t layer, CellCoord coord) const {
        if (!is_loaded() || layer >= asset_->layers.size()) return nullptr;
        return read_cell(asset_->layers[layer], coord);
    }

    bool TcTileMapAsset::can_edit(size_t layer, const TileCell& value) const {
        if (!is_loaded() || layer >= asset_->layers.size() || value.rotation < 0 || value.rotation > 3) {
            tc_log_error("[TileMapAsset] invalid map, layer or cell rotation");
            return false;
        }
        if (!value.tile.empty()) {
            const auto set = TcTileSetAsset::from_uuid(asset_->tileset_uuid);
            if (!set.is_loaded() || !set.get()->tiles.contains(value.tile)) {
                tc_log_error("[TileMapAsset] '%s': tile '%s' is absent from tileset '%s'",
                             asset_->uuid.c_str(), value.tile.c_str(), asset_->tileset_uuid.c_str());
                return false;
            }
        }
        return true;
    }

    bool TcTileMapAsset::set_cell(size_t layer, CellCoord coord, const TileCell& value) {
        return can_edit(layer, value) && write_cell(*asset_, asset_->layers[layer], coord, value);
    }

    bool TcTileMapAsset::fill(size_t layer_index, CellCoord origin, const TileCell& value) {
        if (!can_edit(layer_index, value)) return false;
        auto& layer = asset_->layers[layer_index];
        const auto* previous = read_cell(layer, origin);
        if (cell_equals(previous, value)) return false;
        const TileCell target = previous ? *previous : TileCell{};
        const auto seed_chunk = chunk_coord(origin);
        const bool seed_allocated = layer.chunks.contains(seed_chunk);

        // A sparse map is unbounded. Empty-space fill covers allocated chunks,
        // or just the seed chunk when starting outside the allocated region.
        std::set<CellCoord> visited{origin};
        std::vector<CellCoord> frontier{origin};
        std::vector<CellCoord> changed;
        while (!frontier.empty()) {
            const auto coord = frontier.back();
            frontier.pop_back();
            if (!cell_equals(read_cell(layer, coord), target)) continue;
            const auto chunk = chunk_coord(coord);
            if (target.tile.empty() && (seed_allocated ? !layer.chunks.contains(chunk) : chunk != seed_chunk))
                continue;
            changed.push_back(coord);
            const auto visit = [&](CellCoord neighbour) {
                if (visited.insert(neighbour).second) frontier.push_back(neighbour);
            };
            if (coord.x > min_cell) visit({coord.x - 1, coord.y});
            if (coord.x < max_cell) visit({coord.x + 1, coord.y});
            if (coord.y > min_cell) visit({coord.x, coord.y - 1});
            if (coord.y < max_cell) visit({coord.x, coord.y + 1});
        }
        for (const auto coord : changed) write_cell(*asset_, layer, coord, value);
        return !changed.empty();
    }

    int TcTileMapAsset::add_layer(const std::string& name, int sorting_layer, int order_in_layer) {
        if (!is_loaded() || name.empty()) {
            tc_log_error("[TileMapAsset] cannot add an unnamed layer or edit an unloaded map");
            return -1;
        }
        asset_->layers.push_back({name, sorting_layer, order_in_layer, true, {}});
        return static_cast<int>(asset_->layers.size() - 1);
    }

    bool TcTileMapAsset::set_layer(size_t layer, const std::string& name, int sorting_layer, int order_in_layer,
                                   bool visible) {
        if (!is_loaded() || layer >= asset_->layers.size() || name.empty()) {
            tc_log_error("[TileMapAsset] invalid map, layer or layer name");
            return false;
        }
        auto& target = asset_->layers[layer];
        target.name = name;
        target.sorting_layer = sorting_layer;
        target.order_in_layer = order_in_layer;
        target.visible = visible;
        return true;
    }
} // namespace termin
