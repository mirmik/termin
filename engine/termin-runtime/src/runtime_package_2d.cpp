#include "runtime_package_2d.hpp"
#include "runtime_package_manifest.hpp"

#include <cmath>
#include <limits>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include <tcbase/trent/json.h>
#include <termin/render/sprite_animation_clip.hpp>
#include <termin/render/sprite_asset.hpp>
#include <termin/render/tile_map_asset.hpp>
#include <tgfx/tgfx_texture_handle.hpp>

namespace termin::runtime::detail {
    namespace {

        using Textures = std::unordered_set<std::string>;
        template <class Handle> using Sources = std::unordered_map<std::string, std::shared_ptr<Asset2dSource<Handle>>>;

        template <class Handle>
        Handle dependency(const Sources<Handle>& sources, const std::string& uuid, const char* kind) {
            const auto it = sources.find(uuid);
            if (it == sources.end()) {
                throw std::runtime_error(std::string("missing packaged ") + kind + " '" + uuid + "'");
            }
            return it->second->get();
        }

        int32_t pixel(const nos::trent& value, const char* field) {
            if (value.is_numer()) {
                const auto n = value.as_numer();
                if (n >= 0 && n <= std::numeric_limits<int32_t>::max() && std::trunc(n) == n) {
                    return static_cast<int32_t>(n);
                }
            }
            throw std::runtime_error(std::string("sprite_asset ") + field + " values must be nonnegative integers");
        }

        void prepare_sprite(TcSpriteAsset& sprite, const nos::trent& spec, const Textures& textures) {
            const auto* texture = dict_get(spec, "texture");
            std::string texture_uuid;
            if (texture) {
                texture_uuid = texture->is_string() ? texture->as_string() : string_field(*texture, "uuid");
            }
            const auto* region_value = dict_get(spec, "region");
            const auto* size_value = dict_get(spec, "source_size");
            if (texture_uuid.empty() || !region_value || !region_value->is_list() ||
                region_value->as_list().size() != 4 || !size_value || !size_value->is_list() ||
                size_value->as_list().size() != 2) {
                throw std::runtime_error("sprite_asset requires uuid, texture, region[4], and source_size[2]");
            }
            if (!textures.contains(texture_uuid) || !TcTexture::from_uuid(texture_uuid).is_valid()) {
                throw std::runtime_error("missing packaged texture '" + texture_uuid + "'");
            }
            const auto& region = region_value->as_list();
            const auto& size = size_value->as_list();
            float pivot_x = 0.5f;
            float pivot_y = 0.5f;
            const auto* pivot = dict_get(spec, "pivot");
            if (pivot && pivot->is_list() && pivot->as_list().size() == 2 && pivot->as_list()[0].is_numer() &&
                pivot->as_list()[1].is_numer()) {
                pivot_x = static_cast<float>(pivot->as_list()[0].as_numer());
                pivot_y = static_cast<float>(pivot->as_list()[1].as_numer());
            }
            const auto sampling = lowercase_copy(string_field(spec, "sampling", "linear"));
            if (sampling != "linear" && sampling != "nearest") {
                throw std::runtime_error("sprite_asset sampling must be 'linear' or 'nearest'");
            }
            sprite.get()->name = string_field(spec, "name", sprite.name());
            if (!sprite.update(texture_uuid,
                               {pixel(region[0], "region"),
                                pixel(region[1], "region"),
                                pixel(region[2], "region"),
                                pixel(region[3], "region")},
                               pixel(size[0], "source_size"),
                               pixel(size[1], "source_size"),
                               pivot_x,
                               pivot_y,
                               static_cast<float>(number_field(spec, "pixels_per_unit", 100.0)),
                               sampling == "nearest" ? SpriteSampling::Nearest : SpriteSampling::Linear)) {
                throw std::runtime_error("failed to initialize sprite_asset");
            }
        }

        void prepare_clip(TcSpriteAnimationClip& clip, const nos::trent& spec, const Sources<TcSpriteAsset>& sprites) {
            auto frames = parse_sprite_animation_clip(spec);
            for (const auto& frame : frames) {
                dependency(sprites, frame.sprite_uuid, "sprite");
            }
            if (!clip.update(std::move(frames))) {
                throw std::runtime_error("failed to initialize sprite_animation_clip");
            }
        }

        void prepare_tileset(TcTileSetAsset& asset, const nos::trent& spec, const Sources<TcSpriteAsset>& sprites) {
            auto set = parse_tile_set(spec);
            for (const auto& [id, tile] : set.tiles) {
                dependency(sprites, tile.sprite_uuid, "sprite");
            }
            asset.update(std::move(set));
        }

        void prepare_map(TcTileMapAsset& asset, const nos::trent& spec, const Sources<TcTileSetAsset>& tilesets) {
            auto map = parse_tile_map(spec);
            const auto set = dependency(tilesets, map.tileset_uuid, "tileset");
            const auto& tiles = set.get()->tiles;
            for (const auto& layer : map.layers) {
                for (const auto& [chunk_position, chunk] : layer.chunks) {
                    for (const auto& [cell_position, cell] : chunk.cells) {
                        if (!tiles.contains(cell.tile)) {
                            throw std::runtime_error("unknown tile '" + cell.tile + "' in tileset '" +
                                                     map.tileset_uuid + "'");
                        }
                    }
                }
            }
            asset.update(std::move(map));
        }

    } // namespace

    struct Package2dAssets::Catalog {
        std::shared_ptr<RuntimePackageReader> reader;
        // The manifest installs dependencies first. A loader retains only its
        // lower-level catalog, never its own registration or its parent package.
        std::shared_ptr<Textures> textures = std::make_shared<Textures>();
        std::shared_ptr<Sources<TcSpriteAsset>> sprites = std::make_shared<Sources<TcSpriteAsset>>();
        std::shared_ptr<Sources<TcTileSetAsset>> tilesets = std::make_shared<Sources<TcTileSetAsset>>();
        Sources<TcSpriteAnimationClip> clips;
        Sources<TcTileMapAsset> maps;

        explicit Catalog(std::shared_ptr<RuntimePackageReader> source)
            : reader(std::move(source)) {}

        void add(const nos::trent& entry, bool eager) {
            const auto type = string_field(entry, "type");
            const auto uuid = string_field(entry, "uuid");
            const auto path = string_field(entry, "path");
            const auto name = string_field(entry, "name", uuid);
            if (uuid.empty() || path.empty()) {
                throw std::runtime_error(type + " requires a manifest UUID and path");
            }
            auto bind = [&]<class Handle, class Dependencies>(
                            Sources<Handle>& sources,
                            std::shared_ptr<Dependencies> dependencies,
                            void (*prepare)(Handle&, const nos::trent&, const Dependencies&)) {
                if (sources.contains(uuid)) {
                    throw std::runtime_error("duplicate " + type + " '" + uuid + "'");
                }
                auto source =
                    Handle::provide(uuid, name, [reader = reader, dependencies, prepare, uuid, path](Handle& asset) {
                        const auto spec = nos::json::parse(read_text_file(*reader, path));
                        if (!spec.is_dict() || string_field(spec, "uuid", uuid) != uuid) {
                            throw std::runtime_error("invalid descriptor or mismatched UUID in " + path);
                        }
                        prepare(asset, spec, *dependencies);
                    });
                sources.emplace(uuid, source);
                if (eager) {
                    source->get();
                }
            };
            if (type == "sprite_asset") {
                bind(*sprites, textures, prepare_sprite);
            } else if (type == "sprite_animation_clip") {
                bind(clips, sprites, prepare_clip);
            } else if (type == "tile_set_asset") {
                bind(*tilesets, sprites, prepare_tileset);
            } else if (type == "tile_map_asset") {
                bind(maps, tilesets, prepare_map);
            } else {
                throw std::runtime_error("unknown 2D asset type '" + type + "'");
            }
        }
    };

    Package2dAssets::Package2dAssets(std::shared_ptr<RuntimePackageReader> reader)
        : catalog_(std::make_unique<Catalog>(std::move(reader))) {}
    Package2dAssets::~Package2dAssets() = default;

    void Package2dAssets::add_texture(const std::string& uuid) {
        catalog_->textures->insert(uuid);
    }

    void Package2dAssets::declare(const nos::trent& entry) {
        catalog_->add(entry, false);
    }

    void Package2dAssets::load(const nos::trent& entry) {
        catalog_->add(entry, true);
    }

} // namespace termin::runtime::detail
