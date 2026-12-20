#include "guard_main.h"
#include "runtime_package_fixture.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <termin/bootstrap/bootstrap.hpp>
#include <termin/image/image_decode.hpp>
#include <termin/render/sprite_animation_clip.hpp>
#include <termin/render/sprite_asset.hpp>
#include <termin/render/tile_map_asset.hpp>
#include <termin/runtime/runtime_package.hpp>
#include <tgfx/tgfx_material_handle.hpp>
#include <tgfx/tgfx_texture_handle.hpp>
#include <tgfx2/tc_shader_bridge.hpp>

using namespace runtime_package_fixture;

TEST_CASE("RuntimePackageLoader keeps a relocated metadata texture readable without a material") {
    const auto root = make_package_root();
    const auto package = root / "original";
    std::filesystem::create_directories(package / "textures");
    write_text(package / "manifest.json", with_entity_classification(R"({
        "version": 4,
        "world_controller": null,
        "entry_scene": "Main.scene",
        "scenes": [{"identity":"Main.scene","path":"scene.json"}],
        "resources": [{"type":"texture","uuid":"runtime-loader-test-texture","path":"preview.json"}]
    })"));
    write_text(package / "scene.json", R"({
        "uuid":"menu-scene", "entities":[], "metadata":{"missions":[
            {"preview":{"type":"uuid","kind":"texture","uuid":"runtime-loader-test-texture"}}
        ]}
    })");
    write_text(package / "preview.json", texture_spec());
    const std::array<std::uint8_t, 4> pixel{12, 34, 56, 255};
    write_binary(package / "textures/albedo.png", termin::image::encode_png_rgba8(pixel, 1, 1));
    const auto moved = root / "moved";
    std::filesystem::rename(package, moved);
    auto result = termin::runtime::load_runtime_package(moved.string());
    REQUIRE(result.ok);
    const auto texture = termin::TcTexture::from_uuid(kTextureUuid);
    REQUIRE(texture.is_valid());
    CHECK_EQ(std::filesystem::path(texture.source_path()), moved / "textures/albedo.png");
    const auto version = texture.read();
    REQUIRE(version);
    REQUIRE(version->data != nullptr);
    CHECK_EQ(static_cast<const std::uint8_t*>(version->data)[1], 34);
    result.destroy();
}

TEST_CASE("RuntimePackageLoader loads packaged textures before dependent materials") {
    const std::filesystem::path root = make_package_root();
    write_test_package_with_texture(root);

    termin::runtime::RuntimePackageLoadResult result = termin::runtime::load_runtime_package(root.string());
    REQUIRE(result.ok);
    REQUIRE(result.resources != nullptr);

    termin::TcTexture texture = termin::TcTexture::from_uuid(kTextureUuid);
    REQUIRE(texture.is_valid());
    CHECK_EQ(texture.width(), 2);
    CHECK_EQ(texture.height(), 1);
    CHECK_EQ(texture.channels(), 4);
    CHECK(texture.flip_x());
    CHECK_FALSE(texture.flip_y());
    CHECK(texture.transpose());
    CHECK(texture.encoding() == tgfx::TextureEncoding::SRGB);
    CHECK_EQ(std::string(texture.name()), std::string(kTextureName));
    CHECK_EQ(std::filesystem::path(texture.source_path()), root / "textures" / "albedo.png");

    auto version = texture.read();
    REQUIRE(version);
    const auto* pixels = static_cast<const std::uint8_t*>(version->data);
    REQUIRE(pixels != nullptr);
    CHECK_EQ(pixels[0], 0x10);
    CHECK_EQ(pixels[7], 0x80);

    termin::TcMaterial material = termin::TcMaterial::from_uuid(kMaterialUuid);
    REQUIRE(material.is_valid());
    auto held_material = material.read_loaded();
    const tc_material_texture* binding = require_texture(held_material.default_phase(), "u_albedo_texture");
    auto bound_texture = termin::TcTextureRead::read(binding->texture);
    REQUIRE(bound_texture);
    CHECK_EQ(std::string(bound_texture->uuid), std::string(kTextureUuid));
    CHECK_EQ(bound_texture.get(), version.get());
}

TEST_CASE("RuntimePackageLoader publishes pixels and sampling settings as one texture revision") {
    const auto root = make_package_root();
    write_test_package_with_texture(root);
    auto first = termin::runtime::load_runtime_package(root.string());
    REQUIRE(first.ok);
    const auto texture = termin::TcTexture::from_uuid(kTextureUuid);
    auto original = texture.read();
    REQUIRE(original);
    const auto spec_path = root / "textures" / "test.texture.json";
    const auto sampled_spec = replace_once(
        texture_spec(), R"("flip_x": true)", R"("flip_x": false, "filter": "nearest", "mipmaps": true, "wrap": "clamp")");
    write_text(spec_path, sampled_spec);
    const std::vector<std::uint8_t> pixels{0x41, 0x42, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48};
    write_binary(root / "textures" / "albedo.png", termin::image::encode_png_rgba8(pixels, 2, 1));
    auto reloaded = termin::runtime::load_runtime_package(root.string());
    REQUIRE(reloaded.ok);
    auto current = texture.read();
    REQUIRE(current);
    CHECK_EQ(current->revision, original->revision + 1);
    CHECK_EQ(current->sampler.min_filter, TC_SAMPLER_FILTER_NEAREST);
    CHECK_EQ(current->sampler.mag_filter, TC_SAMPLER_FILTER_NEAREST);
    CHECK_EQ(current->sampler.mip_filter, TC_SAMPLER_FILTER_NEAREST);
    CHECK_EQ(current->sampler.address_u, TC_SAMPLER_ADDRESS_CLAMP_TO_EDGE);
    CHECK_EQ(current->sampler.address_v, TC_SAMPLER_ADDRESS_CLAMP_TO_EDGE);
    CHECK(current->mipmap);
    CHECK_FALSE(current->flip_x);
    CHECK_EQ(static_cast<const std::uint8_t*>(current->data)[0], 0x41);
    CHECK_EQ(original->sampler.min_filter, TC_SAMPLER_FILTER_LINEAR);
    CHECK_FALSE(original->mipmap);
    CHECK(original->flip_x);
    CHECK_EQ(static_cast<const std::uint8_t*>(original->data)[0], 0x10);

    write_text(spec_path, replace_once(sampled_spec, R"("nearest")", R"("bad-filter")"));
    const auto failed = termin::runtime::load_runtime_package(root.string());
    CHECK_FALSE(failed.ok);
    CHECK(failed.message.find("field 'filter'") != std::string::npos);
    auto after = texture.read();
    CHECK_EQ(current.get(), after.get());
}

TEST_CASE("RuntimePackageLoader rejects an import superseded while reading the texture spec") {
    using namespace termin::runtime;
    struct SupersedingReader final : RuntimePackageReader {
        std::shared_ptr<RuntimePackageReader> directory;
        mutable termin::TcTextureRead newer;

        RuntimePackageBytes read(std::string_view path) const override {
            auto bytes = directory->read(path);
            if (path == "textures/test.texture.json") {
                auto texture = termin::TcTexture::from_uuid(kTextureUuid);
                const std::uint8_t pixel[] = {91, 92, 93, 94};
                if (!texture.set_data({pixel, sizeof(pixel), 1, 1, 4}, "newer"))
                    throw std::runtime_error("could not publish newer texture during spec read");
                newer = texture.read();
            }
            return bytes;
        }
        bool contains(std::string_view path) const override {
            return directory->contains(path);
        }
        std::string describe(std::string_view path) const override {
            return directory->describe(path);
        }
        std::string materialized_path(std::string_view path) const override {
            return directory->materialized_path(path);
        }
    };

    const auto root = make_package_root();
    write_test_package_with_texture(root);
    auto first = load_runtime_package(root.string());
    REQUIRE(first.ok);
    auto reader = std::make_shared<SupersedingReader>();
    reader->directory = open_runtime_package_directory(root.string());
    const auto stale = RuntimePackageLoader{}.load(reader);
    REQUIRE(reader->newer);
    CHECK_FALSE(stale.ok);
    CHECK(stale.message.find("failed to publish texture") != std::string::npos);
    const auto current = termin::TcTexture::from_uuid(kTextureUuid).read();
    REQUIRE(current);
    CHECK_EQ(current.get(), reader->newer.get());
    CHECK_EQ(static_cast<const std::uint8_t*>(current->data)[0], 91u);
    first.destroy();
}

TEST_CASE("RuntimePackageLoader binds material texture encoding mismatch") {
    const std::filesystem::path root = make_package_root();
    write_test_package_with_texture(root);
    write_text(root / "textures" / "test.texture.json",
               replace_once(texture_spec(), "\"encoding\": \"srgb\"", "\"encoding\": \"linear\""));

    termin::runtime::RuntimePackageLoadResult result = termin::runtime::load_runtime_package(root.string());
    REQUIRE(result.ok);

    termin::TcMaterial material = termin::TcMaterial::from_uuid(kMaterialUuid);
    REQUIRE(material.is_valid());
    auto held_material = material.read_loaded();
    const tc_material_texture* binding = require_texture(held_material.default_phase(), "u_albedo_texture");
    auto bound_texture = termin::TcTextureRead::read(binding->texture);
    REQUIRE(bound_texture);
    CHECK_EQ(bound_texture->encoding, TC_TEXTURE_ENCODING_LINEAR);
}

TEST_CASE("RuntimePackageLoader diagnoses invalid packaged texture resources") {
    const std::filesystem::path root = make_package_root();
    write_test_package_with_texture(root);
    termin::tgfx2_set_shader_artifact_root("runtime-loader-failure-sentinel");

    write_text(root / "textures" / "test.texture.json", texture_spec("textures/missing.png"));
    termin::runtime::RuntimePackageLoadResult missing = termin::runtime::load_runtime_package(root.string());
    CHECK_FALSE(missing.ok);
    CHECK(missing.message.find("source file not found") != std::string::npos ||
          missing.message.find("failed to canonicalize runtime package path") != std::string::npos);

    write_text(root / "textures" / "test.texture.json", texture_spec("../outside.png"));
    termin::runtime::RuntimePackageLoadResult escaping = termin::runtime::load_runtime_package(root.string());
    CHECK_FALSE(escaping.ok);
    CHECK(escaping.message.find("dot segments") != std::string::npos);

    write_text(root / "textures" / "test.texture.json", texture_spec("textures/unsupported.bin"));
    write_binary(root / "textures" / "unsupported.bin", {0x01, 0x02, 0x03, 0x04});
    termin::runtime::RuntimePackageLoadResult unsupported = termin::runtime::load_runtime_package(root.string());
    CHECK_FALSE(unsupported.ok);
    CHECK(unsupported.message.find("unsupported image format") != std::string::npos);

    write_text(root / "textures" / "test.texture.json", texture_spec("textures/malformed.png"));
    write_binary(root / "textures" / "malformed.png", {0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00});
    termin::runtime::RuntimePackageLoadResult malformed = termin::runtime::load_runtime_package(root.string());
    CHECK_FALSE(malformed.ok);
    CHECK(malformed.message.find("libpng") != std::string::npos);

    write_text(root / "textures" / "test.texture.json",
               replace_once(texture_spec(), "\"flip_x\": true", "\"flip_x\": 1"));
    termin::runtime::RuntimePackageLoadResult invalid_settings = termin::runtime::load_runtime_package(root.string());
    CHECK_FALSE(invalid_settings.ok);
    CHECK(invalid_settings.message.find("must be boolean") != std::string::npos);

    write_text(root / "textures" / "test.texture.json",
               replace_once(texture_spec(), "\"encoding\": \"srgb\"", "\"encoding\": \"display-p3\""));
    termin::runtime::RuntimePackageLoadResult invalid_encoding = termin::runtime::load_runtime_package(root.string());
    CHECK_FALSE(invalid_encoding.ok);
    CHECK(invalid_encoding.message.find("must be 'srgb' or 'linear'") != std::string::npos);

    write_text(root / "textures" / "test.texture.json", replace_once(texture_spec(), ", \"encoding\": \"srgb\"", ""));
    termin::runtime::RuntimePackageLoadResult missing_encoding = termin::runtime::load_runtime_package(root.string());
    CHECK_FALSE(missing_encoding.ok);
    CHECK(missing_encoding.message.find("field 'encoding' must be a string") != std::string::npos);

    write_text(root / "textures" / "test.texture.json", texture_spec());
    write_text(root / "manifest.json",
               replace_once(manifest_with_packaged_texture(), kTextureUuid, "different-texture-uuid"));
    termin::runtime::RuntimePackageLoadResult mismatched_uuid = termin::runtime::load_runtime_package(root.string());
    CHECK_FALSE(mismatched_uuid.ok);
    CHECK(mismatched_uuid.message.find("manifest uuid does not match") != std::string::npos);
    CHECK(std::string(termin::tgfx2_get_shader_artifact_root()) == "runtime-loader-failure-sentinel");
    termin::tgfx2_set_shader_artifact_root("");
}

TEST_CASE("RuntimePackageLoader loads textures, sprites and flipbook frames in dependency order") {
    termin::bootstrap::shutdown_runtime();
    const std::filesystem::path root = make_package_root();
    write_test_package_with_texture(root);
    std::filesystem::create_directories(root / "sprites");
    write_text(root / "sprites" / "hero.sprite.json", R"({
  "format": "termin.sprite",
  "version": 1,
  "uuid": "runtime-loader-test-sprite",
  "name": "Hero",
  "texture": {"uuid": "runtime-loader-test-texture"},
  "region": [0, 0, 1, 1],
  "source_size": [1, 1],
  "pivot": [0.5, 0.5],
  "pixels_per_unit": 16.0,
  "sampling": "nearest"
}
)");
    write_text(root / "sprites" / "idle.spriteclip", R"({
  "format": "termin.sprite-animation", "version": 1,
  "frames": [{"sprite": "runtime-loader-test-sprite", "duration": 0.125, "event": "idle"}]
})");
    const std::string sprite_entry =
        "    {\"type\": \"sprite_asset\", \"uuid\": \"runtime-loader-test-sprite\", "
        "\"path\": \"sprites/hero.sprite.json\"},\n";
    const std::string clip_entry =
        "    {\"type\": \"sprite_animation_clip\", \"uuid\": \"runtime-loader-test-clip\", "
        "\"path\": \"sprites/idle.spriteclip\"},\n";
    const std::string manifest = replace_once(manifest_with_packaged_texture(), "    {\"type\": \"material\"",
                                              clip_entry + sprite_entry + "    {\"type\": \"material\"");
    write_text(root / "manifest.json", manifest);

    auto reader = std::make_shared<CountingReader>(root);
    auto package = open_on_demand(reader);
    REQUIRE(package.ok);
    CHECK_EQ(reader->count("sprites/idle.spriteclip"), 0u);
    CHECK_EQ(reader->count("sprites/hero.sprite.json"), 0u);
    auto idle = termin::TcSpriteAnimationClip::from_uuid("runtime-loader-test-clip");
    REQUIRE(idle.is_loaded());
    REQUIRE_EQ(idle.get()->frames.size(), 1u);
    auto hero = termin::TcSpriteAsset::from_uuid(idle.get()->frames.front().sprite_uuid);
    REQUIRE(hero.is_loaded());
    CHECK_EQ(hero.get()->texture_uuid, std::string(kTextureUuid));
    CHECK_EQ(reader->count("sprites/idle.spriteclip"), 1u);
    CHECK_EQ(reader->count("sprites/hero.sprite.json"), 1u);
    CHECK_EQ(reader->count("textures/albedo.png"), 0u);
    package.destroy();
    CHECK_FALSE(termin::TcSpriteAnimationClip::from_uuid("runtime-loader-test-clip").is_valid());
    CHECK_FALSE(termin::TcSpriteAsset::from_uuid("runtime-loader-test-sprite").is_valid());
    CHECK(hero.is_loaded());

    termin::runtime::RuntimePackageLoadResult result = termin::runtime::load_runtime_package(root.string());
    REQUIRE(result.ok);
    termin::TcSpriteAsset sprite = termin::TcSpriteAsset::from_uuid("runtime-loader-test-sprite");
    REQUIRE(sprite.is_loaded());
    REQUIRE(sprite.get() != nullptr);
    CHECK_EQ(sprite.get()->texture_uuid, std::string(kTextureUuid));
    CHECK_EQ(sprite.get()->region.width, 1);
    CHECK_EQ(sprite.get()->pixels_per_unit, 16.0f);
    CHECK(sprite.get()->sampling == termin::SpriteSampling::Nearest);
    auto clip = termin::TcSpriteAnimationClip::from_uuid("runtime-loader-test-clip");
    REQUIRE(clip.is_loaded());
    REQUIRE(clip.get()->frames.size() == 1);
    CHECK_EQ(clip.get()->frames.front().sprite_uuid, sprite.get()->uuid);
    CHECK_EQ(clip.get()->frames.front().duration, 0.125);
    CHECK_EQ(clip.get()->frames.front().event, std::string("idle"));

    // A live registry entry from a previous load must not hide missing package content.
    write_text(root / "manifest.json", replace_once(manifest, sprite_entry, ""));
    auto missing_sprite = termin::runtime::load_runtime_package(root.string());
    CHECK_FALSE(missing_sprite.ok);
    CHECK(missing_sprite.message.find("missing packaged sprite 'runtime-loader-test-sprite'") != std::string::npos);
    const std::string texture_entry =
        "    {\"type\": \"texture\", \"uuid\": \"runtime-loader-test-texture\", "
        "\"name\": \"RuntimeLoaderTestTexture\", \"path\": \"textures/test.texture.json\"},\n";
    write_text(root / "manifest.json", replace_once(manifest, texture_entry, ""));
    auto missing_texture = termin::runtime::load_runtime_package(root.string());
    CHECK_FALSE(missing_texture.ok);
    CHECK(missing_texture.message.find("missing packaged texture 'runtime-loader-test-texture'") != std::string::npos);
}

TEST_CASE("RuntimePackageLoader resolves tile maps through their packaged tileset, sprite, and texture") {
    termin::bootstrap::shutdown_runtime();
    const auto root = make_package_root();
    write_test_package_with_texture(root);
    write_text(root / "grass.sprite.json", R"({
        "format": "termin.sprite", "version": 1, "uuid": "tile-package-grass-sprite",
        "texture": {"uuid": "runtime-loader-test-texture"}, "region": [0, 0, 1, 1], "source_size": [1, 1]
    })");
    write_text(root / "level.tileset", R"({
        "format": "termin.tileset", "version": 1,
        "tiles": [{"id": "grass", "sprite": {"type": "uuid", "kind": "sprite_asset", "uuid": "tile-package-grass-sprite"},
                   "collision": {"solid": true}}]
    })");
    const std::string map = R"({
        "format": "termin.tilemap", "version": 1,
        "tileset": {"type": "uuid", "kind": "tile_set_asset", "uuid": "tile-package-set"},
        "cell_size": [2, 1],
        "layers": [
            {"name": "Ground", "sorting_layer": 0, "order_in_layer": 0, "visible": true, "chunks": [{
                "x": -1, "y": 2, "cells": [{"x": 15, "y": 0, "tile": "grass", "rotation": 1, "flip_x": true}]
            }]},
            {"name": "Props", "sorting_layer": 1, "order_in_layer": 0, "visible": true, "chunks": []}
        ]
    })";
    write_text(root / "level.tilemap", map);

    const std::string map_entry =
        "    {\"type\": \"tile_map_asset\", \"uuid\": \"tile-package-map\", \"path\": \"level.tilemap\"},\n";
    const std::string set_entry =
        "    {\"type\": \"tile_set_asset\", \"uuid\": \"tile-package-set\", \"path\": \"level.tileset\"},\n";
    const std::string sprite_entry =
        "    {\"type\": \"sprite_asset\", \"uuid\": \"tile-package-grass-sprite\", \"path\": \"grass.sprite.json\"},\n";
    const std::string manifest = replace_once(manifest_with_packaged_texture(), "    {\"type\": \"material\"",
                                              map_entry + set_entry + sprite_entry + "    {\"type\": \"material\"");
    write_text(root / "manifest.json", manifest);

    auto reader = std::make_shared<CountingReader>(root);
    auto package = open_on_demand(reader);
    REQUIRE(package.ok);
    const char* paths[] = {"level.tilemap", "level.tileset", "grass.sprite.json"};
    for (const char* path : paths)
        CHECK_EQ(reader->count(path), 0u);
    auto level = termin::TcTileMapAsset::from_uuid("tile-package-map");
    REQUIRE(level.is_loaded());
    REQUIRE(level.cell(0, {-1, 32}) != nullptr);
    CHECK_EQ(level.cell(0, {-1, 32})->tile, "grass");
    for (const char* path : paths)
        CHECK_EQ(reader->count(path), 1u);
    CHECK_EQ(reader->count("textures/albedo.png"), 0u);
    package.destroy();
    CHECK_FALSE(termin::TcTileMapAsset::from_uuid("tile-package-map").is_valid());
    CHECK_FALSE(termin::TcTileSetAsset::from_uuid("tile-package-set").is_valid());
    CHECK_FALSE(termin::TcSpriteAsset::from_uuid("tile-package-grass-sprite").is_valid());
    CHECK(level.is_loaded());

    auto result = termin::runtime::load_runtime_package(root.string());
    REQUIRE(result.ok);
    const auto tileset = termin::TcTileSetAsset::from_uuid("tile-package-set");
    REQUIRE(tileset.is_loaded());
    const auto& grass = tileset.get()->tiles.at("grass");
    CHECK_EQ(grass.sprite_uuid, "tile-package-grass-sprite");
    CHECK(grass.collision.is_dict());
    const auto loaded = termin::TcTileMapAsset::from_uuid("tile-package-map");
    REQUIRE(loaded.is_loaded());
    REQUIRE(loaded.get()->layers.size() == 2);
    const auto* cell = loaded.cell(0, {-1, 32});
    REQUIRE(cell != nullptr);
    CHECK_EQ(cell->tile, "grass");
    CHECK_EQ(cell->rotation, 1);
    CHECK(cell->flip_x);

    // Resources already registered by the successful load are not package dependencies.
    write_text(root / "manifest.json", replace_once(manifest, sprite_entry, ""));
    auto missing_sprite = termin::runtime::load_runtime_package(root.string());
    CHECK_FALSE(missing_sprite.ok);
    CHECK(missing_sprite.message.find("missing packaged sprite 'tile-package-grass-sprite'") != std::string::npos);
    write_text(root / "manifest.json", replace_once(manifest, set_entry, ""));
    auto missing_tileset = termin::runtime::load_runtime_package(root.string());
    CHECK_FALSE(missing_tileset.ok);
    CHECK(missing_tileset.message.find("missing packaged tileset 'tile-package-set'") != std::string::npos);

    write_text(root / "manifest.json", manifest);
    write_text(root / "level.tilemap", replace_once(map, "\"tile\": \"grass\"", "\"tile\": \"unknown\""));
    auto invalid_map = termin::runtime::load_runtime_package(root.string());
    CHECK_FALSE(invalid_map.ok);
    CHECK(invalid_map.message.find("unknown tile 'unknown'") != std::string::npos);
    const auto* previous = loaded.cell(0, {-1, 32});
    REQUIRE(previous != nullptr);
    CHECK_EQ(previous->tile, "grass");
}
