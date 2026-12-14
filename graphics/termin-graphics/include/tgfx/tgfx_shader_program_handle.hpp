#pragma once
extern "C" {
#include <tcbase/tc_string.h>
#include <tgfx/resources/tc_shader_program_registry.h>
}
#include <string>
#include <utility>
namespace termin {
    class TcShaderProgramRead {
        const tc_shader_program* data_ = nullptr;
        explicit TcShaderProgramRead(const tc_shader_program* shader)
            : data_(shader) {}

    public:
        TcShaderProgramRead() = default;
        static TcShaderProgramRead read(tc_shader_program_handle h) {
            return TcShaderProgramRead(tc_shader_program_read(h));
        }
        static TcShaderProgramRead retain(const tc_shader_program* data) {
            return TcShaderProgramRead(tc_shader_program_read_retain(data));
        }
        TcShaderProgramRead(const TcShaderProgramRead& other)
            : data_(tc_shader_program_read_retain(other.data_)) {}
        TcShaderProgramRead(TcShaderProgramRead&& other) noexcept
            : data_(std::exchange(other.data_, nullptr)) {}
        TcShaderProgramRead& operator=(TcShaderProgramRead other) noexcept {
            std::swap(data_, other.data_);
            return *this;
        }
        ~TcShaderProgramRead() {
            if (data_)
                tc_shader_program_read_release(data_);
        }
        explicit operator bool() const {
            return data_ != nullptr;
        }
        const tc_shader_program* get() const& {
            return data_;
        }
        const tc_shader_program* get() const&& = delete;
        const tc_shader_program* operator->() const& {
            return data_;
        }
        const tc_shader_program* operator->() const&& = delete;
        const tc_shader_program& operator*() const& {
            return *data_;
        }
        const tc_shader_program& operator*() const&& = delete;
        tc_shader_program_handle handle() const {
            return data_ ? data_->self_handle : tc_shader_program_handle_invalid();
        }
    };
    // Ordinary owners follow the record. A frozen selection is read-only and
    // also works when its source record no longer exists.
    class TcShaderProgram {
        TcShaderProgramRead fixed_;
        bool owner_ = false;

    public:
        tc_shader_program_handle handle = tc_shader_program_handle_invalid();
        TcShaderProgram() = default;
        explicit TcShaderProgram(tc_shader_program_handle h)
            : owner_(tc_shader_program_acquire(h)),
              handle(owner_ ? h : tc_shader_program_handle_invalid()) {}
        static TcShaderProgram adopt(tc_shader_program_handle h) {
            TcShaderProgram result;
            result.handle = h;
            result.owner_ = !tc_shader_program_handle_is_invalid(h);
            return result;
        }
        static TcShaderProgram snapshot(const tc_shader_program* data) {
            TcShaderProgram result;
            result.fixed_ = TcShaderProgramRead::retain(data);
            result.handle = result.fixed_.handle();
            return result;
        }
        TcShaderProgram pinned() const {
            auto data = read();
            return snapshot(data.get());
        }
        bool is_pinned() const {
            return bool(fixed_);
        }
        TcShaderProgram(const TcShaderProgram& other)
            : fixed_(other.fixed_),
              owner_(other.owner_ && tc_shader_program_acquire(other.handle)),
              handle(owner_ || fixed_ ? other.handle : tc_shader_program_handle_invalid()) {}
        TcShaderProgram(TcShaderProgram&& other) noexcept
            : fixed_(std::move(other.fixed_)),
              owner_(std::exchange(other.owner_, false)),
              handle(std::exchange(other.handle, tc_shader_program_handle_invalid())) {}
        TcShaderProgram& operator=(TcShaderProgram other) noexcept {
            std::swap(handle, other.handle);
            std::swap(owner_, other.owner_);
            std::swap(fixed_, other.fixed_);
            return *this;
        }
        ~TcShaderProgram() {
            if (owner_)
                tc_shader_program_release(handle);
        }
        [[nodiscard]] TcShaderProgramRead read() const {
            return fixed_ ? fixed_ : TcShaderProgramRead::read(handle);
        }
        bool is_valid() const {
            return fixed_ || tc_shader_program_is_valid(handle);
        }
        uint32_t version() const {
            return fixed_ ? fixed_->header.version : tc_shader_program_version(handle);
        }

        static TcShaderProgram declare(const std::string& uuid, const std::string& name) {
            return adopt(tc_shader_program_declare(uuid.c_str(), name.c_str()));
        }
        static TcShaderProgram find(const std::string& uuid) {
            return TcShaderProgram(tc_shader_program_find(uuid.c_str()));
        }
        const char* uuid() const {
            return fixed_ ? tc_intern_string(fixed_->header.uuid) : tc_shader_program_uuid(handle);
        }
        const char* name() const {
            return fixed_ ? tc_intern_string(fixed_->header.name) : tc_shader_program_name(handle);
        }
    };
} // namespace termin
