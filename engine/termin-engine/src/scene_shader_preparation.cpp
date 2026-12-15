#include "scene_shader_preparation.hpp"
#include "rendering_manager_utils.hpp"
#include <chrono>
#include <core/tc_scene_render_mount.h>
#include <tcbase/profiler_scope.hpp>
#include <termin/render/shader_usage_collector.hpp>
#include <tgfx2/shader_artifact_resolver.hpp>
#include <tgfx2/tc_shader_cache.hpp>
#include <algorithm>
#include <atomic>
#include <future>
#include <stdexcept>
#include <thread>

namespace termin::engine_detail {

    tc_pipeline_handle create_target_pipeline(RenderingManager& manager, const tc_render_target_config& target) {
        if (target.pipeline_uuid && *target.pipeline_uuid) {
            auto pipeline = manager.create_pipeline(target.pipeline_uuid);
            if (tc_pipeline_handle_valid(pipeline)) return pipeline;
        }
        if (target.pipeline_name && *target.pipeline_name)
            return manager.create_pipeline(target.pipeline_name);
        return TC_PIPELINE_HANDLE_INVALID;
    }

    namespace {

        void compile_programs(const std::vector<TcShaderRead>& versions, const ShaderArtifactResolver& settings,
                              tgfx::BackendType backend, tgfx::ShaderArtifactTarget target, std::stop_token stop) {
            // External compilers are CPU and memory intensive. Keep one core
            // available to the menu and cap the number of child processes.
            const auto cores = std::thread::hardware_concurrency();
            const auto count = std::min<size_t>({versions.size(), 4, cores > 1 ? cores - 1 : 1});
            std::atomic<size_t> next{0};
            std::stop_source cancel;
            std::stop_callback on_stop(stop, [&] { cancel.request_stop(); });
            auto run = [&] {
                // Each resolver serializes compilation. Independent copies
                // still share the per-UUID file locks with runtime reads.
                const auto resolver = settings;
                while (!cancel.stop_requested()) {
                    const size_t index = next.fetch_add(1, std::memory_order_relaxed);
                    if (index >= versions.size()) return;
                    const auto& shader = versions[index];
                    if (!tgfx::prepare_shader_artifacts(resolver, backend, target, shader.get(), cancel.get_token())) {
                        if (!cancel.request_stop()) return;
                        throw std::runtime_error(std::string("Cannot prepare shader ") + shader->uuid);
                    }
                }
            };
            // All joins are on the scene worker. Futures also join on unwind.
            std::vector<std::future<void>> workers;
            for (size_t i = 1; i < count; ++i)
                workers.push_back(std::async(std::launch::async, run));
            run();
            for (auto& worker : workers) worker.get();
        }
    }

    std::vector<ScenePipelineUsage>* ScenePipelinePreparation::select(tgfx::IRenderDevice& device,
                                                                      tgfx::PipelineCache& cache) {
        if (!cache.supports_preparation()) return nullptr;
        device_ = &device;
        lifetime_ = device.lifetime_token();
        artifact_revision_ = device.shader_artifact_revision();
        return &usages_;
    }

    bool ScenePipelinePreparation::advance(tgfx::IRenderDevice* device, tgfx::PipelineCache* cache) {
        if (usages_.empty()) return true;
        const tc::ProfilerScope scope("Scene pipeline preparation", tc_profiler_enabled());
        if (!cache || !device || lifetime_.expired() || device != device_ ||
            device->shader_artifact_revision() != artifact_revision_)
            throw std::runtime_error("render device or shader configuration changed during pipeline preparation");
        for (const auto& usage : usages_) {
            if (tc_shader_version(usage.shader.handle) != usage.shader.version() || usage.shader.variant_is_stale())
                throw std::runtime_error("shader changed during pipeline preparation");
        }
        if (!batch_) {
            const tc::ProfilerScope resolve("Scene pipeline resolution", tc_profiler_enabled());
            std::vector<tgfx::PipelineCacheKey> keys;
            keys.reserve(usages_.size());
            for (const auto& usage : usages_)
                keys.push_back(usage.resolve(*device));
            batch_ = cache->prepare(std::move(keys));
        }
        const auto status = cache->advance(*batch_);
        if (status == tgfx::PipelineProgress::Stale)
            throw std::runtime_error("shader handles retired during pipeline preparation");
        return status == tgfx::PipelineProgress::Complete;
    }

    static tgfx::PixelFormat target_color(const tc_render_target_config& config) {
        auto format = tc_render_target_default_color_format();
        if (config.color_format && *config.color_format &&
            !tc_render_target_format_from_string(config.color_format, &format))
            return tgfx::PixelFormat::Undefined;
        if (format == TC_TEXTURE_RGBA8 && config.color_encoding && std::string_view(config.color_encoding) == "srgb")
            return tgfx::PixelFormat::RGBA8_sRGB;
        return render_target_format_to_tgfx2(format);
    }

    std::vector<SceneShaderPreparation::Target> SceneShaderPreparation::targets(tc_scene_handle scene) {
        std::vector<Target> result;
        const auto* mount = tc_scene_render_mount_get(scene);
        if (!mount) return result;
        for (size_t i = 0; i < mount->render_target_config_count; ++i) {
            const auto& config = mount->render_target_configs[i];
            if (!config.enabled || !config.name || !*config.name) continue;
            Target target{config.pipeline_uuid ? config.pipeline_uuid : "",
                          config.pipeline_name ? config.pipeline_name : "", target_color(config)};
            if (std::find(result.begin(), result.end(), target) == result.end())
                result.push_back(std::move(target));
        }
        for (size_t i = 0; i < mount->pipeline_template_count; ++i) {
            const auto source = mount->pipeline_templates[i];
            const auto version = tc_pipeline_template_version(tc_pipeline_template_get(source));
            result.push_back({{}, {}, tgfx::PixelFormat::Undefined, source, version});
        }
        return result;
    }

    bool SceneShaderPreparation::plan(RenderingManager& manager, tc_scene_handle scene,
                                      ScenePipelinePreparation& pipelines, Selection& selection,
                                      EngineCore::SceneResourceWork& work) {
        auto* device = manager.render_engine_if_created() ? manager.render_engine()->tgfx2_device() : nullptr;
        if (selection.device && (selection.lifetime.expired() || selection.device != device))
            throw std::runtime_error("render device changed during shader selection");
        if (!device) return true;
        const auto& resolver = device->shader_artifact_resolver();
        const auto target = device->shader_artifact_target();
        // Packaged and callback-backed shaders are already supplied by the
        // host. Its read callback need not be callable from a worker.
        const bool compile = resolver.dev_compile_enabled() && !resolver.has_read_callback() &&
                             target != tgfx::ShaderArtifactTarget::None;
        auto* cache = manager.render_engine()->tgfx2_pipeline_cache();
        const auto revision = device->shader_artifact_revision();
        if (selection.device && (target_ != target || revision_ != revision))
            throw std::runtime_error("shader configuration changed during selection");
        auto* plans = cache ? pipelines.select(*device, *cache) : nullptr;
        if (!compile && !plans) return true;
        const tc::ProfilerScope scope("Scene shader selection");
        using Clock = std::chrono::steady_clock;
        const auto deadline = Clock::now() + std::chrono::milliseconds(2);
        if (!selection.device) {
            selection.device = device;
            selection.lifetime = device->lifetime_token();
            selection.targets = targets(scene);
        } else if (selection.targets != targets(scene)) {
            throw std::runtime_error("render targets changed during shader selection");
        }
        if (revision_ != revision || target_ != target) {
            ready_.clear();
            revision_ = revision;
            target_ = target;
        }
        auto& selected = selection.selected;
        auto& versions = selection.versions;
        auto collect = [&](const RenderPipeline& pipeline, tgfx::PixelFormat output) {
            auto usages = collect_render_usages_for_pipeline(scene, pipeline, output, plans);
            if (!compile) return;
            for (const auto& usage : usages) {
                auto shader = usage.read();
                if (!shader || !tc_shader_is_executable(shader.get())) continue;
                Program program{shader->source_hash, shader->version};
                auto [it, inserted] = selected.try_emplace(shader->uuid, program);
                if (!inserted && it->second != program)
                    throw std::runtime_error(std::string("Conflicting shader versions for ") + shader->uuid);
                auto previous = ready_.find(shader->uuid);
                if (inserted && (previous == ready_.end() || previous->second != program))
                    versions.push_back(std::move(shader));
            }
        };
        // Construction and the first traversal can each be expensive. Yield
        // at either boundary without repeating work or exposing partial plans.
        auto& pipeline = selection.pipeline;
        while (selection.next < selection.targets.size()) {
            const auto& item = selection.targets[selection.next];
            if (!pipeline.is_valid()) {
                if (tc_pipeline_template_handle_is_invalid(item.source)) {
                    tc_render_target_config config{};
                    config.pipeline_uuid = item.uuid.c_str();
                    config.pipeline_name = item.name.c_str();
                    pipeline = RenderPipeline(create_target_pipeline(manager, config));
                } else {
                    pipeline = RenderPipeline(TcPipelineTemplate(item.source));
                }
                if (pipeline.is_valid() && Clock::now() >= deadline) return false;
            }
            if (pipeline.is_valid()) {
                collect(pipeline, item.output);
                pipeline.destroy();
            }
            ++selection.next;
            if (selection.next < selection.targets.size() && Clock::now() >= deadline) return false;
        }
        if (versions.empty()) return true;

        // The worker has no access to the scene, passes or device. A copy of
        // the resolver keeps the menu's compile mutex independent of this job.
        for (const auto& shader : versions) ready_.erase(shader->uuid);
        auto publish = [this, selected = std::move(selected)] {
            for (const auto& [uuid, program] : selected) ready_.insert_or_assign(uuid, program);
        };
        work = [versions = std::move(versions), resolver, target, backend = device->backend_type(),
                publish = std::move(publish)](std::stop_token stop) -> EngineCore::ScenePublication {
            compile_programs(versions, resolver, backend, target, stop);
            if (stop.stop_requested()) return {};
            return publish;
        };
        return true;
    }

} // namespace termin::engine_detail
