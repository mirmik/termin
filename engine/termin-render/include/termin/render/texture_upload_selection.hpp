#pragma once

#include <map>
#include <span>
#include <termin/render/render_export.hpp>
#include <tgfx/resources/tc_graphics_resource.h>
#include <tgfx/tgfx_texture_handle.hpp>
#include <tgfx2/tc_texture_cache.hpp>

namespace termin {
    // Ordered by the same image identity as the device cache. Each read pins
    // the selected pixels independently of the roots, material and scene.
    using TextureUploadSelection = std::map<tgfx::TcTextureKey, TcTextureRead>;

    // Call after CPU publication. Never starts a provider. Missing required
    // publications throw instead of returning a partial selection.
    RENDER_API TextureUploadSelection collect_texture_uploads(std::span<const tc_graphics_resource> roots);
} // namespace termin
