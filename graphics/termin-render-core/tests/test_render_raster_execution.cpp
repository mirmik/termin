#include "guard_main.h"

#include "render_execution_test_support.hpp"
#include "render_execution_recording_device.hpp"

#include <termin/render/execute_context.hpp>
#include <termin/render/frame_pass.hpp>
#include <termin/render/render_engine.hpp>
#include <termin/render/render_item_source.hpp>
#include <tgfx2/graphics_host.hpp>

#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {

    using termin::test::ExecutionRecordingDevice;
    using termin::test::publish_empty_snapshot;

    int g_raster_probe_execute_count = 0;
    int g_raster_probe_record_count = 0;
    int g_resolve_probe_execute_count = 0;

    class ClearRasterProbe final : public termin::CxxFramePass {
    private:
        std::string resource_;

    public:
        explicit ClearRasterProbe(std::string resource)
            : resource_(std::move(resource)) {
            pass_name_set("ClearRasterProbe");
        }

        std::set<const char*> compute_writes() const override {
            return {resource_.c_str()};
        }

        std::vector<termin::ResourceSpec> get_resource_specs() const override {
            return {termin::ResourceSpec{resource_,
                                         "fbo",
                                         std::pair<int, int>{16, 16},
                                         termin::LinearColor{0.25f, 0.5f, 0.75f, 1.0f},
                                         0.5f}};
        }

        bool get_raster_contract(termin::ExecuteContext&, tc_raster_pass_contract& contract) const override {
            contract.target_resource = resource_.c_str();
            contract.view_count = 1;
            contract.color_load = TC_RASTER_LOAD;
            contract.depth_load = TC_RASTER_LOAD;
            contract.has_color = true;
            contract.has_depth = true;
            contract.fusion_eligible = true;
            return true;
        }

        bool record_raster(termin::ExecuteContext&) override {
            ++g_raster_probe_record_count;
            return true;
        }

        void execute(termin::ExecuteContext&) override {
            ++g_raster_probe_execute_count;
        }
    };

    class RasterTargetInitializer final : public termin::CxxFramePass {
    public:
        RasterTargetInitializer() {
            pass_name_set("RasterTargetInitializer");
        }

        std::set<const char*> compute_writes() const override {
            return {"raster_target_0"};
        }

        std::vector<termin::ResourceSpec> get_resource_specs() const override {
            return {termin::ResourceSpec{"raster_target_0", "fbo", std::pair<int, int>{16, 16}}};
        }

        void execute(termin::ExecuteContext&) override {}
    };

    class RasterFusionProbe final : public termin::CxxFramePass {
    private:
        std::string input_;
        std::string output_;
        tc_raster_load_intent load_;
        bool barrier_after_ = false;

    public:
        RasterFusionProbe(std::string input,
                          std::string output,
                          tc_raster_load_intent load,
                          bool barrier_after = false)
            : input_(std::move(input)),
              output_(std::move(output)),
              load_(load),
              barrier_after_(barrier_after) {
            pass_name_set(output_);
        }

        std::set<const char*> compute_reads() const override {
            return {input_.c_str()};
        }

        std::set<const char*> compute_writes() const override {
            return {output_.c_str()};
        }

        std::vector<std::pair<std::string, std::string>> get_inplace_aliases() const override {
            return {{input_, output_}};
        }

        bool get_raster_contract(termin::ExecuteContext&,
                                 tc_raster_pass_contract& contract) const override {
            contract.target_resource = output_.c_str();
            contract.view_count = 1;
            contract.color_load = load_;
            contract.depth_load = TC_RASTER_LOAD;
            contract.has_color = true;
            contract.has_depth = false;
            contract.attachment_barrier_after = barrier_after_;
            contract.fusion_eligible = true;
            return true;
        }

        bool record_raster(termin::ExecuteContext&) override {
            ++g_raster_probe_record_count;
            return true;
        }

        void execute(termin::ExecuteContext&) override {
            ++g_raster_probe_execute_count;
        }
    };

    class ClearedResourceReadProbe final : public termin::CxxFramePass {
    private:
        std::string input_;
        std::string output_;

    public:
        ClearedResourceReadProbe(std::string input, std::string output)
            : input_(std::move(input)),
              output_(std::move(output)) {
            pass_name_set("ClearedResourceReadProbe");
        }

        std::set<const char*> compute_reads() const override {
            return {input_.c_str()};
        }

        std::set<const char*> compute_writes() const override {
            return {output_.c_str()};
        }

        std::vector<std::pair<std::string, std::string>> get_inplace_aliases() const override {
            return {{input_, output_}};
        }

        std::vector<termin::ResourceSpec> get_resource_specs() const override {
            return {termin::ResourceSpec{input_,
                                         "fbo",
                                         std::pair<int, int>{16, 16},
                                         termin::LinearColor{0.1f, 0.2f, 0.3f, 1.0f},
                                         0.75f}};
        }

        void execute(termin::ExecuteContext&) override {}
    };

    class MsaaTargetInitializer final : public termin::CxxFramePass {
    public:
        MsaaTargetInitializer() {
            pass_name_set("MsaaTargetInitializer");
        }

        std::set<const char*> compute_writes() const override {
            return {"msaa_target_0"};
        }

        std::vector<termin::ResourceSpec> get_resource_specs() const override {
            return {termin::ResourceSpec{"msaa_target_0",
                                         "fbo",
                                         std::pair<int, int>{16, 16},
                                         std::nullopt,
                                         std::nullopt,
                                         std::string{"rgba16f"},
                                         4}};
        }

        void execute(termin::ExecuteContext&) override {}
    };

    class ResolveFusionProbe final : public termin::CxxFramePass {
    private:
        std::string target_;
        bool declare_target_ = true;

    public:
        explicit ResolveFusionProbe(std::string target = "resolved_target", bool declare_target = true)
            : target_(std::move(target)),
              declare_target_(declare_target) {
            pass_name_set("ResolveFusionProbe");
        }

        std::set<const char*> compute_reads() const override {
            return {"msaa_target_2"};
        }

        std::set<const char*> compute_writes() const override {
            return {target_.c_str()};
        }

        std::vector<termin::ResourceSpec> get_resource_specs() const override {
            if (!declare_target_)
                return {};
            return {termin::ResourceSpec{target_,
                                         "fbo",
                                         std::pair<int, int>{16, 16},
                                         std::nullopt,
                                         std::nullopt,
                                         std::string{"rgba16f"},
                                         1}};
        }

        bool get_raster_resolve_contract(termin::ExecuteContext&,
                                         tc_raster_resolve_contract& contract) const override {
            contract.source_resource = "msaa_target_2";
            contract.target_resource = target_.c_str();
            contract.view_count = 1;
            contract.fusion_eligible = true;
            return true;
        }

        void execute(termin::ExecuteContext&) override {
            ++g_resolve_probe_execute_count;
        }
    };

} // namespace

TEST_CASE("adjacent compatible raster passes record inside one physical scope") {
    termin::RenderPipeline pipeline("raster-fusion-execution-test");
    REQUIRE(pipeline.is_valid());
    pipeline.add_pass((new RasterTargetInitializer())->tc_pass_ptr());
    pipeline.add_pass((new RasterFusionProbe("raster_target_0", "raster_target_1", TC_RASTER_CLEAR))->tc_pass_ptr());
    pipeline.add_pass((new RasterFusionProbe("raster_target_1", "raster_target_2", TC_RASTER_LOAD))->tc_pass_ptr());

    termin::RenderItemSnapshot snapshot;
    publish_empty_snapshot(snapshot);
    termin::RenderTargetContext target;
    target.name = "RasterFusionTarget";
    target.render_rect = {0, 0, 16, 16};
    termin::RenderExecution execution;
    execution.required_resources = {"raster_target_2"};
    execution.pipeline = &pipeline;
    execution.default_render_target = target.name;
    execution.targets.emplace(target.name,
                              termin::RenderExecutionTarget{
                                  .context = &target,
                                  .render_items = &snapshot,
                              });

    g_raster_probe_execute_count = 0;
    g_raster_probe_record_count = 0;
    auto device = std::make_unique<ExecutionRecordingDevice>();
    auto* recording_device = device.get();
    auto host = tgfx::GraphicsHost::adopt_isolated_device(std::move(device));
    termin::RenderEngine engine;
    engine.set_graphics_host(*host);
    engine.execute_pipeline(execution);
    CHECK(g_raster_probe_execute_count == 0);
    CHECK(g_raster_probe_record_count == 2);
    REQUIRE(recording_device->state.scopes.size() == 1);
    REQUIRE(recording_device->state.scopes.front().pass.colors.size() == 1);
    CHECK(recording_device->state.scopes.front().pass.colors.front().load == tgfx::LoadOp::Clear);

    pipeline.destroy();
}

TEST_CASE("compatible color export is bound directly to the physical target") {
    termin::RenderPipeline pipeline("direct-color-export-test");
    REQUIRE(pipeline.is_valid());
    pipeline.add_pass((new ClearRasterProbe("final_color"))->tc_pass_ptr());
    termin::ResourceSpec export_spec;
    export_spec.resource = "final_color";
    export_spec.format = "rgba16f";
    export_spec.size = {16, 16};
    pipeline.add_spec(export_spec);
    pipeline.set_color_export("final_color", termin::ColorContent::DisplayLinear);

    auto device = std::make_unique<ExecutionRecordingDevice>();
    ExecutionRecordingDevice* recording_device = device.get();
    tgfx::TextureDesc output_desc;
    output_desc.width = 16;
    output_desc.height = 16;
    output_desc.format = tgfx::PixelFormat::RGBA16F;
    output_desc.usage = tgfx::TextureUsage::ColorAttachment | tgfx::TextureUsage::CopyDst;
    const tgfx::TextureHandle output = device->create_texture(output_desc);
    auto host = tgfx::GraphicsHost::adopt_isolated_device(std::move(device));

    termin::RenderItemSnapshot snapshot;
    publish_empty_snapshot(snapshot);
    termin::RenderTargetContext target;
    target.name = "DirectColorTarget";
    target.render_rect = {0, 0, 16, 16};
    target.output_color.texture = output;
    termin::RenderExecution execution;
    execution.pipeline = &pipeline;
    execution.default_render_target = target.name;
    execution.targets.emplace(target.name,
                              termin::RenderExecutionTarget{
                                  .context = &target,
                                  .render_items = &snapshot,
                              });

    termin::RenderEngine engine;
    engine.set_graphics_host(*host);
    engine.execute_pipeline(execution);

    REQUIRE(recording_device->state.scopes.size() == 1u);
    REQUIRE(recording_device->state.scopes[0].pass.colors.size() == 1u);
    CHECK(recording_device->state.scopes[0].pass.colors[0].texture == output);
    CHECK(recording_device->state.scopes[0].pass.has_depth);
    CHECK(recording_device->state.scopes[0].pass.depth.texture);
    CHECK(recording_device->state.scopes[0].pass.depth.texture != output);
    REQUIRE(recording_device->state.created_textures.size() == 2u);
    CHECK(recording_device->state.created_textures[0].first == output);
    CHECK(recording_device->state.created_textures[1].second.format == tgfx::PixelFormat::D32F);
    CHECK(recording_device->state.texture_copies.empty());
    pipeline.destroy();
}

TEST_CASE("incompatible float color export records one copy epilogue") {
    termin::RenderPipeline pipeline("color-export-epilogue-test");
    REQUIRE(pipeline.is_valid());
    pipeline.add_pass((new ClearRasterProbe("final_color"))->tc_pass_ptr());
    termin::ResourceSpec export_spec;
    export_spec.resource = "final_color";
    export_spec.format = "rgba16f";
    export_spec.size = {16, 16};
    pipeline.add_spec(export_spec);
    pipeline.set_color_export("final_color", termin::ColorContent::DisplayLinear);

    auto device = std::make_unique<ExecutionRecordingDevice>();
    ExecutionRecordingDevice* recording_device = device.get();
    tgfx::TextureDesc output_desc;
    output_desc.width = 16;
    output_desc.height = 16;
    output_desc.format = tgfx::PixelFormat::RGBA32F;
    output_desc.usage = tgfx::TextureUsage::ColorAttachment | tgfx::TextureUsage::CopyDst;
    const tgfx::TextureHandle output = device->create_texture(output_desc);
    auto host = tgfx::GraphicsHost::adopt_isolated_device(std::move(device));

    termin::RenderItemSnapshot snapshot;
    publish_empty_snapshot(snapshot);
    termin::RenderTargetContext target;
    target.name = "FloatColorTarget";
    target.render_rect = {0, 0, 16, 16};
    target.output_color.texture = output;
    termin::RenderExecution execution;
    execution.pipeline = &pipeline;
    execution.default_render_target = target.name;
    execution.targets.emplace(target.name,
                              termin::RenderExecutionTarget{
                                  .context = &target,
                                  .render_items = &snapshot,
                              });

    termin::RenderEngine engine;
    engine.set_graphics_host(*host);
    engine.execute_pipeline(execution);

    REQUIRE(recording_device->state.scopes.size() == 1u);
    REQUIRE(recording_device->state.scopes[0].pass.colors.size() == 1u);
    CHECK(recording_device->state.scopes[0].pass.colors[0].texture != output);
    REQUIRE(recording_device->state.texture_copies.size() == 1u);
    CHECK(recording_device->state.texture_copies[0].second == output);
    pipeline.destroy();
}

TEST_CASE("one color export resource fans out through epilogues instead of direct rebinding") {
    termin::RenderPipeline pipeline("color-export-fanout-test");
    REQUIRE(pipeline.is_valid());
    pipeline.add_pass((new ClearRasterProbe("final_color"))->tc_pass_ptr());
    termin::ResourceSpec export_spec;
    export_spec.resource = "final_color";
    export_spec.format = "rgba16f";
    export_spec.size = {16, 16};
    pipeline.add_spec(export_spec);
    pipeline.set_color_export("final_color", termin::ColorContent::DisplayLinear, "TargetA");
    pipeline.set_color_export("final_color", termin::ColorContent::DisplayLinear, "TargetB");

    auto device = std::make_unique<ExecutionRecordingDevice>();
    ExecutionRecordingDevice* recording_device = device.get();
    tgfx::TextureDesc output_desc;
    output_desc.width = 16;
    output_desc.height = 16;
    output_desc.format = tgfx::PixelFormat::RGBA16F;
    output_desc.usage = tgfx::TextureUsage::ColorAttachment | tgfx::TextureUsage::CopyDst;
    const tgfx::TextureHandle output_a = device->create_texture(output_desc);
    const tgfx::TextureHandle output_b = device->create_texture(output_desc);
    auto host = tgfx::GraphicsHost::adopt_isolated_device(std::move(device));

    termin::RenderItemSnapshot snapshot;
    publish_empty_snapshot(snapshot);
    termin::RenderTargetContext target_a;
    target_a.name = "TargetA";
    target_a.render_rect = {0, 0, 16, 16};
    target_a.output_color.texture = output_a;
    termin::RenderTargetContext target_b;
    target_b.name = "TargetB";
    target_b.render_rect = {0, 0, 16, 16};
    target_b.output_color.texture = output_b;
    termin::RenderExecution execution;
    execution.pipeline = &pipeline;
    execution.default_render_target = target_a.name;
    execution.targets.emplace(target_a.name,
                              termin::RenderExecutionTarget{
                                  .context = &target_a,
                                  .render_items = &snapshot,
                              });
    execution.targets.emplace(target_b.name,
                              termin::RenderExecutionTarget{
                                  .context = &target_b,
                                  .render_items = &snapshot,
                              });

    termin::RenderEngine engine;
    engine.set_graphics_host(*host);
    engine.execute_pipeline(execution);

    REQUIRE(recording_device->state.scopes.size() == 1u);
    REQUIRE(recording_device->state.scopes[0].pass.colors.size() == 1u);
    const tgfx::TextureHandle internal_output = recording_device->state.scopes[0].pass.colors[0].texture;
    CHECK(internal_output != output_a);
    CHECK(internal_output != output_b);
    REQUIRE(recording_device->state.texture_copies.size() == 2u);
    CHECK(recording_device->state.texture_copies[0].first == internal_output);
    CHECK(recording_device->state.texture_copies[0].second == output_a);
    CHECK(recording_device->state.texture_copies[1].first == internal_output);
    CHECK(recording_device->state.texture_copies[1].second == output_b);
    pipeline.destroy();
}

TEST_CASE("compatible raster clear metadata becomes the physical scope load operation") {
    termin::RenderPipeline pipeline("raster-deferred-clear-execution-test");
    REQUIRE(pipeline.is_valid());
    pipeline.add_pass((new ClearRasterProbe("clear_target"))->tc_pass_ptr());

    termin::RenderItemSnapshot snapshot;
    publish_empty_snapshot(snapshot);
    termin::RenderTargetContext target;
    target.name = "RasterDeferredClearTarget";
    target.render_rect = {0, 0, 16, 16};
    termin::RenderExecution execution;
    execution.required_resources = {"clear_target"};
    execution.pipeline = &pipeline;
    execution.default_render_target = target.name;
    execution.targets.emplace(target.name,
                              termin::RenderExecutionTarget{
                                  .context = &target,
                                  .render_items = &snapshot,
                              });

    auto device = std::make_unique<ExecutionRecordingDevice>();
    ExecutionRecordingDevice* recording_device = device.get();
    auto host = tgfx::GraphicsHost::adopt_isolated_device(std::move(device));
    termin::RenderEngine engine;
    engine.set_graphics_host(*host);
    g_raster_probe_execute_count = 0;
    g_raster_probe_record_count = 0;
    engine.execute_pipeline(execution);

    CHECK(g_raster_probe_execute_count == 0);
    CHECK(g_raster_probe_record_count == 1);
    REQUIRE(recording_device->state.scopes.size() == 1);
    const tgfx::RenderPassDesc& scope = recording_device->state.scopes.front().pass;
    REQUIRE(scope.colors.size() == 1);
    CHECK(scope.colors.front().load == tgfx::LoadOp::Clear);
    CHECK(scope.colors.front().clear_color.r == guard::Approx(0.25f));
    CHECK(scope.colors.front().clear_color.g == guard::Approx(0.5f));
    CHECK(scope.colors.front().clear_color.b == guard::Approx(0.75f));
    CHECK(scope.has_depth);
    CHECK(scope.depth.load == tgfx::LoadOp::Clear);
    CHECK(scope.depth.clear_depth == guard::Approx(0.5f));

    pipeline.destroy();
}

TEST_CASE("resource read before raster write keeps the standalone clear") {
    termin::RenderPipeline pipeline("raster-read-before-clear-execution-test");
    REQUIRE(pipeline.is_valid());
    pipeline.add_pass((new ClearedResourceReadProbe("clear_target", "clear_target_after_read"))->tc_pass_ptr());
    pipeline.add_pass((new RasterFusionProbe(
                           "clear_target_after_read", "clear_target_after_raster", TC_RASTER_LOAD))
                          ->tc_pass_ptr());

    termin::RenderItemSnapshot snapshot;
    publish_empty_snapshot(snapshot);
    termin::RenderTargetContext target;
    target.name = "RasterReadBeforeClearTarget";
    target.render_rect = {0, 0, 16, 16};
    termin::RenderExecution execution;
    execution.required_resources = {"clear_target_after_raster"};
    execution.pipeline = &pipeline;
    execution.default_render_target = target.name;
    execution.targets.emplace(target.name,
                              termin::RenderExecutionTarget{
                                  .context = &target,
                                  .render_items = &snapshot,
                              });

    auto device = std::make_unique<ExecutionRecordingDevice>();
    ExecutionRecordingDevice* recording_device = device.get();
    auto host = tgfx::GraphicsHost::adopt_isolated_device(std::move(device));
    termin::RenderEngine engine;
    engine.set_graphics_host(*host);
    engine.execute_pipeline(execution);

    REQUIRE(recording_device->state.scopes.size() == 2);
    const tgfx::RenderPassDesc& clear_scope = recording_device->state.scopes[0].pass;
    REQUIRE(clear_scope.colors.size() == 1);
    CHECK(clear_scope.colors.front().load == tgfx::LoadOp::Clear);
    CHECK(clear_scope.has_depth);
    CHECK(clear_scope.depth.load == tgfx::LoadOp::Clear);
    const tgfx::RenderPassDesc& raster_scope = recording_device->state.scopes[1].pass;
    REQUIRE(raster_scope.colors.size() == 1);
    CHECK(raster_scope.colors.front().load == tgfx::LoadOp::Load);

    pipeline.destroy();
}

TEST_CASE("fused logical raster boundary records the requested attachment barrier") {
    termin::RenderPipeline pipeline("raster-fusion-barrier-execution-test");
    REQUIRE(pipeline.is_valid());
    pipeline.add_pass((new RasterTargetInitializer())->tc_pass_ptr());
    pipeline.add_pass(
        (new RasterFusionProbe("raster_target_0", "raster_target_1", TC_RASTER_CLEAR, true))->tc_pass_ptr());
    pipeline.add_pass((new RasterFusionProbe("raster_target_1", "raster_target_2", TC_RASTER_LOAD))->tc_pass_ptr());

    termin::RenderItemSnapshot snapshot;
    publish_empty_snapshot(snapshot);
    termin::RenderTargetContext target;
    target.name = "RasterFusionBarrierTarget";
    target.render_rect = {0, 0, 16, 16};
    termin::RenderExecution execution;
    execution.required_resources = {"raster_target_2"};
    execution.pipeline = &pipeline;
    execution.default_render_target = target.name;
    execution.targets.emplace(target.name,
                              termin::RenderExecutionTarget{
                                  .context = &target,
                                  .render_items = &snapshot,
                              });

    auto device = std::make_unique<ExecutionRecordingDevice>();
    ExecutionRecordingDevice* recording_device = device.get();
    auto host = tgfx::GraphicsHost::adopt_isolated_device(std::move(device));
    termin::RenderEngine engine;
    engine.set_graphics_host(*host);
    engine.execute_pipeline(execution);

    CHECK(recording_device->state.framebuffer_local_barriers == 1);

    pipeline.destroy();
}

TEST_CASE("compatible resolve is absorbed into the fused raster scope") {
    termin::RenderPipeline pipeline("raster-resolve-fusion-execution-test");
    REQUIRE(pipeline.is_valid());
    pipeline.add_pass((new MsaaTargetInitializer())->tc_pass_ptr());
    pipeline.add_pass((new RasterFusionProbe("msaa_target_0", "msaa_target_1", TC_RASTER_CLEAR))->tc_pass_ptr());
    pipeline.add_pass((new RasterFusionProbe("msaa_target_1", "msaa_target_2", TC_RASTER_LOAD))->tc_pass_ptr());
    pipeline.add_pass((new ResolveFusionProbe())->tc_pass_ptr());

    termin::RenderItemSnapshot snapshot;
    publish_empty_snapshot(snapshot);
    termin::RenderTargetContext target;
    target.name = "RasterResolveFusionTarget";
    target.render_rect = {0, 0, 16, 16};
    termin::RenderExecution execution;
    execution.required_resources = {"resolved_target"};
    execution.pipeline = &pipeline;
    execution.default_render_target = target.name;
    execution.targets.emplace(target.name,
                              termin::RenderExecutionTarget{
                                  .context = &target,
                                  .render_items = &snapshot,
                              });

    g_raster_probe_execute_count = 0;
    g_raster_probe_record_count = 0;
    g_resolve_probe_execute_count = 0;
    auto device = std::make_unique<ExecutionRecordingDevice>();
    auto* recording_device = device.get();
    auto host = tgfx::GraphicsHost::adopt_isolated_device(std::move(device));
    termin::RenderEngine engine;
    engine.set_graphics_host(*host);
    engine.execute_pipeline(execution);
    CHECK(g_raster_probe_execute_count == 0);
    CHECK(g_raster_probe_record_count == 2);
    CHECK(g_resolve_probe_execute_count == 0);
    REQUIRE(recording_device->state.scopes.size() == 1);
    const auto& scope = recording_device->state.scopes.front().pass;
    REQUIRE(scope.colors.size() == 1);
    CHECK(static_cast<bool>(scope.colors.front().resolve_texture));
    CHECK(recording_device->texture_desc(scope.colors.front().texture).sample_count == 4);
    CHECK(recording_device->texture_desc(scope.colors.front().resolve_texture).sample_count == 1);

    pipeline.destroy();
}

TEST_CASE("first-access resolve suppresses an external target preclear") {
    termin::RenderPipeline pipeline("external-resolve-clear-elision-test");
    REQUIRE(pipeline.is_valid());
    pipeline.add_pass((new MsaaTargetInitializer())->tc_pass_ptr());
    pipeline.add_pass((new RasterFusionProbe("msaa_target_0", "msaa_target_1", TC_RASTER_CLEAR))->tc_pass_ptr());
    pipeline.add_pass((new RasterFusionProbe("msaa_target_1", "msaa_target_2", TC_RASTER_LOAD))->tc_pass_ptr());
    pipeline.add_pass((new ResolveFusionProbe("RT_COLOR", false))->tc_pass_ptr());

    auto device = std::make_unique<ExecutionRecordingDevice>();
    ExecutionRecordingDevice* recording_device = device.get();
    tgfx::TextureDesc output_desc;
    output_desc.width = 16;
    output_desc.height = 16;
    output_desc.format = tgfx::PixelFormat::RGBA16F;
    output_desc.usage = tgfx::TextureUsage::ColorAttachment | tgfx::TextureUsage::CopyDst;
    const tgfx::TextureHandle output = device->create_texture(output_desc);
    auto host = tgfx::GraphicsHost::adopt_isolated_device(std::move(device));

    termin::RenderItemSnapshot snapshot;
    publish_empty_snapshot(snapshot);
    termin::RenderTargetContext target;
    target.name = "ExternalResolveClearElisionTarget";
    target.render_rect = {0, 0, 16, 16};
    target.output_color.texture = output;
    target.clear_color_enabled = true;
    target.clear_linear_color = {0.8f, 0.2f, 0.1f, 1.0f};
    termin::RenderExecution execution;
    execution.pipeline = &pipeline;
    execution.default_render_target = target.name;
    execution.targets.emplace(target.name,
                              termin::RenderExecutionTarget{
                                  .context = &target,
                                  .render_items = &snapshot,
                              });

    termin::RenderEngine engine;
    engine.set_graphics_host(*host);
    engine.execute_pipeline(execution);

    REQUIRE(recording_device->state.scopes.size() == 1);
    const tgfx::RenderPassDesc& scope = recording_device->state.scopes.front().pass;
    REQUIRE(scope.colors.size() == 1);
    CHECK(scope.colors.front().resolve_texture == output);

    pipeline.destroy();
}
