#pragma once

#include <optional>
#include <stdexcept>
#include <tgfx/tgfx_material_handle.hpp>

namespace termin {

    // Ordinary Python phases follow their slot across reloads. A phase taken
    // from a read-only snapshot holds only that version, even after shutdown.
    struct TcMaterialPhaseRef {
        TcMaterial material;
        size_t index;
        TcMaterialRead snapshot{};

        tc_material_handle handle() const {
            return snapshot ? snapshot->self_handle : material.handle;
        }

        uint32_t version() const {
            return snapshot ? snapshot->header.version : 0;
        }

        [[noreturn]] void unavailable() const {
            tc_log_error("[TcMaterialPhase] phase %zu is no longer available", index);
            throw std::runtime_error("material phase is no longer available");
        }

        TcMaterialRead read() const {
            auto held = snapshot ? snapshot : material.read_loaded();
            if (!held.get_phase(index))
                unavailable();
            return held;
        }

        bool set_uniform(const char* name, tc_uniform_type type, const void* value) const {
            if (snapshot)
                throw std::runtime_error("material snapshot is read-only");
            if (tc_material_set_uniform_in_place(material.handle, index, name, type, value))
                return true;
            auto held = material.read();
            if (!held.get_phase(index))
                unavailable();
            return false;
        }

        template <class Update> bool update(Update&& change) const {
            if (snapshot)
                throw std::runtime_error("material snapshot is read-only");
            auto draft = material.edit();
            auto* phase = draft.get_phase(index);
            if (!phase)
                unavailable();
            if (!change(phase))
                return false;
            if (!draft.commit())
                throw std::runtime_error("material phase changed before publication");
            return true;
        }
    };

} // namespace termin
