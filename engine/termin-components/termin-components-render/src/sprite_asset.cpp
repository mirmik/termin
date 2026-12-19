#include <termin/render/sprite_asset.hpp>
#include "asset_2d_registry.hpp"

#include <cmath>
#include <utility>

#include <tcbase/tc_log.h>

namespace termin {
    namespace {

        detail::Asset2dRegistry<SpriteAsset, TcSpriteAsset> sprites;

        bool valid_region(const SpriteRegion& region) {
            return region.x >= 0 && region.y >= 0 && region.width > 0 && region.height > 0;
        }

    } // namespace

    TcSpriteAsset::TcSpriteAsset(std::shared_ptr<SpriteAsset> asset)
        : ptr(std::move(asset)) {}

    bool TcSpriteAsset::is_valid() const {
        return ptr != nullptr && !ptr->uuid.empty();
    }

    bool TcSpriteAsset::is_loaded() const {
        return is_valid() && ptr->loaded;
    }

    SpriteAsset* TcSpriteAsset::get() const {
        return ptr.get();
    }

    const char* TcSpriteAsset::uuid() const {
        return is_valid() ? ptr->uuid.c_str() : "";
    }

    const char* TcSpriteAsset::name() const {
        return is_valid() ? ptr->name.c_str() : "";
    }

    uint32_t TcSpriteAsset::version() const {
        return is_valid() ? ptr->version : 0;
    }

    void TcSpriteAsset::unload() {
        if (!is_valid()) {
            tc_log_error("[SpriteAsset] cannot unload an invalid asset handle");
            return;
        }
        ptr->loaded = false;
        ++ptr->version;
    }

    bool TcSpriteAsset::update(const std::string& texture_uuid,
                               SpriteRegion region,
                               int32_t source_width,
                               int32_t source_height,
                               float pivot_x,
                               float pivot_y,
                               float pixels_per_unit,
                               SpriteSampling sampling) {
        if (!is_valid()) {
            tc_log_error("[SpriteAsset] cannot update an invalid asset handle");
            return false;
        }
        if (texture_uuid.empty()) {
            tc_log_error("[SpriteAsset] texture UUID is empty for sprite '%s'", ptr->uuid.c_str());
            return false;
        }
        if (!valid_region(region)) {
            tc_log_error("[SpriteAsset] invalid region (%d, %d, %d, %d) for sprite '%s'",
                         region.x,
                         region.y,
                         region.width,
                         region.height,
                         ptr->uuid.c_str());
            return false;
        }
        if (source_width <= 0 || source_height <= 0 || region.x > source_width - region.width ||
            region.y > source_height - region.height) {
            tc_log_error("[SpriteAsset] region exceeds source size %dx%d for sprite '%s'",
                         source_width,
                         source_height,
                         ptr->uuid.c_str());
            return false;
        }
        if (!std::isfinite(pivot_x) || !std::isfinite(pivot_y) || pivot_x < 0.0f || pivot_x > 1.0f || pivot_y < 0.0f ||
            pivot_y > 1.0f) {
            tc_log_error("[SpriteAsset] pivot must be normalized for sprite '%s'", ptr->uuid.c_str());
            return false;
        }
        if (!std::isfinite(pixels_per_unit) || pixels_per_unit <= 0.0f) {
            tc_log_error("[SpriteAsset] pixels_per_unit must be positive for sprite '%s'", ptr->uuid.c_str());
            return false;
        }

        ptr->texture_uuid = texture_uuid;
        ptr->region = region;
        ptr->source_width = source_width;
        ptr->source_height = source_height;
        ptr->pivot_x = pivot_x;
        ptr->pivot_y = pivot_y;
        ptr->pixels_per_unit = pixels_per_unit;
        ptr->sampling = sampling;
        ptr->loaded = true;
        ++ptr->version;
        return true;
    }

    TcSpriteAsset
    TcSpriteAsset::declare(const std::string& uuid, const std::string& name, const std::string& source_path) {
        return TcSpriteAsset(sprites.declare(uuid, name, source_path));
    }

    TcSpriteAsset TcSpriteAsset::from_uuid(const std::string& uuid) {
        return sprites.find(uuid);
    }

    std::shared_ptr<Asset2dSource<TcSpriteAsset>> TcSpriteAsset::provide(
        const std::string& uuid, const std::string& name, std::function<void(TcSpriteAsset&)> initialize) {
        return sprites.provide(uuid, name, std::move(initialize));
    }

    void TcSpriteAsset::clear_registry_for_tests() {
        sprites.clear_declared();
    }

} // namespace termin
