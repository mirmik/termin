#pragma once

#include <optional>
#include <string_view>
#include <tgfx/resources/tc_material.h>

namespace termin::detail {

    // A fullscreen pass may override texel sizes for its graph inputs. Keep
    // the authored phase and its symbolic texture sources alive through draw.
    class MaterialPassParameters {
        const tc_material_phase& authored_;
        std::optional<tc_material_phase> local_;

    public:
        explicit MaterialPassParameters(const tc_material_phase& authored) : authored_(authored) {}

        const tc_material_phase& phase() const& { return local_ ? *local_ : authored_; }
        const tc_material_phase& phase() const&& = delete;

        // A graph-provided input supersedes the authored texture for this
        // draw. Its unused fallback must not trigger lazy loading or upload.
        void override_texture(std::string_view uniform) {
            if (authored_.texture_count > TC_MATERIAL_MAX_TEXTURES)
                return;
            for (size_t i = 0; i < authored_.texture_count; ++i) {
                if (uniform != authored_.textures[i].name)
                    continue;
                if (!local_)
                    local_.emplace(authored_);
                local_->textures[i].texture = tc_texture_handle_invalid();
            }
        }

        bool set_texel_size(const char* uniform, uint32_t width, uint32_t height) {
            if (!width || !height)
                return false;
            if (!local_)
                local_.emplace(authored_);
            const float size[] = {1.0f / static_cast<float>(width), 1.0f / static_cast<float>(height)};
            return tc_material_phase_set_uniform(&*local_, uniform, TC_UNIFORM_VEC2, size);
        }
    };

} // namespace termin::detail
