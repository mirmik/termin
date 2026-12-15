// CPU-only fixed workload for 2026-12-15-material-cost.md. No GPU or game timers.
#include "material_alloc.hpp"
#include "render_execution_recording_device.hpp"
#include <termin/render/material_ubo_apply.hpp>
#include <termin/render/render_item_submission.hpp>
#include <tgfx/tgfx_material_handle.hpp>
#include <tgfx2/pipeline_cache.hpp>
#include <tgfx2/render_context.hpp>

#include <array>
#include <chrono>
#include <cstdio>

namespace {
    using namespace termin;
    constexpr size_t count = 1000, fields = 14;
    using Block = std::array<float, 16>; // 14 Float fields, std140 tail padding
    enum Path {
        live,
        group,
        pass,
        draw
    };

    void require(bool ok, const char* what) {
        if (!ok) {
            std::fprintf(stderr, "benchmark failed: %s\n", what);
            std::exit(1);
        }
    }

    struct Series {
        std::vector<double> samples;
        Requests stats;

        template <class F> void measure(int frame, F fn) {
            using Clock = std::chrono::steady_clock;
            // Count separately from the timed frames.
            if (frame == -1)
                active = &stats;
            const auto start = Clock::now();
            fn();
            const auto end = Clock::now();
            active = nullptr;
            if (frame >= 0)
                samples.push_back(std::chrono::duration<double, std::micro>(end - start).count());
        }

        void report(const char* label) {
            std::sort(samples.begin(), samples.end());
            std::printf("  %-11s %8.2f us %5zu alloc %10zu bytes max=%6zu %5zu free\n",
                        label,
                        samples[samples.size() / 2],
                        stats.count,
                        stats.bytes,
                        stats.largest,
                        stats.frees);
        }
    };

    struct Device : test::ExecutionRecordingDevice {
        std::vector<Block> ring{count};
        size_t writes = 0;
        size_t sets = 0;
        uintptr_t pipeline_resource_layout_token(tgfx::PipelineHandle) const override {
            return 1;
        }
        tgfx::ResourceSetHandle create_bound_resource_set(const tgfx::BoundResourceSetDesc& desc) override {
            tgfx::for_each_bound_resource_binding(desc, [&](const auto& entry) {
                require(entry.value.buffer.id == 42 && entry.value.offset == sets * sizeof(Block), "ring offset");
                ++sets;
            });
            return tgfx::ResourceSetHandle{static_cast<uint32_t>(sets)};
        }
        tgfx::BufferHandle ring_ubo_handle() const override {
            return tgfx::BufferHandle{42};
        }
        bool ring_ubo_write(const void* data, uint32_t size, uint32_t& offset) override {
            require(size == sizeof(Block) && writes < count, "ring write");
            offset = writes * sizeof(Block);
            std::memcpy(&ring[writes++], data, size);
            return true;
        }
    };

    void run(Path path, size_t phases, size_t lag) {
        const char* names[] = {"live", "group", "pass", "draw"};
        std::printf("%s phases=%zu retained=%zu clone=%zu\n",
                    names[path],
                    phases,
                    lag,
                    path == group ? offsetof(tc_material, phases) + phases * sizeof(tc_material_phase) : 0);
        Device device;
        tgfx::PipelineCache cache(device);
        tgfx::RenderContext2 ctx(device, cache);
        tgfx::RenderPassDesc render_pass;
        render_pass.colors.resize(1);
        tgfx::TextureDesc target;
        target.usage = tgfx::TextureUsage::ColorAttachment;
        render_pass.colors[0].texture = device.create_texture(target);

        tc_shader_resource_binding binding{};
        std::snprintf(binding.name, sizeof(binding.name), "%s", TC_SHADER_RESOURCE_MATERIAL);
        binding.kind = TC_SHADER_RESOURCE_CONSTANT_BUFFER;
        binding.scope = path == pass   ? TC_SHADER_RESOURCE_SCOPE_PASS
                        : path == draw ? TC_SHADER_RESOURCE_SCOPE_DRAW
                                       : TC_SHADER_RESOURCE_SCOPE_MATERIAL;
        binding.stage_mask = TC_SHADER_STAGE_FRAGMENT;
        binding.size = sizeof(Block);
        tc_material_ubo_entry layout[fields]{};
        for (size_t j = 0; j < fields; ++j) {
            std::snprintf(layout[j].name, sizeof(layout[j].name), "param%zu", j);
            std::snprintf(layout[j].property_type, sizeof(layout[j].property_type), "Float");
            layout[j].size = sizeof(float);
            layout[j].offset = j * sizeof(float);
        }
        auto shader = std::make_shared<tc_shader>();
        shader->has_resource_layout = 1;
        shader->resource_bindings = &binding;
        shader->resource_binding_count = 1;
        shader->material_ubo_entries = layout;
        shader->material_ubo_entry_count = fields;
        shader->material_ubo_block_size = sizeof(Block);

        const auto program = tc_shader_create("bench");
        const auto texture = tc_texture_create("bench");
        std::vector<TcMaterial> materials;
        for (size_t i = 0; i < count; ++i) {
            auto& m = materials.emplace_back(TcMaterial::create("bench"));
            auto draft = m.edit();
            for (size_t j = 0; j < phases; ++j)
                require(draft.add_phase(program, j ? "shadow" : "opaque", 0), "add phase");
            const float zero = 0;
            for (auto& field : layout)
                require(tc_material_set_uniform(draft.get(), field.name, TC_UNIFORM_FLOAT, &zero), "init");
            require(tc_material_set_texture(draft.get(), "sample", texture) == phases && draft.commit(), "publish");
        }
        tc_shader_release_handle(program);
        tc_texture_release_handle(texture);

        std::vector<Block> inputs(count);
        std::vector<tc_render_item> items(count);
        std::vector<RenderItemNamedUniformBinding> named(count);
        std::vector<TcMaterialEdit> drafts;
        drafts.reserve(count);
        std::vector<std::vector<TcMaterialRead>> held(lag);
        for (auto& frame : held)
            frame.reserve(count);
        Series update, publish, encode, release, repeat;
        for (int frame = -5; frame < 21; ++frame) {
            for (size_t i = 0; i < count; ++i)
                for (size_t j = 0; j < fields; ++j)
                    inputs[i][j] = float((frame + 6) * 100000 + i * fields + j);
            auto& retired = held[(frame + 5) % lag];
            // Retain the publication rendered in this frame, then release it
            // only after the next 'lag' updates. Seed with the initial versions.
            if (frame == -5)
                for (auto& m : materials)
                    retired.push_back(m.read());
            drafts.clear();
            update.measure(frame, [&] {
                for (size_t i = 0; i < count; ++i) {
                    if (path == live) {
                        for (size_t j = 0; j < fields; ++j)
                            require(materials[i].set_uniform_float(layout[j].name, inputs[i][j]), "live");
                    } else if (path == group) {
                        auto& edit = drafts.emplace_back(materials[i].edit());
                        for (size_t j = 0; j < fields; ++j)
                            require(
                                tc_material_set_uniform(edit.get(), layout[j].name, TC_UNIFORM_FLOAT, &inputs[i][j]),
                                "group");
                    } else if (path == pass) {
                        named[i] = {binding.name, inputs[i].data(), sizeof(Block)};
                    } else {
                        require(set_render_item_inline_uniform(items[i], binding.name, inputs[i].data(), sizeof(Block)),
                                "inline");
                    }
                }
            });
            if (path == group)
                publish.measure(frame, [&] {
                    for (auto& edit : drafts)
                        require(edit.commit(), "commit");
                });
            release.measure(frame, [&] { retired.clear(); });
            for (auto& m : materials)
                retired.push_back(m.read());

            device.writes = device.sets = 0;
            ctx.begin_frame();
            require(ctx.begin_pass(render_pass), "begin pass");
            ctx.bind_shader(tgfx::ShaderHandle{1}, tgfx::ShaderHandle{2});
            ctx.use_shader_resource_layout(shader);
            encode.measure(frame, [&] {
                for (size_t i = 0; i < count; ++i) {
                    if (path == pass) {
                        RenderItemResourceBinding resources{};
                        resources.named_uniforms = &named[i];
                        resources.named_uniform_count = 1;
                        RenderItemDrawSubmitRequest request{};
                        request.resources = &resources;
                        require(bind_render_item_common_resources(ctx, shader.get(), request), "pass binding");
                    } else if (path == draw) {
                        require(bind_render_item_inline_uniform(ctx, items[i], shader.get(), nullptr, nullptr), "draw");
                    } else {
                        const auto bytes = pack_material_phase_uniforms(
                            retired[i].default_phase(), shader.get(), ctx.derived_data_cache());
                        require(bytes.size() == sizeof(Block), "pack material");
                        ctx.bind_uniform_data(&binding, bytes.data(), bytes.size());
                    }
                    ctx.draw_arrays(tgfx::BufferHandle{12}, 3);
                }
            });
            ctx.end_pass();
            ctx.end_frame();
            require(device.sets == count && device.writes == count && device.ring == inputs,
                    "wrong or missing uploaded data");
            if (path == live)
                repeat.measure(frame, [&] {
                    for (auto& m : materials)
                        require(m.set_texture("sample", texture) == phases, "repeat texture");
                });
        }
        update.report("update");
        if (path == group)
            publish.report("commit");
        encode.report("encode");
        release.report("release");
        if (path == live)
            repeat.report("repeat-tex");
    }
} // namespace

int main() {
    tc_shader_init();
    tc_texture_init();
    tc_material_init();
    std::printf("uniform=%zu layout=%zu\n", sizeof(tc_uniform_value), sizeof(tc_material_ubo_entry));
    for (auto path : {live, group, pass, draw})
        run(path, 1, 1);
    run(group, 1, 2);
    run(live, 2, 1);
    run(group, 2, 1);
    tc_material_shutdown();
    tc_texture_shutdown();
    tc_shader_shutdown();
}
