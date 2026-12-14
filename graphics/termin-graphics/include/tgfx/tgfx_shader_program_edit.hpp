#pragma once

#include <tgfx/tgfx_shader_program_handle.hpp>

#include <memory>
#include <string>
#include <vector>

namespace termin {

    // The graphics binding prepares the metadata and the material parser fills
    // the private shaders. Both use the same transaction, including on errors.
    class TcShaderProgramEdit {
        TcShaderProgram owner_;
        std::unique_ptr<tc_shader_program_edit, decltype(&tc_shader_program_edit_discard)> edit_;

    public:
        std::string name;
        std::string source_path;
        std::vector<std::string> marks;

        TcShaderProgramEdit(const TcShaderProgram& owner, uint32_t expected,
                            const tc_shader_program_payload_desc& desc, std::vector<std::string> phase_marks)
            : owner_(owner),
              edit_(owner.is_pinned() ? nullptr : tc_shader_program_edit_begin(owner.handle, expected, &desc),
                    tc_shader_program_edit_discard),
              name(desc.name ? desc.name : ""),
              source_path(desc.source_path ? desc.source_path : ""),
              marks(std::move(phase_marks)) {}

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
