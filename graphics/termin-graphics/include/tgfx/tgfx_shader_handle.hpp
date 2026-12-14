#pragma once

// TcShader - RAII wrapper with handle-based access to tc_shader.
// CPU-side shader resource only — all GPU operations live in tgfx2.

extern "C" {
#include <tcbase/tc_log.h>
#include <tcbase/tc_string.h>
#include <tgfx/resources/tc_shader.h>
#include <tgfx/resources/tc_shader_registry.h>
}

#include <cstring>
#include <optional>
#include <string>
#include <utility>

namespace termin {

    struct TcShaderSources {
        std::string vertex;
        std::string fragment;
        std::string geometry;
        std::string name;
        std::string source_path;
        std::string vertex_entry;
        std::string fragment_entry;
        std::string geometry_entry;

        tc_shader_source_desc to_c_desc() const {
            return {vertex.c_str(),
                    fragment.c_str(),
                    geometry.empty() ? nullptr : geometry.c_str(),
                    name.empty() ? nullptr : name.c_str(),
                    source_path.empty() ? nullptr : source_path.c_str(),
                    vertex_entry.empty() ? nullptr : vertex_entry.c_str(),
                    fragment_entry.empty() ? nullptr : fragment_entry.c_str(),
                    geometry_entry.empty() ? nullptr : geometry_entry.c_str()};
        }
    };

    struct TcShaderCreateInfo {
        TcShaderSources sources;
        std::string uuid;
        tc_shader_language language = TC_SHADER_LANGUAGE_UNSPECIFIED;
        tc_shader_artifact_policy artifact_policy = TC_SHADER_ARTIFACT_OPTIONAL;
        // Optional authored ABI contract. The descriptor and every array it
        // references only need to remain alive for the duration of from_sources();
        // the shader registry takes an owned copy.
        const tc_shader_contract_desc* declared_contract = nullptr;
        const tc_shader_surface_producer_desc* surface_producer = nullptr;

        tc_shader_create_desc to_c_desc() const {
            return {sources.to_c_desc(),
                    uuid.empty() ? nullptr : uuid.c_str(),
                    language,
                    artifact_policy,
                    surface_producer,
                    declared_contract};
        }
    };

    class TcShaderRead {
        friend class TcShaderEdit;
        const tc_shader* data_ = nullptr;
        explicit TcShaderRead(const tc_shader* shader)
            : data_(shader) {}

    public:
        TcShaderRead() = default;
        static TcShaderRead read(tc_shader_handle h) {
            return TcShaderRead(tc_shader_read(h));
        }
        static TcShaderRead retain(const tc_shader* data) {
            return TcShaderRead(tc_shader_read_retain(data));
        }
        TcShaderRead(const TcShaderRead& other)
            : data_(tc_shader_read_retain(other.data_)) {}
        TcShaderRead(TcShaderRead&& other) noexcept
            : data_(std::exchange(other.data_, nullptr)) {}
        TcShaderRead& operator=(TcShaderRead other) noexcept {
            std::swap(data_, other.data_);
            return *this;
        }
        ~TcShaderRead() {
            if (data_)
                tc_shader_read_release(data_);
        }
        explicit operator bool() const {
            return data_ != nullptr;
        }
        const tc_shader* get() const& {
            return data_;
        }
        const tc_shader* get() const&& = delete;
        const tc_shader* operator->() const& {
            return data_;
        }
        const tc_shader* operator->() const&& = delete;
        const tc_shader& operator*() const& {
            return *data_;
        }
        const tc_shader& operator*() const&& = delete;
        tc_shader_handle handle() const {
            return data_ ? tc_shader_handle{data_->pool_index, data_->pool_generation} : tc_shader_handle_invalid();
        }
    };
    class TcShaderEdit {
        tc_shader* data_ = nullptr;

    public:
        explicit TcShaderEdit(tc_shader_handle h)
            : data_(tc_shader_edit_begin(h)) {}
        TcShaderEdit(tc_shader_handle h, uint32_t expected)
            : data_(tc_shader_edit_empty(h, expected)) {}
        TcShaderEdit(const TcShaderEdit&) = delete;
        TcShaderEdit& operator=(const TcShaderEdit&) = delete;
        TcShaderEdit(TcShaderEdit&& other) noexcept
            : data_(std::exchange(other.data_, nullptr)) {}
        ~TcShaderEdit() {
            if (data_)
                tc_shader_edit_discard(data_);
        }
        explicit operator bool() const {
            return data_ != nullptr;
        }
        tc_shader* get() & {
            return data_;
        }
        tc_shader* operator->() & {
            return data_;
        }
        tc_shader& operator*() & {
            return *data_;
        }
        [[nodiscard]] tc_shader* release() {
            return std::exchange(data_, nullptr);
        }
        bool set_desc(const tc_shader_create_desc& desc) {
            return tc_shader_edit_set_desc(data_, &desc);
        }
        [[nodiscard]] bool commit() {
            if (!data_ || !tc_shader_edit_commit(data_))
                return false;
            data_ = nullptr;
            return true;
        }
        [[nodiscard]] TcShaderRead commit_detached() {
            TcShaderRead r(tc_shader_edit_commit_detached(data_));
            if (r)
                data_ = nullptr;
            return r;
        }
        [[nodiscard]] TcShaderRead commit_variant(const tc_shader* source) {
            TcShaderRead r(tc_shader_edit_commit_variant(data_, source));
            if (r)
                data_ = nullptr;
            return r;
        }
        [[nodiscard]] TcShaderRead commit_read() {
            TcShaderRead r(tc_shader_edit_commit_read(data_));
            if (r)
                data_ = nullptr;
            return r;
        }
    };

    // Ordinary owners follow the record. A frozen selection is read-only and
    // also works when its source record no longer exists.
    class TcShader {
        TcShaderRead fixed_;
        bool owner_ = false;

    public:
        tc_shader_handle handle = tc_shader_handle_invalid();
        TcShader() = default;
        explicit TcShader(tc_shader_handle h)
            : owner_(tc_shader_acquire(h)),
              handle(owner_ ? h : tc_shader_handle_invalid()) {}
        static TcShader adopt(tc_shader_handle h) {
            TcShader result;
            result.handle = h;
            result.owner_ = !tc_shader_handle_is_invalid(h);
            return result;
        }
        static TcShader snapshot(const tc_shader* data) {
            TcShader result;
            result.fixed_ = TcShaderRead::retain(data);
            result.handle = result.fixed_.handle();
            return result;
        }
        TcShader pinned() const {
            auto data = read();
            return snapshot(data.get());
        }
        bool is_pinned() const {
            return bool(fixed_);
        }
        TcShader(const TcShader& other)
            : fixed_(other.fixed_),
              owner_(other.owner_ && tc_shader_acquire(other.handle)),
              handle(owner_ || fixed_ ? other.handle : tc_shader_handle_invalid()) {}
        TcShader(TcShader&& other) noexcept
            : fixed_(std::move(other.fixed_)),
              owner_(std::exchange(other.owner_, false)),
              handle(std::exchange(other.handle, tc_shader_handle_invalid())) {}
        TcShader& operator=(TcShader other) noexcept {
            std::swap(handle, other.handle);
            std::swap(owner_, other.owner_);
            std::swap(fixed_, other.fixed_);
            return *this;
        }
        ~TcShader() {
            if (owner_)
                tc_shader_release_handle(handle);
        }
        [[nodiscard]] TcShaderRead read() const {
            return fixed_ ? fixed_ : TcShaderRead::read(handle);
        }
        [[nodiscard]] TcShaderEdit edit() const {
            return TcShaderEdit(owner_ ? handle : tc_shader_handle_invalid());
        }
        [[nodiscard]] TcShaderEdit edit_empty(uint32_t expected) const {
            return TcShaderEdit(owner_ ? handle : tc_shader_handle_invalid(), expected);
        }
        bool is_valid() const {
            return fixed_ || tc_shader_is_valid(handle);
        }
        uint32_t version() const {
            return fixed_ ? fixed_->version : tc_shader_version(handle);
        }
        const char* uuid() const {
            auto s = read();
            return s ? tc_intern_string(s->uuid) : "";
        }
        const char* name() const {
            auto s = read();
            return s && s->name ? tc_intern_string(s->name) : "";
        }
        const char* source_path() const {
            auto s = read();
            return s && s->source_path ? tc_intern_string(s->source_path) : "";
        }
        const char* source_hash() const {
            auto s = read();
            return s ? tc_intern_string(s->source_hash) : "";
        }
        std::string vertex_source() const {
            auto s = read();
            return s && s->vertex_source ? s->vertex_source : "";
        }
        std::string fragment_source() const {
            auto s = read();
            return s && s->fragment_source ? s->fragment_source : "";
        }
        std::string geometry_source() const {
            auto s = read();
            return s && s->geometry_source ? s->geometry_source : "";
        }
        bool has_geometry() const {
            auto s = read();
            return s && tc_shader_has_geometry(s.get());
        }
        uint32_t features() const {
            auto s = read();
            return s ? s->features : 0;
        }
        bool has_feature(tc_shader_feature f) const {
            return (features() & f) != 0;
        }
        void set_feature(tc_shader_feature f) {
            auto d = edit();
            if (d) {
                tc_shader_set_feature(d.get(), f);
                if (!d.commit())
                    tc_log_error("TcShader::set_feature failed");
            }
        }
        void clear_feature(tc_shader_feature f) {
            auto d = edit();
            if (d) {
                tc_shader_clear_feature(d.get(), f);
                if (!d.commit())
                    tc_log_error("TcShader::clear_feature failed");
            }
        }
        void set_features(uint32_t f) {
            auto d = edit();
            if (d) {
                d->features = f;
                if (!d.commit())
                    tc_log_error("TcShader::set_features failed");
            }
        }
        tc_shader_language language() const {
            auto s = read();
            return tc_shader_get_language(s.get());
        }
        bool set_language(tc_shader_language v) {
            auto d = edit();
            return d && tc_shader_set_language(d.get(), v) && d.commit();
        }
        tc_shader_artifact_policy artifact_policy() const {
            auto s = read();
            return tc_shader_get_artifact_policy(s.get());
        }
        bool set_artifact_policy(tc_shader_artifact_policy v) {
            auto d = edit();
            return d && tc_shader_set_artifact_policy(d.get(), v) && d.commit();
        }
        bool requires_artifacts() const {
            auto s = read();
            return tc_shader_requires_artifacts(s.get());
        }
        tc_shader_program_role program_role() const {
            auto s = read();
            return tc_shader_get_program_role(s.get());
        }
        bool is_executable() const {
            auto s = read();
            return tc_shader_is_executable(s.get());
        }
        bool has_surface_producer() const {
            auto s = read();
            return tc_shader_has_surface_producer(s.get());
        }
        uint32_t resource_binding_count() const {
            auto s = read();
            return tc_shader_resource_binding_count(s.get());
        }
        bool is_variant() const {
            auto s = read();
            return s && s->is_variant;
        }
        tc_shader_variant_op variant_op() const {
            auto s = read();
            return s ? static_cast<tc_shader_variant_op>(s->variant_op) : TC_SHADER_VARIANT_NONE;
        }
        TcShader original() const {
            auto s = read();
            return s && s->is_variant ? TcShader(s->original_handle) : TcShader();
        }
        bool variant_is_stale() const {
            auto s = read();
            return s && s->is_variant && tc_shader_version(s->original_handle) != s->original_version;
        }
        void bump_version() {
            auto d = edit();
            if (!d || !d.commit())
                tc_log_error("TcShader::bump_version failed");
        }
        bool set_sources(const TcShaderSources& sources) {
            auto d = edit();
            auto desc = sources.to_c_desc();
            return d && tc_shader_set_sources_desc(d.get(), &desc) && d.commit();
        }
        bool set_sources(const std::string& v,
                         const std::string& f,
                         const std::string& g = "",
                         const std::string& name = "",
                         const std::string& path = "") {
            return set_sources(TcShaderSources{v, f, g, name, path, {}, {}, {}});
        }
        void set_variant_info(const TcShader& original, tc_shader_variant_op op) {
            auto d = edit();
            auto base = original.read();
            if (d && base) {
                tc_shader_set_variant_from_read(d.get(), base.get(), op);
                if (!d.commit())
                    tc_log_error("TcShader::set_variant_info failed");
            }
        }
        static TcShader from_sources(const TcShaderCreateInfo& info) {
            auto desc = info.to_c_desc();
            return adopt(tc_shader_from_sources_desc(&desc));
        }
        static TcShader from_uuid(const std::string& uuid) {
            return TcShader(tc_shader_find(uuid.c_str()));
        }
        static TcShader from_hash(const std::string& hash) {
            return TcShader(tc_shader_find_by_hash(hash.c_str()));
        }
        static TcShader from_name(const std::string& name) {
            return TcShader(tc_shader_find_by_name(name.c_str()));
        }
        static TcShader declare(const std::string& uuid) {
            return adopt(tc_shader_declare(uuid.c_str()));
        }
        static TcShader get_or_create(const std::string& uuid) {
            return adopt(tc_shader_get_or_create(uuid.c_str()));
        }
    };
} // namespace termin
