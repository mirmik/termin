#include "tgfx2/font_atlas.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <vector>

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_MODULE_H
#include <hb-ot.h>
#include <hb.h>

extern "C" {
#include <tc_profiler.h>
#include <tcbase/tc_log.h>
}

#include "tgfx2/descriptors.hpp"
#include "tgfx2/enums.hpp"
#include "tgfx2/i_render_device.hpp"
#include "tgfx2/render_context.hpp"

#include "internal/utf8_decode.hpp"

// stb_truetype - single-header; define the implementation in this TU
// only. The header itself lives at termin-thirdparty/stb/.
#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include "stb_truetype.h"

namespace tgfx {

    namespace {

        // Same ~140 preload characters as tgfx/font.py. Keeping the set
        // identical means "first-frame glyph misses" of any Python code path
        // translate 1:1 to the C++ port — no surprise rasterisations on the
        // first real frame. Preload only runs at `default_preload_size_` —
        // other sizes populate lazily on first use.
        static const char* kPreloadUtf8 =
            // ASCII printable (U+0020..U+007E)
            " !\"#$%&'()*+,-./0123456789:;<=>?@"
            "ABCDEFGHIJKLMNOPQRSTUVWXYZ[\\]^_`"
            "abcdefghijklmnopqrstuvwxyz{|}~"
            // Symbols from Python preload.
            "\xE2\x96\xB6\xE2\x96\xBC\xE2\x96\xB2\xE2\x97\x80" // ▶▼▲◀
            "\xE2\x96\xA0\xE2\x96\xA1\xE2\x96\xA3\xE2\x96\xAB" // ■□▣▫
            "\xE2\x97\x8B\xE2\x97\x8F\xE2\x97\x88\xE2\x97\x86" // ○●◈◆
            "\xE2\x80\xA2\xE2\x80\xA3\xE2\x97\xA6"             // •‣◦
            "\xE2\x9C\x93\xE2\x9C\x97\xE2\x9C\x95"             // ✓✗✕
            "\xE2\x96\xB7\xE2\x96\xBD\xE2\x97\x81\xE2\x96\xB3" // ▷▽◁△
            "\xE2\x86\x90\xE2\x86\x92\xE2\x86\x91\xE2\x86\x93" // ←→↑↓
            "\xE2\x8C\x82";                                    // ⌂

        std::vector<uint8_t> read_file_bytes(const std::string& path) {
            std::ifstream f(path, std::ios::binary | std::ios::ate);
            if (!f) {
                throw std::runtime_error("FontAtlas: cannot open " + path);
            }
            auto size = f.tellg();
            if (size <= 0 || size > std::numeric_limits<int>::max()) {
                throw std::runtime_error("FontAtlas: unsupported font file size for " + path);
            }
            f.seekg(0, std::ios::beg);
            std::vector<uint8_t> bytes(static_cast<size_t>(size));
            if (size > 0 && !f.read(reinterpret_cast<char*>(bytes.data()), size)) {
                throw std::runtime_error("FontAtlas: failed to read " + path);
            }
            return bytes;
        }

    } // namespace

    struct FontAtlas::Impl {
        std::vector<uint8_t> ttf_bytes;
        stbtt_fontinfo font{};
        FT_Library ft_library = nullptr;
        FT_Face ft_face = nullptr;
        FT_F26Dot6 current_em = 0;
        hb_font_t* shaping_font = nullptr;
        std::unordered_map<uint64_t, BitmapGlyph> screen_glyphs;
        // Font vmetrics in font-design units. We stash them here so each
        // per-size metrics resolution is a cheap multiply without touching
        // stb again.
        int ascent_u = 0;
        int descent_u = 0; // stb convention: negative

        FT_Error set_em_size(FT_F26Dot6 em) {
            if (em == current_em)
                return FT_Err_Ok;
            const FT_Error error = FT_Set_Char_Size(ft_face, 0, em, 72, 72);
            if (!error)
                current_em = em;
            return error;
        }

        ~Impl() {
            if (shaping_font)
                hb_font_destroy(shaping_font);
            if (ft_face)
                FT_Done_Face(ft_face);
            if (ft_library)
                FT_Done_FreeType(ft_library);
        }
    };

    // ---------------------------------------------------------------------------
    // Helpers
    // ---------------------------------------------------------------------------

    int FontAtlas::quantise_size_(float display_px) {
        // Round to nearest integer px, clamp to the minimum. No bucketing
        // beyond that — start simple, tighten later if atlas pressure
        // forces it. See header kMinPxSize.
        int px = static_cast<int>(std::lround(display_px));
        if (px < kMinPxSize)
            px = kMinPxSize;
        return px;
    }

    const FontAtlas::SizeMetrics& FontAtlas::metrics_for_(int px_size) const {
        auto it = size_metrics_.find(px_size);
        if (it != size_metrics_.end())
            return it->second;

        // Glyph storage is already bounded by the bitmap/SDF atlas dimensions.
        // Keep the much smaller per-integer-size metrics cache bounded as well so
        // repeated presentation-scale changes cannot grow it for process life.
        if (size_metrics_.size() >= kMaxCachedMetricSizes) {
            size_metrics_.erase(size_metrics_.begin());
        }
        SizeMetrics sm{};
        sm.scale = stbtt_ScaleForPixelHeight(&impl_->font, static_cast<float>(px_size));
        // Match Python: line_height = ascent + descent (descent is stored
        // negative in stb's convention; take its magnitude).
        sm.ascent_px = static_cast<int>(std::round(impl_->ascent_u * sm.scale));
        sm.descent_px = static_cast<int>(std::round(-impl_->descent_u * sm.scale));
        sm.line_height = sm.ascent_px + sm.descent_px;
        return size_metrics_.emplace(px_size, sm).first->second;
    }

    // ---------------------------------------------------------------------------
    // Construction / destruction
    // ---------------------------------------------------------------------------

    FontAtlas::FontAtlas(const std::string& ttf_path, int default_preload_size_px, int atlas_width, int atlas_height)
        : impl_(std::make_unique<Impl>()),
          default_preload_size_(default_preload_size_px),
          atlas_w_(atlas_width),
          atlas_h_(atlas_height),
          atlas_(static_cast<size_t>(atlas_width) * static_cast<size_t>(atlas_height), 0u),
          sdf_atlas_(static_cast<size_t>(kSdfAtlasDim) * static_cast<size_t>(kSdfAtlasDim), 0u) {
        impl_->ttf_bytes = read_file_bytes(ttf_path);

        int offset = stbtt_GetFontOffsetForIndex(impl_->ttf_bytes.data(), 0);
        if (offset < 0) {
            throw std::runtime_error("FontAtlas: no font at index 0 in " + ttf_path);
        }
        if (!stbtt_InitFont(&impl_->font, impl_->ttf_bytes.data(), offset)) {
            throw std::runtime_error("FontAtlas: stbtt_InitFont failed for " + ttf_path);
        }

        const auto& bytes = impl_->ttf_bytes;
        FT_Error error = FT_Init_FreeType(&impl_->ft_library);
        if (!error)
            error = FT_New_Memory_Face(
                impl_->ft_library, bytes.data(), static_cast<FT_Long>(bytes.size()), 0, &impl_->ft_face);
        if (error || !impl_->ft_face->units_per_EM) {
            tc_log(TC_LOG_ERROR,
                   "[FontAtlas] FreeType cannot open scalable face in %s (error %d)",
                   ttf_path.c_str(),
                   error);
            throw std::runtime_error("FontAtlas: invalid scalable face in " + ttf_path);
        }
        error = FT_Property_Set(impl_->ft_library, "sdf", "spread", &sdf_spread_);
        if (error) {
            tc_log(TC_LOG_ERROR, "[FontAtlas] FreeType could not configure SDF spread (error %d)", error);
            throw std::runtime_error("FontAtlas: FreeType SDF renderer unavailable");
        }
        hb_blob_t* blob = hb_blob_create(reinterpret_cast<const char*>(bytes.data()),
                                         static_cast<unsigned>(bytes.size()),
                                         HB_MEMORY_MODE_READONLY,
                                         nullptr,
                                         nullptr);
        hb_face_t* face = hb_face_create(blob, 0);
        hb_blob_destroy(blob);
        impl_->shaping_font = hb_font_create(face);
        hb_face_destroy(face);
        if (impl_->shaping_font == hb_font_get_empty() ||
            !hb_face_get_glyph_count(hb_font_get_face(impl_->shaping_font))) {
            tc_log(TC_LOG_ERROR, "[FontAtlas] HarfBuzz cannot open %s", ttf_path.c_str());
            throw std::runtime_error("FontAtlas: cannot create shaping font for " + ttf_path);
        }
        hb_ot_font_set_funcs(impl_->shaping_font);
        // Keep HarfBuzz positions in design units, independent of the hinted
        // FreeType slot used to fill each bitmap phase.
        const int upem = impl_->ft_face->units_per_EM;
        hb_font_set_scale(impl_->shaping_font, upem, upem);

        // Stash vmetrics in font-design units; every per-size resolution
        // scales from here.
        int line_gap_u = 0;
        stbtt_GetFontVMetrics(&impl_->font, &impl_->ascent_u, &impl_->descent_u, &line_gap_u);
        if (impl_->ascent_u <= impl_->descent_u) {
            tc_log(TC_LOG_ERROR, "[FontAtlas] invalid vertical metrics in %s", ttf_path.c_str());
            throw std::runtime_error("FontAtlas: invalid vertical metrics in " + ttf_path);
        }

        // Warm up the preload character set at the default bitmap size so
        // the first real frame of "typical" UI text doesn't stall on
        // rasterisation. Other bitmap sizes populate lazily.
        const float preload_px = static_cast<float>(default_preload_size_);
        size_t i = 0;
        std::string_view preload{kPreloadUtf8};
        while (i < preload.size()) {
            uint32_t cp = internal::utf8_decode(preload, i);
            ensure_glyph(cp, preload_px);
        }
        // Bake SDF outlines on demand to keep bitmap-only initialization cheap.
    }

    void FontAtlas::DirtyRect::include(int x, int y, int width, int height) {
        if (empty()) {
            *this = {x, y, x + width, y + height};
            return;
        }
        left = std::min(left, x);
        top = std::min(top, y);
        right = std::max(right, x + width);
        bottom = std::max(bottom, y + height);
    }

    FontAtlas::~FontAtlas() {
        // Best-effort GPU release. The device lifetime token prevents a late
        // atlas destructor from dereferencing a device that is already gone.
        release_gpu();
    }

    // ---------------------------------------------------------------------------
    // Glyph rasterisation
    // ---------------------------------------------------------------------------

    float FontAtlas::em_from_line_height(float line_height_px) const {
        return line_height_px * impl_->ft_face->units_per_EM / (impl_->ascent_u - impl_->descent_u);
    }

    float FontAtlas::line_height_from_em(float em_px) const {
        return em_px * (impl_->ascent_u - impl_->descent_u) / impl_->ft_face->units_per_EM;
    }

    FontAtlas::LineMetrics FontAtlas::screen_line_metrics(float line_px) const {
        if (!std::isfinite(line_px) || line_px <= 0.0f)
            return {};
        if (is_sdf_size(line_px)) {
            const auto& metrics = metrics_for_(sdf_reference_px_);
            const float scale = line_px / sdf_reference_px_;
            return {metrics.ascent_px * scale, metrics.descent_px * scale};
        }
        const float ascent = line_px * impl_->ascent_u / (impl_->ascent_u - impl_->descent_u);
        return {ascent, line_px - ascent};
    }

    FontAtlas::BitmapTextRun FontAtlas::layout_bitmap_text(std::string_view text_utf8, float em_px) const {
        BitmapTextRun run{};
        if (text_utf8.empty() || !std::isfinite(em_px) || em_px <= 0.0f)
            return run;
        if (text_utf8.size() > static_cast<size_t>(std::numeric_limits<int>::max())) {
            tc_log(TC_LOG_ERROR, "[FontAtlas] text exceeds HarfBuzz buffer length");
            return run;
        }
        std::unique_ptr<hb_buffer_t, decltype(&hb_buffer_destroy)> buffer(hb_buffer_create(), hb_buffer_destroy);
        const int length = static_cast<int>(text_utf8.size());
        hb_buffer_add_utf8(buffer.get(), text_utf8.data(), length, 0, length);
        hb_buffer_guess_segment_properties(buffer.get());
        hb_shape(impl_->shaping_font, buffer.get(), nullptr, 0);
        if (!hb_buffer_allocation_successful(buffer.get())) {
            tc_log(TC_LOG_ERROR, "[FontAtlas] HarfBuzz could not allocate a glyph run");
            throw std::bad_alloc();
        }

        unsigned count = 0;
        const auto* infos = hb_buffer_get_glyph_infos(buffer.get(), &count);
        const auto* positions = hb_buffer_get_glyph_positions(buffer.get(), nullptr);
        const double scale = static_cast<double>(em_px) / impl_->ft_face->units_per_EM;
        int64_t pen_x = 0, pen_y = 0;
        run.glyphs.reserve(count);
        for (unsigned i = 0; i < count; ++i) {
            run.glyphs.push_back({infos[i].codepoint,
                                  static_cast<float>((pen_x + positions[i].x_offset) * scale),
                                  static_cast<float>(-(pen_y + positions[i].y_offset) * scale)});
            pen_x += positions[i].x_advance;
            pen_y += positions[i].y_advance;
        }
        run.width_px = static_cast<float>(pen_x * scale);
        run.ascent_px = static_cast<float>(impl_->ascent_u * scale);
        run.height_px = line_height_from_em(em_px);
        return run;
    }

    FontAtlas::Size2f FontAtlas::measure_screen_text(std::string_view text_utf8, float size, FontSizeUnit unit) {
        if (text_utf8.empty() || !std::isfinite(size) || size <= 0.0f)
            return {};
        const float line_px = unit == FontSizeUnit::Em ? line_height_from_em(size) : size;
        if (is_sdf_size(line_px)) {
            ensure_glyphs(text_utf8, line_px);
            return {measure_text(text_utf8, line_px).width, screen_line_metrics(line_px).height()};
        }
        const float em_px = unit == FontSizeUnit::Em ? size : em_from_line_height(size);
        const auto run = layout_bitmap_text(text_utf8, em_px);
        return {run.width_px, run.height_px};
    }

    std::optional<FontAtlas::BitmapGlyph> FontAtlas::bitmap_glyph(uint32_t glyph_id, float em_px, unsigned phase) {
        // FreeType requests sizes in 26.6 units, with a 16-bit ppem limit.
        if (phase >= kBitmapPhaseCount || !std::isfinite(em_px) || em_px <= 0.0f || em_px > 65535.0f)
            return std::nullopt;
        const FT_F26Dot6 em = std::max(1L, std::lround(em_px * 64.0f));
        const uint64_t key =
            (static_cast<uint64_t>(glyph_id) << 32) | (static_cast<uint32_t>(em) * kBitmapPhaseCount + phase);
        const auto cached = impl_->screen_glyphs.find(key);
        if (cached != impl_->screen_glyphs.end())
            return cached->second;

        const auto face = impl_->ft_face;
        const FT_Error size_error = impl_->set_em_size(em);
        if (size_error) {
            tc_log(TC_LOG_ERROR, "[FontAtlas] FreeType rejected em size %.3f (error %d)", em_px, size_error);
            return std::nullopt;
        }
        FT_Vector delta{static_cast<FT_Pos>(phase * (64 / kBitmapPhaseCount)), 0};
        FT_Set_Transform(face, nullptr, &delta);
        const FT_Error error =
            FT_Load_Glyph(face, glyph_id, FT_LOAD_NO_BITMAP | FT_LOAD_RENDER | FT_LOAD_TARGET_NORMAL);
        if (error) {
            tc_log(TC_LOG_ERROR,
                   "[FontAtlas] FreeType could not rasterise glyph %u at %.3f em px (error %d)",
                   glyph_id,
                   em_px,
                   error);
            return std::nullopt;
        }
        const FT_Bitmap& bitmap = face->glyph->bitmap;
        BitmapGlyph glyph{};
        if (bitmap.width && bitmap.rows) {
            if (bitmap.pixel_mode != FT_PIXEL_MODE_GRAY || bitmap.num_grays != 256) {
                tc_log(TC_LOG_ERROR, "[FontAtlas] expected 8-bit grayscale bitmap for glyph %u", glyph_id);
                return std::nullopt;
            }
            const int w = static_cast<int>(bitmap.width), h = static_cast<int>(bitmap.rows);
            const auto cell = pack_(w + 2, h + 2);
            if (cell.x < 0) {
                tc_log(TC_LOG_WARN, "[FontAtlas] atlas full for glyph %u at %.3f em px", glyph_id, em_px);
                return std::nullopt;
            }
            // Keep the complete ink rectangle, including bearings and marks
            // that extend beyond the font's logical line cell.
            const uint8_t* src = bitmap.buffer;
            if (bitmap.pitch < 0)
                src -= static_cast<ptrdiff_t>(h - 1) * bitmap.pitch;
            for (int row = 0; row < h; ++row) {
                std::memcpy(atlas_.data() + static_cast<size_t>(cell.y + row) * atlas_w_ + cell.x,
                            src + static_cast<ptrdiff_t>(row) * bitmap.pitch,
                            w);
            }
            glyph.u0 = static_cast<float>(cell.x) / atlas_w_;
            glyph.u1 = static_cast<float>(cell.x + w) / atlas_w_;
            glyph.v0 = static_cast<float>(cell.y) / atlas_h_;
            glyph.v1 = static_cast<float>(cell.y + h) / atlas_h_;
            glyph.width_px = static_cast<float>(w);
            glyph.height_px = static_cast<float>(h);
            glyph.offset_x_px = static_cast<float>(face->glyph->bitmap_left);
            glyph.offset_y_px = static_cast<float>(-face->glyph->bitmap_top);
            dirty_.include(cell.x, cell.y, w, h);
        }
        impl_->screen_glyphs.emplace(key, glyph);
        return glyph;
    }

    FontAtlas::PackedCell FontAtlas::pack_(int cell_w, int cell_h) {
        if (cell_w > atlas_w_ || cell_h > atlas_h_)
            return {-1, -1};
        if (shelf_x_ + cell_w > atlas_w_) {
            shelf_y_ += shelf_h_;
            shelf_x_ = 0;
            shelf_h_ = 0;
        }
        if (shelf_y_ + cell_h > atlas_h_) {
            return {-1, -1};
        }
        PackedCell out{shelf_x_, shelf_y_};
        shelf_x_ += cell_w;
        shelf_h_ = std::max(shelf_h_, cell_h);
        return out;
    }

    bool FontAtlas::ensure_glyph(uint32_t codepoint, float display_px) {
        if (!impl_)
            return false;
        if (is_sdf_size(display_px)) {
            return ensure_sdf_glyph_(codepoint);
        }
        return ensure_bitmap_glyph_(codepoint, display_px);
    }

    bool FontAtlas::ensure_bitmap_glyph_(uint32_t codepoint, float display_px) {
        const int px_size = quantise_size_(display_px);
        const uint64_t key = make_key_(codepoint, px_size);
        if (glyphs_.count(key) != 0)
            return false;

        // Horizontal oversampling: rasterise the glyph at 2× its display
        // horizontal resolution and apply stb's box prefilter. At draw
        // time the bilinear sampler interpolates between these 2× texels,
        // which gives smoother transitions when the quad ends up at a
        // non-integer display position. ImGui default. Vertical stays at
        // 1× — doubling the atlas vertically is rarely worth it.
        //
        // Place the filtered bitmap using stb's matching oversample shift.
        constexpr int kOversampleX = 2;

        int glyph_idx = stbtt_FindGlyphIndex(&impl_->font, static_cast<int>(codepoint));
        if (glyph_idx == 0) {
            return false;
        }

        const SizeMetrics& sm = metrics_for_(px_size);
        const int gh_cell = sm.line_height;

        int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
        stbtt_GetGlyphBitmapBox(&impl_->font, glyph_idx, sm.scale * kOversampleX, sm.scale, &x0, &y0, &x1, &y1);

        const int gw_over = x1 - x0;

        int adv_w = 0, lsb = 0;
        stbtt_GetGlyphHMetrics(&impl_->font, glyph_idx, &adv_w, &lsb);
        const float advance_px = adv_w * sm.scale;

        if (gw_over <= 0) {
            GlyphInfo g{};
            g.width_px = 0.0f;
            g.height_px = static_cast<float>(gh_cell);
            g.advance_px = advance_px;
            glyphs_[key] = g;
            return true;
        }

        constexpr int kPadding = 2;
        const int stored_w = gw_over + (kOversampleX - 1);
        const int cell_w = stored_w + kPadding;
        const int cell_h = gh_cell + kPadding;

        auto cell = pack_(cell_w, cell_h);
        if (cell.x < 0) {
            tc_log(TC_LOG_WARN, "[FontAtlas] Atlas full — cannot rasterise U+%04X at %d px", codepoint, px_size);
            return false;
        }

        const int dst_row0 = cell.y + sm.ascent_px + y0;
        const int gbh = y1 - y0;
        const int clip_top = std::max(0, -(dst_row0 - cell.y));
        const int dst_row0_clamped = dst_row0 + clip_top;
        const int rows_to_write = std::max(0, std::min(gbh - clip_top, (cell.y + gh_cell) - dst_row0_clamped));

        if (rows_to_write > 0) {
            uint8_t* dst = atlas_.data() + static_cast<size_t>(dst_row0_clamped) * atlas_w_ + cell.x;
            std::vector<uint8_t> scratch(static_cast<size_t>(gw_over) * gbh, 0);
            stbtt_MakeGlyphBitmapSubpixel(&impl_->font,
                                          scratch.data(),
                                          gw_over,
                                          gbh,
                                          gw_over,
                                          sm.scale * kOversampleX,
                                          sm.scale,
                                          0.0f,
                                          0.0f,
                                          glyph_idx);
            for (int r = 0; r < rows_to_write; ++r) {
                std::memcpy(dst + static_cast<size_t>(r) * atlas_w_,
                            scratch.data() + static_cast<size_t>(r + clip_top) * gw_over,
                            static_cast<size_t>(gw_over));
            }

            if (kOversampleX > 1) {
                stbtt__h_prefilter(dst, stored_w, rows_to_write, atlas_w_, kOversampleX);
            }
            dirty_.include(cell.x, dst_row0_clamped, stored_w, rows_to_write);
        }

        GlyphInfo g{};
        g.u0 = static_cast<float>(cell.x) / static_cast<float>(atlas_w_);
        g.v0 = static_cast<float>(cell.y) / static_cast<float>(atlas_h_);
        g.u1 = static_cast<float>(cell.x + stored_w) / static_cast<float>(atlas_w_);
        g.v1 = static_cast<float>(cell.y + gh_cell) / static_cast<float>(atlas_h_);
        g.width_px = static_cast<float>(stored_w) / static_cast<float>(kOversampleX);
        g.height_px = static_cast<float>(gh_cell);
        g.advance_px = advance_px;
        g.offset_x_px = static_cast<float>(x0) / kOversampleX + stbtt__oversample_shift(kOversampleX);
        glyphs_[key] = g;

        return true;
    }

    // ---------------------------------------------------------------------------
    // SDF glyph baking
    // ---------------------------------------------------------------------------

    FontAtlas::PackedCell FontAtlas::pack_sdf_(int cell_w, int cell_h) {
        if (cell_w > kSdfAtlasDim || cell_h > kSdfAtlasDim)
            return {-1, -1};
        if (sdf_shelf_x_ + cell_w > kSdfAtlasDim) {
            sdf_shelf_y_ += sdf_shelf_h_;
            sdf_shelf_x_ = 0;
            sdf_shelf_h_ = 0;
        }
        if (sdf_shelf_y_ + cell_h > kSdfAtlasDim) {
            return {-1, -1};
        }
        PackedCell out{sdf_shelf_x_, sdf_shelf_y_};
        sdf_shelf_x_ += cell_w;
        sdf_shelf_h_ = std::max(sdf_shelf_h_, cell_h);
        return out;
    }

    bool FontAtlas::ensure_sdf_glyph_(uint32_t codepoint) {
        if (sdf_glyphs_.contains(codepoint))
            return false;

        const auto face = impl_->ft_face;
        const FT_UInt glyph_id = FT_Get_Char_Index(face, codepoint);
        if (!glyph_id)
            return false;

        const SizeMetrics& sm = metrics_for_(sdf_reference_px_);
        const FT_F26Dot6 em = std::lround(em_from_line_height(sdf_reference_px_) * 64.0f);
        FT_Error error = impl_->set_em_size(em);
        if (!error) {
            error = FT_Load_Glyph(face, glyph_id,
                                 FT_LOAD_NO_BITMAP | FT_LOAD_NO_HINTING | FT_LOAD_IGNORE_TRANSFORM);
        }
        if (error || face->glyph->format != FT_GLYPH_FORMAT_OUTLINE) {
            tc_log(TC_LOG_ERROR, "[FontAtlas] FreeType could not load SDF outline for U+%04X (error %d)",
                   codepoint, error);
            return false;
        }

        // Match the existing unhinted advance and line-cell metrics.
        int advance_units = 0;
        stbtt_GetGlyphHMetrics(&impl_->font, stbtt_FindGlyphIndex(&impl_->font, codepoint), &advance_units, nullptr);
        GlyphInfo glyph{};
        glyph.advance_px = advance_units * sm.scale;
        glyph.height_px = static_cast<float>(sm.line_height);
        if (face->glyph->outline.n_points == 0) {
            sdf_glyphs_.emplace(codepoint, glyph);
            return true;
        }

        error = FT_Render_Glyph(face->glyph, FT_RENDER_MODE_SDF);
        if (error) {
            tc_log(TC_LOG_ERROR, "[FontAtlas] FreeType could not render SDF for U+%04X (error %d)", codepoint, error);
            return false;
        }

        // FreeType returns an R8 field with spread padding and an edge value of 128.
        const auto& bitmap = face->glyph->bitmap;
        const int width = static_cast<int>(bitmap.width);
        const int height = static_cast<int>(bitmap.rows);
        const int cell_height = sm.line_height + 2 * sdf_spread_;
        const auto cell = pack_sdf_(width + 2, cell_height);
        if (cell.x < 0) {
            tc_log(TC_LOG_WARN, "[FontAtlas] SDF atlas full — cannot bake U+%04X", codepoint);
            return false;
        }

        // The baseline sits at ascent + spread in the line cell. FreeType's
        // bearings already include padding.
        const int top = sm.ascent_px + sdf_spread_ - face->glyph->bitmap_top;
        const int first_row = std::max(0, -top);
        const int last_row = std::min(height, cell_height - top);
        const uint8_t* src = bitmap.buffer;
        if (bitmap.pitch < 0)
            src -= static_cast<ptrdiff_t>(height - 1) * bitmap.pitch;
        for (int row = first_row; row < last_row; ++row) {
            std::memcpy(sdf_atlas_.data() + static_cast<size_t>(cell.y + top + row) * kSdfAtlasDim + cell.x,
                        src + static_cast<ptrdiff_t>(row) * bitmap.pitch,
                        width);
        }

        glyph.u0 = static_cast<float>(cell.x) / kSdfAtlasDim;
        glyph.v0 = static_cast<float>(cell.y) / kSdfAtlasDim;
        glyph.u1 = static_cast<float>(cell.x + width) / kSdfAtlasDim;
        glyph.v1 = static_cast<float>(cell.y + cell_height) / kSdfAtlasDim;
        glyph.width_px = static_cast<float>(width);
        glyph.height_px = static_cast<float>(cell_height);
        glyph.offset_x_px = static_cast<float>(face->glyph->bitmap_left);
        sdf_glyphs_.emplace(codepoint, glyph);
        sdf_dirty_ = true;
        return true;
    }

    // ---------------------------------------------------------------------------
    // SDF GPU upload
    // ---------------------------------------------------------------------------

    void FontAtlas::sync_sdf_gpu_(RenderContext2* ctx) {
        if (!ctx)
            return;
        IRenderDevice& device = ctx->device();
        ensure_gpu_device_(device);
        if (sdf_gpu_texture_.id == 0)
            return;
        device.upload_texture(sdf_gpu_texture_, std::span<const uint8_t>(sdf_atlas_.data(), sdf_atlas_.size()));
        sdf_dirty_ = false;
    }

    TextureHandle FontAtlas::sdf_atlas_texture(RenderContext2* ctx) {
        if (!ctx)
            return TextureHandle{};

        IRenderDevice& device = ctx->device();
        ensure_gpu_device_(device);

        if (sdf_gpu_texture_.id == 0) {
            TextureDesc desc{};
            desc.width = static_cast<uint32_t>(kSdfAtlasDim);
            desc.height = static_cast<uint32_t>(kSdfAtlasDim);
            desc.mip_levels = 1;
            desc.sample_count = 1;
            desc.format = PixelFormat::R8_UNorm;
            desc.usage = TextureUsage::Sampled | TextureUsage::CopyDst;
            sdf_gpu_texture_ = device.create_texture(desc);
            if (sdf_gpu_texture_.id != 0) {
                device.upload_texture(sdf_gpu_texture_, std::span<const uint8_t>(sdf_atlas_.data(), sdf_atlas_.size()));
                sdf_dirty_ = false;
            } else {
                tc_log(TC_LOG_ERROR, "[FontAtlas] failed to create SDF atlas texture");
            }
        } else if (sdf_dirty_) {
            sync_sdf_gpu_(ctx);
        }
        return sdf_gpu_texture_;
    }

    void FontAtlas::ensure_glyphs(std::string_view text_utf8, float display_px, RenderContext2* ctx) {
        bool added_any = false;
        size_t i = 0;
        while (i < text_utf8.size()) {
            uint32_t cp = internal::utf8_decode(text_utf8, i);
            if (ensure_glyph(cp, display_px)) {
                added_any = true;
            }
        }
        if (added_any && ctx != nullptr) {
            if (is_sdf_size(display_px)) {
                sync_sdf_gpu_(ctx);
            } else {
                sync_gpu_(ctx);
            }
        }
    }

    // ---------------------------------------------------------------------------
    // Measurement
    // ---------------------------------------------------------------------------

    FontAtlas::Size2f FontAtlas::measure_text(std::string_view text_utf8, float display_px) const {
        Size2f out{};
        if (text_utf8.empty())
            return out;

        if (is_sdf_size(display_px)) {
            const float s = display_px / static_cast<float>(sdf_reference_px_);
            size_t i = 0;
            float width = 0.0f;
            while (i < text_utf8.size()) {
                uint32_t cp = internal::utf8_decode(text_utf8, i);
                auto it = sdf_glyphs_.find(cp);
                if (it != sdf_glyphs_.end()) {
                    width += it->second.advance_px * s;
                }
            }
            out.width = width;
            out.height = display_px;
            return out;
        }

        const int px_size = quantise_size_(display_px);
        size_t i = 0;
        float width = 0.0f;
        while (i < text_utf8.size()) {
            uint32_t cp = internal::utf8_decode(text_utf8, i);
            auto it = glyphs_.find(make_key_(cp, px_size));
            if (it != glyphs_.end()) {
                width += it->second.advance_px;
            }
        }
        out.width = width;
        out.height = display_px;
        return out;
    }

    std::optional<FontAtlas::GlyphInfo> FontAtlas::get_glyph(uint32_t codepoint, float display_px) const {
        if (is_sdf_size(display_px)) {
            auto it = sdf_glyphs_.find(codepoint);
            if (it == sdf_glyphs_.end())
                return std::nullopt;

            // SDF glyphs are stored with reference-size metrics. Scale to
            // display pixels on return. The caller must NOT further scale.
            GlyphInfo scaled;
            const float s = display_px / static_cast<float>(sdf_reference_px_);
            const auto& g = it->second;
            scaled.u0 = g.u0;
            scaled.v0 = g.v0;
            scaled.u1 = g.u1;
            scaled.v1 = g.v1;
            scaled.width_px = g.width_px * s;
            scaled.height_px = g.height_px * s;
            scaled.advance_px = g.advance_px * s;
            scaled.offset_x_px = g.offset_x_px * s;
            return scaled;
        }

        const int px_size = quantise_size_(display_px);
        auto it = glyphs_.find(make_key_(codepoint, px_size));
        if (it == glyphs_.end())
            return std::nullopt;
        return it->second;
    }

    // ---------------------------------------------------------------------------
    // Size-aware metrics
    // ---------------------------------------------------------------------------

    int FontAtlas::ascent_px(float display_px) const {
        return metrics_for_(quantise_size_(display_px)).ascent_px;
    }

    int FontAtlas::descent_px(float display_px) const {
        return metrics_for_(quantise_size_(display_px)).descent_px;
    }

    int FontAtlas::line_height_px(float display_px) const {
        return metrics_for_(quantise_size_(display_px)).line_height;
    }

    // ---------------------------------------------------------------------------
    // GPU upload
    // ---------------------------------------------------------------------------

    void FontAtlas::ensure_gpu_device_(IRenderDevice& device) {
        if (gpu_device_ == &device && !gpu_device_lifetime_.expired()) {
            return;
        }

        // Bitmap and SDF handles are one device-owned cache. A device switch
        // invalidates both representations before either upload path can use a
        // numerically identical handle minted by another device.
        release_gpu();
        gpu_device_ = &device;
        gpu_device_lifetime_ = device.lifetime_token();
    }

    TextureHandle FontAtlas::ensure_texture(RenderContext2* ctx) {
        if (!ctx)
            return TextureHandle{};

        const bool profile = tc_profiler_enabled();

        IRenderDevice& device = ctx->device();
        if (gpu_device_ != &device || gpu_device_lifetime_.expired()) {
            if (profile)
                tc_profiler_begin_section("atlas.device_swap");
            ensure_gpu_device_(device);
            if (profile)
                tc_profiler_end_section();
        }

        if (gpu_texture_.id == 0) {
            if (profile)
                tc_profiler_begin_section("atlas.create+upload");
            TextureDesc desc{};
            desc.width = static_cast<uint32_t>(atlas_w_);
            desc.height = static_cast<uint32_t>(atlas_h_);
            desc.mip_levels = 1;
            desc.sample_count = 1;
            desc.format = PixelFormat::R8_UNorm;
            desc.usage = TextureUsage::Sampled | TextureUsage::CopyDst;
            gpu_texture_ = device.create_texture(desc);
            if (gpu_texture_.id != 0) {
                device.upload_texture(gpu_texture_, std::span<const uint8_t>(atlas_.data(), atlas_.size()));
                dirty_ = {};
            } else {
                tc_log(TC_LOG_ERROR, "[FontAtlas] failed to create bitmap atlas texture");
            }
            if (profile)
                tc_profiler_end_section();
        } else if (!dirty_.empty()) {
            if (profile)
                tc_profiler_begin_section("atlas.reupload");
            sync_gpu_(ctx);
            if (profile)
                tc_profiler_end_section();
        }
        return gpu_texture_;
    }

    void FontAtlas::sync_gpu_(RenderContext2* ctx) {
        if (!ctx)
            return;
        IRenderDevice& device = ctx->device();
        ensure_gpu_device_(device);
        if (gpu_texture_.id == 0 || dirty_.empty())
            return;
        const int width = dirty_.right - dirty_.left;
        const int height = dirty_.bottom - dirty_.top;
        const auto* start = atlas_.data() + static_cast<size_t>(dirty_.top) * atlas_w_ + dirty_.left;
        const size_t size = static_cast<size_t>(width) * height;
        std::vector<uint8_t> packed;
        if (width != atlas_w_) {
            packed.resize(size);
            for (int row = 0; row < height; ++row) {
                std::memcpy(packed.data() + static_cast<size_t>(row) * width,
                            start + static_cast<size_t>(row) * atlas_w_, width);
            }
            start = packed.data();
        }
        device.upload_texture_region(gpu_texture_, dirty_.left, dirty_.top, width, height, {start, size});
        dirty_ = {};
    }

    void FontAtlas::release_gpu() {
        // Isolated devices are just as valid as the process-global interop
        // device. The weak token lets us release their resources while they
        // are alive and safely drop stale handles after they are destroyed.
        if (gpu_device_ != nullptr) {
            const std::shared_ptr<const void> lifetime = gpu_device_lifetime_.lock();
            if (lifetime) {
                if (gpu_texture_.id != 0) {
                    gpu_device_->destroy(gpu_texture_);
                }
                if (sdf_gpu_texture_.id != 0) {
                    gpu_device_->destroy(sdf_gpu_texture_);
                }
            }
        }
        gpu_texture_ = TextureHandle{};
        sdf_gpu_texture_ = TextureHandle{};
        gpu_device_ = nullptr;
        gpu_device_lifetime_.reset();
        // CPU atlas + glyphs stay — the caller may re-ensure on a new
        // context without paying the rasterisation cost again.
        dirty_ = {};
        sdf_dirty_ = true;
    }

} // namespace tgfx
