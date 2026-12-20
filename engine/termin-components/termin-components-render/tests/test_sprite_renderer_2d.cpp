#include "guard_main.h"
#include "sprite_test_types.hpp"

GUARD_TEST_MAIN();

#include <atomic>
#include <cmath>
#include <stdexcept>
#include <thread>

#include <termin/render/render_camera.hpp>
#include <termin/render/render_item_submission.hpp>
#include <termin/render/sprite_asset.hpp>
#include <termin/render/tile_map_asset.hpp>
#include <termin/render/tile_map_renderer_2d.hpp>
#include <termin/tc_scene.hpp>
#include <tgfx/tgfx_texture_handle.hpp>

extern "C" {
#include <tgfx/resources/tc_texture_registry.h>
}

TEST_CASE("2D asset providers coalesce UUID reads and unregister independently from live handles") {
    using termin::TcSpriteAsset;
    constexpr auto uuid = "sprite-source-ownership";
    std::atomic<int> calls{0};
    auto source = TcSpriteAsset::provide(uuid, "hero", [&](TcSpriteAsset& sprite) {
        ++calls;
        if (!sprite.update("atlas", {0, 0, 1, 1}, 1, 1, 0.5f, 0.5f, 1.0f, termin::SpriteSampling::Nearest))
            throw std::runtime_error("invalid sprite");
    });
    CHECK_EQ(calls.load(), 0);
    TcSpriteAsset first, second;
    std::thread worker([&] { first = TcSpriteAsset::from_uuid(uuid); });
    second = TcSpriteAsset::from_uuid(uuid);
    worker.join();
    REQUIRE(first.is_loaded());
    CHECK(first.get() == second.get());
    CHECK_EQ(calls.load(), 1);
    {
        int failures = 0;
        auto broken = TcSpriteAsset::provide(uuid, "broken", [&](TcSpriteAsset&) {
            ++failures;
            throw std::runtime_error("broken descriptor");
        });
        CHECK_FALSE(TcSpriteAsset::from_uuid(uuid).is_valid());
        CHECK_FALSE(TcSpriteAsset::from_uuid(uuid).is_valid());
        CHECK_EQ(failures, 1);
        CHECK(source->get().get() == first.get());
    }
    CHECK(TcSpriteAsset::from_uuid(uuid).get() == first.get());
    source.reset();
    CHECK_FALSE(TcSpriteAsset::from_uuid(uuid).is_valid());
    CHECK(first.is_loaded());
}

TEST_CASE("SpriteRenderer2D emits canonical XZ world quad and typed asset ref") {
    tc_texture_init();
    termin::TcSpriteAsset::clear_registry_for_tests();
    register_sprite_test_types();

    const uint8_t pixels[4 * 8 * 4] = {};
    termin::TcTexture texture = termin::TcTexture::from_data(termin::TcTextureCreateInfo{
        {pixels, sizeof(pixels), 8, 4, 4},
        {},
        "atlas",
        "",
        "sprite-renderer-test-texture",
    });
    REQUIRE(texture.is_valid());

    termin::TcSpriteAsset sprite = termin::TcSpriteAsset::declare("sprite-renderer-test-sprite", "hero");
    REQUIRE(sprite.update(texture.uuid(), {2, 1, 4, 2}, 8, 4, 0.25f, 0.5f, 2.0f, termin::SpriteSampling::Nearest));
    const uint32_t loaded_version = sprite.version();
    sprite.unload();
    CHECK_FALSE(sprite.is_loaded());
    CHECK_EQ(sprite.version(), loaded_version + 1);
    REQUIRE(sprite.update(texture.uuid(), {2, 1, 4, 2}, 8, 4, 0.25f, 0.5f, 2.0f, termin::SpriteSampling::Nearest));
    CHECK(sprite.is_loaded());

    termin::TcSceneRef scene = termin::TcSceneRef::create("sprite-renderer-test-scene");
    termin::Entity entity = scene.create_entity("hero");
    auto* renderer = new termin::SpriteRenderer2D();
    renderer->set_sprite_uuid(sprite.uuid());
    renderer->set_sorting_layer(3);
    renderer->set_order_in_layer(-2);
    entity.add_component(renderer);

    tc_render_item_collect_context context{};
    context.phase = TC_PHASE_NONE;
    size_t material_count = 0;
    tc_material_sink material_sink{};
    material_sink.emit = [](tc_material_handle, void* user_data) {
        ++*static_cast<size_t*>(user_data);
        return true;
    };
    material_sink.user_data = &material_count;
    REQUIRE(renderer->collect_materials(context, material_sink));
    CHECK_EQ(material_count, 0u);
    termin::RenderItemCollection collection;
    REQUIRE(termin::collect_drawable_render_items(renderer->tc_component_ptr(), context, collection));
    REQUIRE_EQ(collection.items.size(), 1u);
    const tc_render_item& item = collection.items.front();
    CHECK_EQ(item.kind, static_cast<uint32_t>(TC_RENDER_ITEM_KIND_WORLD_QUAD));
    CHECK(tc_material_handle_is_invalid(item.material));
    CHECK_EQ(item.material_phase_index, SIZE_MAX);
    CHECK_EQ(item.payload.world_quad.sorting_layer, 3);
    CHECK_EQ(item.payload.world_quad.order_in_layer, -2);
    CHECK_EQ(item.payload.world_quad.sampling, static_cast<uint32_t>(TC_WORLD_QUAD_SAMPLING_NEAREST));
    CHECK(std::abs(item.payload.world_quad.min_x - -0.5f) < 1.0e-6f);
    CHECK(std::abs(item.payload.world_quad.max_x - 1.5f) < 1.0e-6f);
    CHECK(std::abs(item.payload.world_quad.min_z - -0.5f) < 1.0e-6f);
    CHECK(std::abs(item.payload.world_quad.max_z - 0.5f) < 1.0e-6f);

    tc_value data = renderer->serialize_data();
    tc_value* serialized_sprite = tc_value_dict_get(&data, "sprite");
    REQUIRE(serialized_sprite != nullptr);
    REQUIRE(serialized_sprite->type == TC_VALUE_DICT);
    tc_value* kind = tc_value_dict_get(serialized_sprite, "kind");
    tc_value* uuid = tc_value_dict_get(serialized_sprite, "uuid");
    REQUIRE(kind && kind->type == TC_VALUE_STRING);
    REQUIRE(uuid && uuid->type == TC_VALUE_STRING);
    CHECK_EQ(std::string(kind->data.s), "sprite_asset");
    CHECK_EQ(std::string(uuid->data.s), "sprite-renderer-test-sprite");
    tc_value_free(&data);

    double ray_parameter = 0.0;
    termin::Ray3 ray;
    ray.origin = {0.0, -2.0, 0.0};
    ray.direction = {0.0, 2.0, 0.0};
    CHECK(renderer->ray_intersects(ray, &ray_parameter));
    CHECK(std::abs(ray_parameter - 1.0) < 1.0e-6);

    scene.destroy();
    texture = {};
    tc_texture_shutdown();
}

TEST_CASE("Sprite UUID fields round-trip through the inspector and typed scene data") {
    register_sprite_test_types();

    const auto check_field = [](auto& component, auto& restored, const char* field) {
        tc_value input = tc_value_string("inspector-asset-ref");
        REQUIRE(tc_inspect_set_checked(&component, component.type_name(), field, input, nullptr));
        tc_value_free(&input);
        tc_value saved = component.serialize_data();
        const auto* reference = tc_value_dict_get(&saved, field);
        REQUIRE(reference && reference->type == TC_VALUE_DICT);
        restored.deserialize_data(&saved);
        tc_value_free(&saved);
        tc_value actual = tc_inspect_get(&restored, restored.type_name(), field);
        REQUIRE(actual.type == TC_VALUE_STRING);
        CHECK_EQ(std::string(actual.data.s), "inspector-asset-ref");
        tc_value_free(&actual);
    };
    termin::SpriteRenderer2D renderer, restored_renderer;
    check_field(renderer, restored_renderer, "sprite");
    CHECK_EQ(restored_renderer.sprite_uuid, "inspector-asset-ref");
    tc_value channels = tc_value_list_new();
    for (double channel : {0.125, 0.25, 0.5, 0.75}) tc_value_list_push(&channels, tc_value_double(channel));
    REQUIRE(tc_inspect_set_checked(&renderer, renderer.type_name(), "tint", channels, nullptr));
    tc_value_free(&channels);
    tc_value saved = renderer.serialize_data();
    restored_renderer.deserialize_data(&saved);
    tc_value_free(&saved);
    CHECK_EQ(restored_renderer.tint.x, 0.125);
    CHECK_EQ(restored_renderer.tint.y, 0.25);
    CHECK_EQ(restored_renderer.tint.z, 0.5);
    CHECK_EQ(restored_renderer.tint.w, 0.75);

    termin::SpriteAnimator2D animator, restored_animator;
    check_field(animator, restored_animator, "clip");
    CHECK_EQ(restored_animator.clip_uuid(), "inspector-asset-ref");
}

namespace {
    constexpr const char* tile_set_json = R"({
        "format":"termin.tileset","version":1,"tiles":[
            {"id":"soil","sprite":{"type":"uuid","kind":"sprite_asset","uuid":"tile-test-sprite"},
             "collision":{"shape":"solid"},"metadata":{"footstep":"dirt"}},
            {"id":"stone","sprite":{"type":"uuid","kind":"sprite_asset","uuid":"tile-test-sprite"}}
        ]
    })";
    constexpr const char* tile_map_json = R"({
        "format":"termin.tilemap","version":1,
        "tileset":{"type":"uuid","kind":"tile_set_asset","uuid":"tile-test-set"},
        "cell_size":[2,1],"layers":[
            {"name":"Ground","sorting_layer":1,"order_in_layer":-1,"chunks":[]},
            {"name":"Details","sorting_layer":1,"order_in_layer":2,"chunks":[]}
        ]
    })";
}

TEST_CASE("Tile map round-trips signed cells, transforms, layers and tileset metadata") {
    auto set = termin::TcTileSetAsset::declare("tile-test-set", "Terrain");
    auto map = termin::TcTileMapAsset::declare("tile-map-roundtrip", "Field");
    REQUIRE(set.load_json(tile_set_json));
    REQUIRE(map.load_json(tile_map_json));
    REQUIRE(map.set_cell(0, {-17, -1}, {"soil", true, false, 3}));
    REQUIRE(map.set_cell(0, {-16, -1}, {"soil", true, false, 3}));
    REQUIRE(map.set_cell(1, {-16, -1}, {"soil"}));
    REQUIRE(map.fill(0, {-17, -1}, {"stone", false, true, 1}));
    REQUIRE_EQ(map.cell(0, {-16, -1})->tile, "stone");
    REQUIRE_EQ(map.cell(1, {-16, -1})->tile, "soil");

    auto restored = termin::TcTileMapAsset::declare("tile-map-roundtrip-copy", "Copy");
    auto restored_set = termin::TcTileSetAsset::declare("tile-test-set-copy", "Terrain Copy");
    REQUIRE(restored.load_json(map.to_json()));
    REQUIRE(restored_set.load_json(set.to_json()));
    const auto* cell = restored.cell(0, {-17, -1});
    REQUIRE(cell);
    CHECK_EQ(cell->tile, "stone");
    CHECK_FALSE(cell->flip_x);
    CHECK(cell->flip_y);
    CHECK_EQ(cell->rotation, 1);
    CHECK_EQ(restored.get()->layers[1].order_in_layer, 2);
    CHECK_EQ(restored.get()->tileset_uuid, "tile-test-set");
    const auto& soil = restored_set.get()->tiles.at("soil");
    CHECK_EQ(soil.sprite_uuid, "tile-test-sprite");
    CHECK_EQ(soil.collision["shape"].as_string(), "solid");
    CHECK_EQ(soil.metadata["footstep"].as_string(), "dirt");
    CHECK_FALSE(restored.load_json("{}"));
    CHECK_EQ(restored.cell(0, {-17, -1})->tile, "stone");

    REQUIRE(map.fill(0, {32, 0}, {"soil"}));
    CHECK(map.cell(0, {47, 15}));
    CHECK_FALSE(map.cell(0, {48, 15}));
    CHECK_FALSE(map.cell(0, {31, 0}));
}

TEST_CASE("Tile map culls distant chunks and rebuilds only the edited visible chunk") {
    tc_texture_init();
    register_sprite_test_types();
    termin::TileMapRenderer2D::register_type();
    const uint8_t pixels[4 * 8 * 4] = {};
    termin::TcTexture texture = termin::TcTexture::from_data(termin::TcTextureCreateInfo{
        {pixels, sizeof(pixels), 8, 4, 4}, {}, "atlas", "", "tile-test-texture",
    });
    auto sprite = termin::TcSpriteAsset::declare("tile-test-sprite", "Tile");
    REQUIRE(sprite.update(texture.uuid(), {2, 1, 4, 2}, 8, 4, 0.5f, 0.5f, 2, termin::SpriteSampling::Nearest));
    auto set = termin::TcTileSetAsset::declare("tile-test-set", "Terrain");
    auto map = termin::TcTileMapAsset::declare("tile-map-render", "Field");
    REQUIRE(set.load_json(tile_set_json));
    REQUIRE(map.load_json(tile_map_json));
    REQUIRE(map.set_cell(0, {0, 0}, {"soil", true, false, 1}));
    REQUIRE(map.set_cell(0, {16, 0}, {"soil"}));
    REQUIRE(map.set_cell(0, {256, 0}, {"soil"}));
    REQUIRE(map.set_cell(1, {0, 0}, {"stone"}));

    auto scene = termin::TcSceneRef::create("tile-map-render-test");
    auto entity = scene.create_entity("map");
    auto* renderer = new termin::TileMapRenderer2D();
    renderer->set_tilemap_uuid(map.get()->uuid);
    entity.add_component(renderer);

    termin::RenderCamera camera;
    camera.view = termin::Mat44::look_at({0, -4, 0}, {0, 0, 0});
    camera.projection = termin::Mat44::orthographic(-40, 40, -3, 3, 0.1, 10.0);
    tc_render_item_collect_context context{};
    context.camera = &camera;
    termin::RenderItemCollection collection;
    auto collect = [&] {
        collection.clear();
        REQUIRE(termin::collect_drawable_render_items(renderer->tc_component_ptr(), context, collection));
    };
    collect();
    REQUIRE_EQ(collection.items.size(), 3u);
    CHECK_EQ(renderer->last_rebuilt_chunk_count(), 3u);
    const auto& tile = collection.items.front();
    CHECK_EQ(tile.payload.world_quad.order_in_layer, -1);
    CHECK_EQ(collection.items.back().payload.world_quad.order_in_layer, 2);
    CHECK_EQ(tile.payload.world_quad.u0, 0.75f);
    CHECK_EQ(tile.payload.world_quad.u1, 0.25f);
    const auto model = termin::Mat44f::from_column_major_f32(tile.model_matrix);
    const auto rotated = model.transform_point(termin::Vec3f{0.5f, 0, 0});
    CHECK_EQ(rotated.x, 1.0f);
    CHECK_EQ(rotated.z, 0.0f);

    REQUIRE(map.set_cell(0, {1, 0}, {"stone"}));
    collect();
    CHECK_EQ(collection.items.size(), 4u);
    CHECK_EQ(renderer->last_rebuilt_chunk_count(), 1u);
    REQUIRE(map.set_cell(0, {16, 0}, {}));
    collect();
    CHECK_EQ(collection.items.size(), 3u);
    CHECK_EQ(renderer->last_rebuilt_chunk_count(), 0u);
    REQUIRE(map.set_cell(0, {16, 0}, {"stone"}));
    collect();
    CHECK_EQ(collection.items.size(), 4u);
    CHECK_EQ(renderer->last_rebuilt_chunk_count(), 1u);
    camera.view = termin::Mat44::look_at({512, -4, 0}, {512, 0, 0});
    collect();
    CHECK_EQ(collection.items.size(), 1u);
    CHECK_EQ(renderer->last_rebuilt_chunk_count(), 1u);

    tc_value serialized = renderer->serialize_data();
    termin::TileMapRenderer2D restored;
    restored.deserialize_data(&serialized);
    tc_value_free(&serialized);
    CHECK_EQ(restored.tilemap_uuid(), "tile-map-render");
    scene.destroy();
    texture = {};
    tc_texture_shutdown();
}
