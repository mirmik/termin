#include "scene_shader_preparation.hpp"
#include <core/tc_scene_render_mount.h>
#include <tcbase/profiler_scope.hpp>
#include <termin/render/shader_usage_collector.hpp>
#include <tgfx2/shader_artifact_resolver.hpp>
#include <tgfx2/tc_shader_cache.hpp>
#include <algorithm>
#include <atomic>
#include <future>
#include <set>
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
        struct PlanningPipeline {
            RenderPipeline pipeline;
            ~PlanningPipeline() { if (pipeline.is_valid()) pipeline.destroy(); }
        };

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

    EngineCore::SceneResourceWork SceneShaderPreparation::plan(RenderingManager& manager, tc_scene_handle scene) {
        auto* device = manager.render_engine_if_created() ? manager.render_engine()->tgfx2_device() : nullptr;
        if (!device) return {};
        const auto& resolver = device->shader_artifact_resolver();
        const auto target = device->shader_artifact_target();
        // Packaged and callback-backed shaders are already supplied by the
        // host. Its read callback need not be callable from a worker.
        if (!resolver.dev_compile_enabled() || resolver.has_read_callback() || target == tgfx::ShaderArtifactTarget::None)
            return {};
        const auto* mount = tc_scene_render_mount_get(scene);
        if (!mount) return {};
        const tc::ProfilerScope scope("Scene shader selection");
        const auto revision = device->shader_artifact_revision();
        if (revision_ != revision || target_ != target) {
            ready_.clear();
            revision_ = revision;
            target_ = target;
        }
        std::map<std::string, Program> selected;
        std::vector<TcShaderRead> versions;
        auto collect = [&](RenderPipeline pipeline) {
            PlanningPipeline owner{pipeline};
            if (!pipeline.is_valid()) return;
            for (const auto& usage : collect_shader_usages_for_pipeline(scene, pipeline)) {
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
        std::set<std::pair<std::string, std::string>> visited;
        for (size_t i = 0; i < mount->render_target_config_count; ++i) {
            const auto& config = mount->render_target_configs[i];
            if (!config.enabled || !config.name || !*config.name) continue;
            if (visited.emplace(config.pipeline_uuid ? config.pipeline_uuid : "",
                                config.pipeline_name ? config.pipeline_name : "").second)
                collect(RenderPipeline(create_target_pipeline(manager, config)));
        }
        for (size_t i = 0; i < mount->pipeline_template_count; ++i)
            collect(RenderPipeline(TcPipelineTemplate(mount->pipeline_templates[i])));
        if (versions.empty()) return {};

        // The worker has no access to the scene, passes or device. A copy of
        // the resolver keeps the menu's compile mutex independent of this job.
        for (const auto& shader : versions) ready_.erase(shader->uuid);
        auto publish = [this, selected = std::move(selected)] {
            for (const auto& [uuid, program] : selected) ready_.insert_or_assign(uuid, program);
        };
        return [versions = std::move(versions), resolver, target, backend = device->backend_type(),
                publish = std::move(publish)](std::stop_token stop) -> EngineCore::ScenePublication {
            compile_programs(versions, resolver, backend, target, stop);
            if (stop.stop_requested()) return {};
            return publish;
        };
    }

} // namespace termin::engine_detail
