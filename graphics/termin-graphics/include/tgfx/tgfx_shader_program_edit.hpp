#pragma once

#include <tgfx/tgfx_shader_program_handle.hpp>

#include <memory>

namespace termin {

    // Keep the program and all private phase edits alive until commit or unwind.
    class TcShaderProgramEdit {
        TcShaderProgram owner_;
        std::unique_ptr<tc_shader_program_edit, decltype(&tc_shader_program_edit_discard)> edit_;

    public:
        TcShaderProgramEdit(const TcShaderProgram& owner, uint32_t expected,
                            const tc_shader_program_payload_desc& desc)
            : owner_(owner),
              edit_(owner.is_pinned() ? nullptr : tc_shader_program_edit_begin(owner.handle, expected, &desc),
                    tc_shader_program_edit_discard) {}

        explicit operator bool() const {
            return bool(edit_);
        }
        tc_shader* phase(uint32_t index) & {
            return edit_ ? tc_shader_program_edit_phase(edit_.get(), index) : nullptr;
        }
        [[nodiscard]] bool commit() {
            if (!edit_ || !tc_shader_program_edit_commit(edit_.get()))
                return false;
            edit_.release();
            return true;
        }
    };

} // namespace termin
