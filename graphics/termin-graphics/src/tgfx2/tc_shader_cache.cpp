#include "tgfx2/tc_shader_cache.hpp"

#include "tgfx2/i_render_device.hpp"
#include "tgfx2/tc_dependency_retirements.hpp"
#include "tgfx2/tc_shader_bridge.hpp"

#include <map>
#include <mutex>
#include <utility>

namespace tgfx {
    namespace {
        struct Entry {
            uint64_t revision = 0;
            ShaderHandle vs;
            ShaderHandle fs;
            std::shared_ptr<const tc_shader> layout;

            void export_view(ShaderHandle* out_vs, ShaderHandle* out_fs,
                             std::shared_ptr<const tc_shader>* resolved) const {
                if (out_vs)
                    *out_vs = vs;
                *out_fs = fs;
                if (resolved)
                    *resolved = layout;
            }

            void destroy(IRenderDevice& device) const {
                if (vs)
                    device.destroy(vs);
                if (fs)
                    device.destroy(fs);
            }
        };

        bool prepare_stage(const termin::ShaderArtifactResolver& resolver, BackendType backend,
                           ShaderArtifactTarget target, tc_shader* shader, ShaderStage stage, ShaderDesc& desc) {
            const bool vertex = stage == ShaderStage::Vertex;
            const char* entry = vertex ? shader->vertex_entry : shader->fragment_entry;
            desc.stage = stage;
            desc.debug_name = std::string(shader->name ? shader->name : shader->uuid) +
                              (vertex ? ":vertex" : ":fragment");
            if (backend != BackendType::OpenGL && entry && entry[0])
                desc.entry_point = entry;

            termin::ShaderArtifactLoadStatus status;
            std::string* layout = backend == BackendType::WebGPU ? &desc.resource_layout_json : nullptr;
            if (!termin::tgfx2_load_or_compile_shader_artifact_for_target(
                    resolver, shader, target, stage, desc.bytecode, &status, layout)) {
                if ((backend == BackendType::OpenGL || backend == BackendType::Vulkan) &&
                    !tc_shader_requires_artifacts(shader) && shader->language == TC_SHADER_LANGUAGE_GLSL) {
                    desc.bytecode.clear();
                    desc.source = vertex ? shader->vertex_source : shader->fragment_source;
                    return true;
                }
                if (status != termin::ShaderArtifactLoadStatus::CachedFailure)
                    tc_log_error("TcShaderCache: failed to load or compile '%s' target=%s",
                                 desc.debug_name.c_str(), shader_artifact_target_name(target));
                return false;
            }
            if (backend == BackendType::WebGPU && desc.resource_layout_json.empty()) {
                tc_log_error("TcShaderCache: missing WebGPU layout for '%s'", desc.debug_name.c_str());
                return false;
            }
            if (backend == BackendType::OpenGL || backend == BackendType::WebGPU) {
                desc.source.assign(desc.bytecode.begin(), desc.bytecode.end());
                desc.bytecode.clear();
            }
            return true;
        }
    } // namespace

    ShaderPreparationTarget ShaderPreparationTarget::capture(const IRenderDevice& device) {
        return {device.backend_type(), device.shader_artifact_target(), device.shader_artifact_revision(),
                device.lifetime_token()};
    }

    struct PreparedShader {
        ShaderPreparationTarget destination;
        TcShaderKey key;
        ShaderDesc vs, fs;
        std::shared_ptr<const tc_shader> layout;

        bool matches(const IRenderDevice& device, TcShaderKey source) const {
            return key == source && destination.revision == device.shader_artifact_revision() &&
                   destination.backend == device.backend_type() && destination.target == device.shader_artifact_target() &&
                   destination.device.lock() == device.lifetime_token().lock();
        }
    };

    std::shared_ptr<const PreparedShader> prepare_shader_artifacts(
        const termin::ShaderArtifactResolver& resolver, const ShaderPreparationTarget& destination,
        const tc_shader* source, std::stop_token stop) {
        if (stop.stop_requested() || !tc_shader_require_executable(source, "prepare_shader_artifacts"))
            return {};
        std::shared_ptr<tc_shader> copy(tc_shader_clone(source), tc_shader_free_clone);
        if (!copy) {
            tc_log_error("TcShaderCache: cannot clone '%s'", source->uuid);
            return {};
        }
        auto result = std::make_shared<PreparedShader>();
        result->destination = destination;
        result->key = {source->pool_index, source->pool_generation, source->version};
        if (source->vertex_source && source->vertex_source[0] &&
            !prepare_stage(resolver, destination.backend, destination.target, copy.get(), ShaderStage::Vertex, result->vs))
            return {};
        if (stop.stop_requested() ||
            !prepare_stage(resolver, destination.backend, destination.target, copy.get(), ShaderStage::Fragment, result->fs))
            return {};
        if (tc_shader_has_resource_layout(copy.get()) && !tc_shader_sync_reflected_contract_resources(copy.get())) {
            tc_log_error("TcShaderCache: cannot synchronize reflected contract for '%s'", source->uuid);
            return {};
        }
        result->layout = std::move(copy);
        return result;
    }

    struct TcShaderCache::Impl {
        std::mutex mutex;
        std::map<TcShaderKey, Entry> entries;
    };

    TcShaderCache::TcShaderCache() : impl_(std::make_unique<Impl>()) {}
    TcShaderCache::~TcShaderCache() = default;

    bool TcShaderCache::ensure(IRenderDevice& device,
                               TcDependencyRetirements& retirements,
                               const tc_shader* source,
                               ShaderHandle* out_vs,
                               ShaderHandle* out_fs,
                               std::shared_ptr<const tc_shader>* resolved,
                               const PreparedShader* prepared) {
        if (!source || !source->_snapshot || !source->fragment_source || !out_fs) {
            tc_log_error("TcShaderCache: a published shader with a fragment stage and an output handle are required");
            return false;
        }
        if (!tc_shader_require_executable(source, "TcShaderCache::ensure"))
            return false;
        retirements.observe(*source);
        const TcShaderKey key{source->pool_index, source->pool_generation, source->version};
        const uint64_t revision = device.shader_artifact_revision();
        if (prepared && !prepared->matches(device, key)) {
            tc_log_error("TcShaderCache: mismatched prepared shader for '%s'", source->uuid);
            return false;
        }
        {
            std::lock_guard lock(impl_->mutex);
            auto it = impl_->entries.find(key);
            if (it != impl_->entries.end() && it->second.revision == revision) {
                it->second.export_view(out_vs, out_fs, resolved);
                return true;
            }
        }

        // Build both stages and the entire reflected contract privately. No
        // failure or reentrant resolver callback can see a half-built entry.
        Entry candidate;
        candidate.revision = revision;
        try {
            std::shared_ptr<const PreparedShader> local;
            if (!prepared) {
                local = prepare_shader_artifacts(device.shader_artifact_resolver(),
                                                 ShaderPreparationTarget::capture(device), source);
                if (!local)
                    return false;
                prepared = local.get();
            }
            candidate.layout = prepared->layout;
            if (source->vertex_source && source->vertex_source[0] && !(candidate.vs = device.create_shader(prepared->vs))) {
                tc_log_error("TcShaderCache: vertex shader creation failed for '%s'", source->uuid);
                return false;
            }
            if (!(candidate.fs = device.create_shader(prepared->fs))) {
                candidate.destroy(device);
                tc_log_error("TcShaderCache: fragment shader creation failed for '%s'", source->uuid);
                return false;
            }
            bool stale = false;
            {
                std::lock_guard lock(impl_->mutex);
                // A reentrant device operation can change the resolver and
                // finish a newer build while this one is still in progress.
                stale = device.shader_artifact_revision() != revision;
                if (!stale) {
                    auto [it, inserted] = impl_->entries.try_emplace(key);
                    if (inserted || it->second.revision != revision) {
                        if (!inserted)
                            device.notify_shader_handles_replaced();
                        std::swap(it->second, candidate);
                    }
                    // A concurrent successful build wins. Publish its handles
                    // unchanged and discard only our duplicate.
                    it->second.export_view(out_vs, out_fs, resolved);
                }
            }
            if (stale) {
                candidate.destroy(device);
                tc_log_error("TcShaderCache: resolver changed during preparation of '%s'", source->uuid);
                return false;
            }
        } catch (const std::exception& e) {
            candidate.destroy(device);
            tc_log_error("TcShaderCache: preparation failed for '%s': %s", source->uuid, e.what());
            return false;
        }
        candidate.destroy(device);
        return true;
    }

    void TcShaderCache::invalidate(IRenderDevice& device, TcShaderKey key) {
        device.shader_artifact_resolver().clear_failed_tc_shader_compilations(key);
        Entry retired;
        {
            std::lock_guard lock(impl_->mutex);
            auto it = impl_->entries.find(key);
            if (it == impl_->entries.end())
                return;
            device.notify_shader_handles_replaced();
            retired = std::move(it->second);
            impl_->entries.erase(it);
        }
        retired.destroy(device);
    }

    void TcShaderCache::clear(IRenderDevice& device) {
        std::map<TcShaderKey, Entry> entries;
        {
            std::lock_guard lock(impl_->mutex);
            entries.swap(impl_->entries);
        }
        for (const auto& [key, entry] : entries)
            entry.destroy(device);
    }
} // namespace tgfx
