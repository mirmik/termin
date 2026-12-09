#pragma once

#include <optional>
#include <stdexcept>
#include <tgfx/tgfx_material_handle.hpp>

namespace termin {

    // A phase is a slot in its owning material. A material reload can replace
    // or remove that slot, and a registry shutdown invalidates the handle.
    struct TcMaterialPhaseRef {
        TcMaterial material;
        size_t index;

        static std::optional<TcMaterialPhaseRef> from_phase(const tc_material_phase* phase) {
            if (!phase)
                return std::nullopt;
            tc_material_handle handle;
            size_t index;
            if (!tc_material_find_phase_ref(phase, &handle, &index)) {
                tc_log_error("[TcMaterialPhase] phase has no registered owner");
                throw std::runtime_error("material phase has no registered owner");
            }
            return TcMaterialPhaseRef{TcMaterial(handle), index};
        }

        tc_material_phase& value() const {
            if (tc_material_phase* phase = material.get_phase(index))
                return *phase;
            tc_log_error("[TcMaterialPhase] phase %zu is no longer available", index);
            throw std::runtime_error("material phase is no longer available");
        }
    };

} // namespace termin
