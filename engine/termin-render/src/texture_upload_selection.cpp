#include <termin/render/texture_upload_selection.hpp>

#include <stdexcept>
#include <string>
#include <tcbase/tc_log.h>
#include <tgfx/tgfx_resource_ref.hpp>

namespace termin {
    namespace {
        [[noreturn]] void missing(tc_graphics_resource ref, const tc_material_phase* phase, const char* slot) {
            char uuid[TC_UUID_SIZE]{};
            resource_uuid(ref, uuid);
            std::string message = ref.kind == TC_GRAPHICS_MATERIAL ? "Missing material " : "Missing texture ";
            message += std::string(uuid) + " (" + std::to_string(ref.handle.index) + "," +
                       std::to_string(ref.handle.generation) + ")";
            if (phase)
                message += std::string(" in material ") + phase->owner_version->header.uuid + " phase " +
                           phase->phase_mark + " slot " + slot;
            tc_log_error("[texture selection] %s", message.c_str());
            throw std::runtime_error(message);
        }

        void select_texture(TextureUploadSelection& result, tc_texture_handle handle,
                            const tc_material_phase* phase = nullptr, const char* slot = nullptr) {
            auto read = TcTextureRead::read(handle);
            if (read && tc_texture_is_gpu_first(read.get()))
                return;
            const auto* upload = read ? tc_texture_get_upload(read.get()) : nullptr;
            if (!upload || !upload->levels || !upload->count)
                missing({TC_GRAPHICS_TEXTURE, handle}, phase, slot);
            const auto key = tgfx::texture_image_key(*read.get());
            result.try_emplace(key, std::move(read));
        }
    } // namespace

    TextureUploadSelection collect_texture_uploads(std::span<const tc_graphics_resource> roots) {
        TextureUploadSelection result;
        for (auto ref : roots) {
            if (ref.kind == TC_GRAPHICS_TEXTURE) {
                select_texture(result, ref.handle);
                continue;
            }
            if (ref.kind != TC_GRAPHICS_MATERIAL)
                continue;
            const auto material = TcMaterialRead::read(ref.handle);
            if (!material)
                missing(ref, nullptr, nullptr);
            for (size_t p = 0; p < material->phase_count; ++p) {
                const auto& phase = material->phases[p];
                for (size_t i = 0; i < phase.texture_count; ++i) {
                    const auto& slot = phase.textures[i];
                    // Symbolic bindings replace even a populated default slot.
                    if (tc_texture_handle_is_invalid(slot.texture) ||
                        tc_material_find_texture_source(material.get(), slot.name))
                        continue;
                    select_texture(result, slot.texture, &phase, slot.name);
                }
            }
        }
        return result;
    }
} // namespace termin
