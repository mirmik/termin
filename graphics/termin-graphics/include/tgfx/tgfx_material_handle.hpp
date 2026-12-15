#pragma once

extern "C" {
#include "tcbase/tc_value.h"
#include "tgfx/resources/tc_material.h"
#include "tgfx/resources/tc_material_registry.h"
#include "tgfx/resources/tc_shader_registry.h"
#include "tgfx/resources/tc_texture_registry.h"
}

#include <algorithm>
#include <cstring>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <tcbase/tc_log.h>
#include <tcbase/tc_string.h>
#include <termin/geom/color.hpp>
#include <termin/geom/mat44.hpp>
#include <termin/geom/vec3.hpp>
#include <termin/geom/vec4.hpp>
#include <tgfx/detail/tc_material_texture.h>
#include <tgfx/detail/tgfx_fixed_string.hpp>
#include <tgfx/tgfx_shader_handle.hpp>
#include <tgfx/tgfx_texture_handle.hpp>

namespace termin {

    struct TcMaterialPhaseFromSourcesInfo {
        TcShaderCreateInfo shader;
        std::string phase_mark = "opaque";
        int priority = 0;
        tc_render_state state = tc_render_state_opaque();
    };

    class TcMaterialRead {
        friend class TcMaterialEdit;
        const tc_material* data_ = nullptr;
        explicit TcMaterialRead(const tc_material* data)
            : data_(data) {}

    public:
        TcMaterialRead() = default;
        static TcMaterialRead read(tc_material_handle h) {
            return TcMaterialRead(tc_material_read(h));
        }
        static TcMaterialRead read_loaded(tc_material_handle h) {
            return TcMaterialRead(tc_material_read_loaded(h));
        }
        static TcMaterialRead read_for_frame(tc_material_handle h) {
            return TcMaterialRead(tc_material_read_for_frame(h));
        }
        static TcMaterialRead retain(const tc_material* data) {
            return TcMaterialRead(tc_material_read_retain(data));
        }
        TcMaterialRead(const TcMaterialRead& other)
            : data_(tc_material_read_retain(other.data_)) {}
        TcMaterialRead(TcMaterialRead&& other) noexcept
            : data_(std::exchange(other.data_, nullptr)) {}
        TcMaterialRead& operator=(TcMaterialRead other) noexcept {
            std::swap(data_, other.data_);
            return *this;
        }
        ~TcMaterialRead() {
            if (data_)
                tc_material_read_release(data_);
        }
        explicit operator bool() const {
            return data_ != nullptr;
        }
        const tc_material* get() const& {
            return data_;
        }
        const tc_material* get() const&& = delete;
        const tc_material* operator->() const& {
            return data_;
        }
        const tc_material* operator->() const&& = delete;
        const tc_material& operator*() const& {
            return *data_;
        }
        const tc_material& operator*() const&& = delete;
        const tc_material_phase* get_phase(size_t i) const& {
            return data_ && i < data_->phase_count ? &data_->phases[i] : nullptr;
        }
        const tc_material_phase* get_phase(size_t) const&& = delete;
        const tc_material_phase* default_phase() const& {
            return get_phase(0);
        }
        const tc_material_phase* default_phase() const&& = delete;
        const tc_material_phase* find_phase(const char* mark) const& {
            return tc_material_find_phase(data_, mark);
        }
        const tc_material_phase* find_phase(const char*) const&& = delete;
    };

    class TcMaterialEdit {
        tc_material* data_ = nullptr;

    public:
        explicit TcMaterialEdit(tc_material_handle h)
            : data_(tc_material_edit_begin(h)) {}
        TcMaterialEdit(tc_material_handle h, uint32_t expected)
            : data_(tc_material_edit_empty(h, expected)) {}
        TcMaterialEdit(const TcMaterialEdit&) = delete;
        TcMaterialEdit& operator=(const TcMaterialEdit&) = delete;
        TcMaterialEdit(TcMaterialEdit&& other) noexcept
            : data_(std::exchange(other.data_, nullptr)) {}
        ~TcMaterialEdit() {
            if (data_)
                tc_material_edit_discard(data_);
        }
        explicit operator bool() const {
            return data_ != nullptr;
        }
        tc_material* get() & {
            return data_;
        }
        tc_material* operator->() & {
            return data_;
        }
        tc_material& operator*() & {
            return *data_;
        }
        tc_material_phase* get_phase(size_t i) & {
            return data_ && i < data_->phase_count ? &data_->phases[i] : nullptr;
        }
        tc_material_phase* default_phase() & {
            return get_phase(0);
        }
        tc_material_phase* find_phase(const char* mark) & {
            const auto* phase = tc_material_find_phase(data_, mark);
            return phase ? get_phase(phase->owner_phase_index) : nullptr;
        }
        tc_material_phase* add_phase(tc_shader_handle shader, const char* mark = "opaque", int priority = 0) & {
            return tc_material_add_phase(data_, shader, mark, priority);
        }
        tc_material_phase* add_phase(const TcShader& shader, const char* mark = "opaque", int priority = 0) & {
            return add_phase(shader.handle, mark, priority);
        }
        tc_material_phase* add_phase_from_sources(const TcMaterialPhaseFromSourcesInfo& info) & {
            if (!tc_phase_name_is_valid(info.phase_mark.data(), info.phase_mark.size())) {
                tc_log_error("Invalid material phase name (maximum %d ASCII characters)", TC_PHASE_MARK_MAX - 1);
                return nullptr;
            }
            TcShader shader = TcShader::from_sources(info.shader);
            if (!shader.is_valid())
                return nullptr;
            auto* phase = add_phase(shader, info.phase_mark.c_str(), info.priority);
            if (phase)
                phase->state = info.state;
            return phase;
        }
        [[nodiscard]] bool commit() {
            if (!data_ || !tc_material_edit_commit(data_))
                return false;
            data_ = nullptr;
            return true;
        }
        [[nodiscard]] TcMaterialRead commit_read() {
            TcMaterialRead held(tc_material_edit_commit_read(data_));
            if (held)
                data_ = nullptr;
            return held;
        }
    };

    class TcMaterial {
    public:
        tc_material_handle handle = tc_material_handle_invalid();

        TcMaterial() = default;
        explicit TcMaterial(tc_material_handle h) {
            if (tc_material_acquire(h))
                handle = h;
        }
        static TcMaterial adopt(tc_material_handle h) {
            TcMaterial result;
            result.handle = h;
            return result;
        }
        TcMaterial(const TcMaterial& other)
            : TcMaterial(other.handle) {}
        TcMaterial(TcMaterial&& other) noexcept
            : handle(std::exchange(other.handle, tc_material_handle_invalid())) {}
        TcMaterial& operator=(TcMaterial other) noexcept {
            std::swap(handle, other.handle);
            return *this;
        }
        ~TcMaterial() {
            if (!tc_material_handle_is_invalid(handle))
                tc_material_release(handle);
        }
        [[nodiscard]] TcMaterialRead read() const {
            return TcMaterialRead::read(handle);
        }
        [[nodiscard]] TcMaterialRead read_loaded() const {
            return TcMaterialRead::read_loaded(handle);
        }
        [[nodiscard]] TcMaterialRead read_for_frame() const {
            return TcMaterialRead::read_for_frame(handle);
        }
        [[nodiscard]] TcMaterialEdit edit() const {
            return TcMaterialEdit(handle);
        }

        [[nodiscard]] TcMaterialEdit edit_empty(uint32_t expected) const {
            return TcMaterialEdit(handle, expected);
        }
        bool ensure_loaded() const {
            return tc_material_ensure_loaded(handle);
        }
        bool is_valid() const {
            return tc_material_is_valid(handle);
        }
        bool is_loaded() const {
            return tc_material_is_loaded(handle);
        }
        const char* uuid() const {
            auto* value = tc_material_get_uuid_str(handle);
            return value ? value : "";
        }
        const char* name() const {
            auto* value = tc_material_get_name_str(handle);
            return value ? value : "";
        }
        uint32_t version() const {
            return tc_material_version(handle);
        }
        bool replace_content(const TcMaterial& source, uint32_t expected) {
            return tc_material_replace_content(handle, expected, source.handle);
        }

        void set_name(const char* new_name) {
            if (!tc_material_set_name(handle, new_name))
                tc_log_error("TcMaterial: failed to set name");
        }

        void bump_version() {
            auto draft = edit();
            if (draft && !draft.commit())
                tc_log_error("TcMaterial: failed to advance version");
        }

        std::string shader_name() const {
            auto m = read_loaded();
            return m ? m->shader_name : "";
        }

        void set_shader_name(const char* shader) {
            auto draft = edit();
            if (draft) {
                detail::copy_c_string_truncated(draft->shader_name, shader);
                if (!draft.commit())
                    tc_log_error("TcMaterial: failed to update shader name");
            }
        }

        std::string shader_program_uuid() const {
            auto m = read_loaded();
            return m ? m->shader_program_uuid : "";
        }

        uint32_t shader_program_version() const {
            auto m = read_loaded();
            return m ? m->shader_program_version : 0;
        }

        void set_shader_program_dependency(const char* uuid, uint32_t version) {
            auto draft = edit();
            if (!draft)
                return;
            detail::copy_c_string_truncated(draft->shader_program_uuid, uuid);
            draft->shader_program_version = version;
            if (!draft.commit())
                tc_log_error("TcMaterial: failed to set shader program");
        }

        std::string source_path() const {
            auto m = read();
            return m && m->source_path ? m->source_path : "";
        }

        void set_source_path(const char* path) {
            auto draft = edit();
            if (draft) {
                draft->source_path = path && *path ? path : nullptr;
                if (!draft.commit())
                    tc_log_error("TcMaterial: failed to set source path");
            }
        }

        size_t phase_count() const {
            auto m = read_loaded();
            return m ? m->phase_count : 0;
        }

        void clear_phases() {
            auto draft = edit();
            if (!draft)
                return;
            while (draft->phase_count)
                tc_material_remove_phase(draft.get(), draft->phase_count - 1);
            if (!draft.commit())
                tc_log_error("TcMaterial: failed to clear phases");
        }

        bool set_uniform_srgb_color(const char* name, SrgbColor value) {
            const tc_srgb_color color{value.r, value.g, value.b, value.a};
            return set_uniform(name, TC_UNIFORM_SRGB_COLOR, &color);
        }

        bool set_uniform_linear_color(const char* name, LinearColor value) {
            const tc_linear_color color{value.r, value.g, value.b, value.a};
            return set_uniform(name, TC_UNIFORM_LINEAR_COLOR, &color);
        }

        std::optional<SrgbColor> uniform_srgb_color(const char* name) const {
            auto m = read_loaded();
            tc_srgb_color value{};
            if (m && tc_material_get_srgb_color(m.get(), name, &value))
                return SrgbColor{value.r, value.g, value.b, value.a};
            return std::nullopt;
        }
        std::optional<LinearColor> uniform_linear_color(const char* name) const {
            auto m = read_loaded();
            tc_linear_color value{};
            if (m && tc_material_get_linear_color(m.get(), name, &value))
                return LinearColor{value.r, value.g, value.b, value.a};
            return std::nullopt;
        }

        // Live writes are visible to retained reads. Serialize with rendering and edits.
        bool set_uniform(const char* name, tc_uniform_type type, const void* value) {
            return tc_material_set_uniform_in_place(handle, TC_MATERIAL_ALL_PHASES, name, type, value);
        }
        bool set_uniform_float(const char* name, float value) {
            return set_uniform(name, TC_UNIFORM_FLOAT, &value);
        }
        bool set_uniform_bool(const char* name, bool value) {
            const int v = value ? 1 : 0;
            return set_uniform(name, TC_UNIFORM_BOOL, &v);
        }
        bool set_uniform_int(const char* name, int value) {
            return set_uniform(name, TC_UNIFORM_INT, &value);
        }
        bool set_uniform_vec3(const char* name, const Vec3& v) {
            const float value[] = {float(v.x), float(v.y), float(v.z)};
            return set_uniform(name, TC_UNIFORM_VEC3, value);
        }
        bool set_uniform_vec4(const char* name, const Vec4& v) {
            const float value[] = {float(v.x), float(v.y), float(v.z), float(v.w)};
            return set_uniform(name, TC_UNIFORM_VEC4, value);
        }
        bool set_uniform_mat4(const char* name, const Mat44f& mat) {
            return set_uniform(name, TC_UNIFORM_MAT4, mat.data);
        }
        size_t set_texture(const char* name, const TcTexture& tex) {
            if (tex.is_pinned()) {
                tc_log_error("TcMaterial::set_texture: a material binding requires a texture record");
                return 0;
            }
            return set_texture(name, tex.handle);
        }
        size_t set_texture(const char* name, tc_texture_handle tex_handle) {
            if (auto held = read(); tc_material_texture_unchanged(held.get(), name, tex_handle))
                return held->phase_count;
            auto draft = edit();
            size_t updated = tc_material_set_texture(draft.get(), name, tex_handle);
            return updated && draft.commit() ? updated : 0;
        }
        bool
        set_texture_source(const char* uniform_name, const char* kind, const char* source_name, const char* channel) {
            auto draft = edit();
            return draft && tc_material_set_texture_source(draft.get(), uniform_name, kind, source_name, channel) &&
                   draft.commit();
        }
        bool clear_texture_source(const char* uniform_name) {
            auto draft = edit();
            return draft && tc_material_clear_texture_source(draft.get(), uniform_name) && draft.commit();
        }
        std::string active_phase_mark() const {
            auto m = read_loaded();
            return m ? m->active_phase_mark : "";
        }
        bool set_active_phase_mark(const char* mark) {
            const size_t length = mark ? std::strlen(mark) : 0;
            if (length && !tc_phase_name_is_valid(mark, length)) {
                tc_log_error("TcMaterial: invalid active phase name (maximum %d ASCII characters)", TC_PHASE_MARK_MAX - 1);
                return false;
            }
            auto draft = edit();
            if (!draft)
                return false;
            std::memcpy(draft->active_phase_mark, mark ? mark : "", length + 1);
            if (!draft.commit()) {
                tc_log_error("TcMaterial: failed to set active mark");
                return false;
            }
            return true;
        }

        std::vector<std::string> get_phase_names() const {
            std::vector<std::string> names;
            auto m = read_loaded();
            if (!m)
                return names;

            for (size_t i = 0; i < m->phase_count; i++) {
                std::string name = m->phases[i].phase_mark;
                if (std::find(names.begin(), names.end(), name) == names.end()) {
                    names.push_back(name);
                }
            }
            return names;
        }

        TcShader get_phase_shader(size_t phase_index) const {
            auto m = read_loaded();
            if (!m || phase_index >= m->phase_count)
                return TcShader();
            return TcShader(m->phases[phase_index].shader);
        }

        tc_render_state get_phase_render_state(size_t phase_index) const {
            auto m = read_loaded();
            if (!m || phase_index >= m->phase_count)
                return tc_render_state_opaque();
            return m->phases[phase_index].state;
        }

        tc_value serialize_to_value() const {
            tc_value d = tc_value_dict_new();
            if (!is_valid()) {
                tc_value_dict_set(&d, "type", tc_value_string("none"));
                return d;
            }
            tc_value_dict_set(&d, "uuid", tc_value_string(uuid()));
            tc_value_dict_set(&d, "name", tc_value_string(name()));
            tc_value_dict_set(&d, "type", tc_value_string("uuid"));
            tc_value_dict_set(&d, "kind", tc_value_string("tc_material"));
            return d;
        }

        void deserialize_from(const tc_value* data, void* = nullptr) {
            const char* mat_name = nullptr;
            if (data && data->type == TC_VALUE_STRING) {
                mat_name = data->data.s;
            } else if (data && data->type == TC_VALUE_DICT) {
                const tc_value* name_val = tc_value_dict_get(const_cast<tc_value*>(data), "name");
                if (name_val && name_val->type == TC_VALUE_STRING)
                    mat_name = name_val->data.s;
                const tc_value* uuid_val = tc_value_dict_get(const_cast<tc_value*>(data), "uuid");
                if (uuid_val && uuid_val->type == TC_VALUE_STRING && uuid_val->data.s && uuid_val->data.s[0]) {
                    TcMaterial existing = from_uuid(uuid_val->data.s);
                    *this = existing.is_valid() ? std::move(existing)
                                                : adopt(tc_material_declare(uuid_val->data.s, mat_name));
                    return;
                }
            }

            tc_material_handle h = tc_material_handle_invalid();
            if (mat_name && *mat_name && strcmp(mat_name, "(None)") != 0) {
                h = tc_material_find_by_name(mat_name);
                if (tc_material_handle_is_invalid(h))
                    tc_log_error("[TcMaterial] Material '%s' not found", mat_name);
            }
            *this = TcMaterial(h);
        }

        static TcMaterial from_uuid(const std::string& uuid) {
            tc_material_handle h = tc_material_find(uuid.c_str());
            if (tc_material_handle_is_invalid(h)) {
                return TcMaterial();
            }
            return TcMaterial(h);
        }

        static TcMaterial from_name(const std::string& name) {
            tc_material_handle h = tc_material_find_by_name(name.c_str());
            if (tc_material_handle_is_invalid(h)) {
                return TcMaterial();
            }
            return TcMaterial(h);
        }

        static TcMaterial get_or_create(const std::string& uuid, const std::string& name) {
            tc_material_handle h = tc_material_get_or_create(uuid.c_str(), name.c_str());
            if (tc_material_handle_is_invalid(h)) {
                return TcMaterial();
            }
            return adopt(h);
        }

        static TcMaterial create(const std::string& name, const std::string& uuid_hint = "") {
            if (name.empty()) {
                tc_log_error("[TcMaterial::create] name is required");
                return TcMaterial();
            }
            const char* uuid = uuid_hint.empty() ? nullptr : uuid_hint.c_str();
            tc_material_handle h = tc_material_create(uuid, name.c_str());
            if (tc_material_handle_is_invalid(h)) {
                return TcMaterial();
            }
            return adopt(h);
        }

        static TcMaterial copy(const TcMaterial& src, const std::string& new_uuid = "") {
            const char* uuid = new_uuid.empty() ? nullptr : new_uuid.c_str();
            tc_material_handle h = tc_material_copy(src.handle, uuid);
            if (tc_material_handle_is_invalid(h)) {
                return TcMaterial();
            }
            return adopt(h);
        }
    };

} // namespace termin
