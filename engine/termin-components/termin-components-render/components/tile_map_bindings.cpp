#include "tile_map_bindings.hpp"

#include <nanobind/stl/string.h>
#include <nanobind/stl/vector.h>

#include <set>

#include <tcbase/trent/json.h>
#include <termin/bindings/entity_helpers.hpp>
#include <termin/render/tile_map_asset.hpp>
#include <termin/render/tile_map_renderer_2d.hpp>

namespace nb = nanobind;

namespace termin {
    namespace {
        template <class Handle>
        nb::class_<Handle> bind_tile_asset(nb::module_& module, const char* name) {
            return nb::class_<Handle>(module, name)
                .def(nb::init<>())
                .def_static("declare", &Handle::declare, nb::arg("uuid"), nb::arg("name"), nb::arg("source_path") = "")
                .def_static("from_uuid", &Handle::from_uuid, nb::arg("uuid"))
                .def("load_json", &Handle::load_json, nb::arg("text"))
                .def("to_json", &Handle::to_json)
                .def("unload", &Handle::unload)
                .def_prop_ro("is_valid", &Handle::is_valid)
                .def_prop_ro("is_loaded", &Handle::is_loaded)
                .def_prop_ro("uuid", [](const Handle& self) { return self.get() ? self.get()->uuid : std::string{}; })
                .def_prop_ro("name", [](const Handle& self) { return self.get() ? self.get()->name : std::string{}; })
                .def_prop_ro("source_path",
                             [](const Handle& self) { return self.get() ? self.get()->source_path : std::string{}; });
        }
    }

    void bind_tile_map(nb::module_& module) {
        bind_tile_asset<TcTileSetAsset>(module, "TcTileSetAsset")
            .def_prop_ro("tile_ids", [](const TcTileSetAsset& self) {
                std::vector<std::string> ids;
                if (self.is_loaded()) {
                    for (const auto& [id, _] : self.get()->tiles) ids.push_back(id);
                }
                return ids;
            });
        bind_tile_asset<TcTileMapAsset>(module, "TcTileMapAsset")
            .def_prop_ro("tileset_uuid", [](const TcTileMapAsset& self) {
                return self.is_loaded() ? self.get()->tileset_uuid : std::string{};
            })
            .def_prop_ro("cell_size", [](const TcTileMapAsset& self) {
                const auto size = self.is_loaded() ? self.get()->cell_size : Vec2{1, 1};
                return nb::make_tuple(size.x, size.y);
            })
            .def_prop_ro("layer_names", [](const TcTileMapAsset& self) {
                std::vector<std::string> names;
                if (self.is_loaded()) {
                    for (const auto& layer : self.get()->layers) names.push_back(layer.name);
                }
                return names;
            })
            .def("layer_info", [](const TcTileMapAsset& self, size_t index) -> nb::object {
                if (!self.is_loaded() || index >= self.get()->layers.size()) return nb::none();
                const auto& layer = self.get()->layers[index];
                nb::dict result;
                result["name"] = layer.name;
                result["sorting_layer"] = layer.sorting_layer;
                result["order_in_layer"] = layer.order_in_layer;
                result["visible"] = layer.visible;
                return result;
            }, nb::arg("layer"))
            .def("add_layer", &TcTileMapAsset::add_layer,
                 nb::arg("name"), nb::arg("sorting_layer") = 0, nb::arg("order_in_layer") = 0)
            .def("set_layer", &TcTileMapAsset::set_layer,
                 nb::arg("layer"), nb::arg("name"), nb::arg("sorting_layer"),
                 nb::arg("order_in_layer"), nb::arg("visible"))
            .def("cell", [](const TcTileMapAsset& self, size_t layer, int x, int y) -> nb::object {
                const auto* cell = self.cell(layer, {x, y});
                if (!cell) return nb::none();
                nb::dict result;
                result["tile"] = cell->tile;
                result["flip_x"] = cell->flip_x;
                result["flip_y"] = cell->flip_y;
                result["rotation"] = cell->rotation;
                return result;
            }, nb::arg("layer"), nb::arg("x"), nb::arg("y"))
            .def("set_cell", [](TcTileMapAsset& self, size_t layer, int x, int y,
                                const std::string& tile, bool flip_x, bool flip_y, int rotation) {
                return self.set_cell(layer, {x, y}, {tile, flip_x, flip_y, rotation});
            }, nb::arg("layer"), nb::arg("x"), nb::arg("y"), nb::arg("tile"),
               nb::arg("flip_x") = false, nb::arg("flip_y") = false, nb::arg("rotation") = 0)
            .def("fill", [](TcTileMapAsset& self, size_t layer, int x, int y,
                            const std::string& tile, bool flip_x, bool flip_y, int rotation) {
                return self.fill(layer, {x, y}, {tile, flip_x, flip_y, rotation});
            }, nb::arg("layer"), nb::arg("x"), nb::arg("y"), nb::arg("tile"),
               nb::arg("flip_x") = false, nb::arg("flip_y") = false, nb::arg("rotation") = 0);

        nb::class_<TileMapRenderer2D, Component>(module, "TileMapRenderer2D")
            .def("__init__", [](nb::handle self) { cxx_component_init<TileMapRenderer2D>(self); })
            .def_prop_rw("tilemap_uuid", &TileMapRenderer2D::tilemap_uuid, &TileMapRenderer2D::set_tilemap_uuid)
            .def_prop_ro("is_drawable", [](TileMapRenderer2D&) { return true; })
            .def_prop_ro("phase_mask", &TileMapRenderer2D::get_phase_mask);

        module.def("parse_tile_set_json", [](const std::string& text) {
            const auto set = parse_tile_set(nos::json::parse(text));
            nb::dict sprites;
            for (const auto& [tile, definition] : set.tiles) sprites[nb::str(tile.c_str())] = definition.sprite_uuid;
            return sprites;
        });
        module.def("parse_tile_map_json", [](const std::string& text) {
            const auto map = parse_tile_map(nos::json::parse(text));
            std::set<std::string> used;
            for (const auto& layer : map.layers) {
                for (const auto& [chunk_position, chunk] : layer.chunks) {
                    for (const auto& [cell_position, cell] : chunk.cells) used.insert(cell.tile);
                }
            }
            return nb::make_tuple(map.tileset_uuid, std::vector<std::string>(used.begin(), used.end()));
        });
    }
}
