#pragma once

#include <optional>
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
