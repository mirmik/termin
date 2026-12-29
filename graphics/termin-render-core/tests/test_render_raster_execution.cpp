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

    struct RasterFixture {
        std::unique_ptr<tgfx::GraphicsHost> host;
        ExecutionRecordingDevice* device;
        termin::RenderEngine engine;
        termin::RenderPipeline pipeline{"raster-execution-test"};
        termin::RenderItemSnapshot snapshot;
        termin::RenderTargetContext target;
        termin::RenderExecution execution;

        RasterFixture() {
            REQUIRE(pipeline.is_valid());
            auto recording = std::make_unique<ExecutionRecordingDevice>();
            device = recording.get();
            host = tgfx::GraphicsHost::adopt_isolated_device(std::move(recording));
            engine.set_graphics_host(*host);
            publish_empty_snapshot(snapshot);
            execution.pipeline = &pipeline;
            add_target(target, "TargetA");
            execution.default_render_target = target.name;
        }

        ~RasterFixture() {
            pipeline.destroy();
        }

        void add_target(termin::RenderTargetContext& context, const char* name) {
            context.name = name;
            context.render_rect = {0, 0, 16, 16};
            execution.targets.emplace(context.name,
                                      termin::RenderExecutionTarget{.context = &context, .render_items = &snapshot});
        }

        tgfx::TextureHandle bind_output(termin::RenderTargetContext& context,
                                        tgfx::PixelFormat format = tgfx::PixelFormat::RGBA16F) {
            tgfx::TextureDesc desc;
            desc.width = desc.height = 16;
            desc.format = format;
            desc.usage = tgfx::TextureUsage::ColorAttachment | tgfx::TextureUsage::CopyDst;
            context.output_color.texture = device->create_texture(desc);
            return context.output_color.texture;
        }

        void add(termin::CxxFramePass* pass) {
            pipeline.add_pass(pass->tc_pass_ptr());
        }

        void add_color_pass() {
            add(new ClearRasterProbe("final_color"));
            termin::ResourceSpec spec;
            spec.resource = "final_color";
            spec.format = "rgba16f";
            spec.size = {16, 16};
            pipeline.add_spec(spec);
        }

        void add_msaa_passes() {
            add(new MsaaTargetInitializer());
            add(new RasterFusionProbe("msaa_target_0", "msaa_target_1", TC_RASTER_CLEAR));
            add(new RasterFusionProbe("msaa_target_1", "msaa_target_2", TC_RASTER_LOAD));
        }

        void run(std::vector<std::string> required_resources = {}) {
            g_raster_probe_execute_count = 0;
            g_raster_probe_record_count = 0;
            g_resolve_probe_execute_count = 0;
            execution.required_resources = std::move(required_resources);
            engine.execute_pipeline(execution);
        }

        const tgfx::RenderPassDesc& single_scope() const {
            REQUIRE(device->state.scopes.size() == 1);
            const auto& pass = device->state.scopes.front().pass;
            REQUIRE(pass.colors.size() == 1);
            return pass;
        }
    };

} // namespace

TEST_CASE("adjacent compatible raster passes fuse with a barrier only when requested") {
    for (bool barrier : {false, true}) {
        RasterFixture fixture;
        fixture.add(new RasterTargetInitializer());
        fixture.add(new RasterFusionProbe("raster_target_0", "raster_target_1", TC_RASTER_CLEAR, barrier));
        fixture.add(new RasterFusionProbe("raster_target_1", "raster_target_2", TC_RASTER_LOAD));
        fixture.run({"raster_target_2"});

        CHECK(g_raster_probe_execute_count == 0);
        CHECK(g_raster_probe_record_count == 2);
        CHECK(fixture.single_scope().colors.front().load == tgfx::LoadOp::Clear);
        CHECK(fixture.device->state.framebuffer_local_barriers == (barrier ? 1u : 0u));
    }
}

TEST_CASE("compatible color export is bound directly to the physical target") {
    RasterFixture fixture;
    fixture.add_color_pass();
    fixture.pipeline.set_color_export("final_color", termin::ColorContent::DisplayLinear);
    const auto output = fixture.bind_output(fixture.target);
    fixture.run();

    const auto& pass = fixture.single_scope();
    CHECK(pass.colors.front().texture == output);
    CHECK(pass.has_depth);
    CHECK(pass.depth.texture);
    CHECK(pass.depth.texture != output);
    const auto& state = fixture.device->state;
    REQUIRE(state.created_textures.size() == 2);
    CHECK(state.created_textures[0].first == output);
    CHECK(state.created_textures[1].second.format == tgfx::PixelFormat::D32F);
    CHECK(state.texture_copies.empty());
}

TEST_CASE("incompatible float color export records one copy epilogue") {
    RasterFixture fixture;
    fixture.add_color_pass();
    fixture.pipeline.set_color_export("final_color", termin::ColorContent::DisplayLinear);
    const auto output = fixture.bind_output(fixture.target, tgfx::PixelFormat::RGBA32F);
    fixture.run();

    const auto internal = fixture.single_scope().colors.front().texture;
    CHECK(internal != output);
    const auto& copies = fixture.device->state.texture_copies;
    REQUIRE(copies.size() == 1);
    CHECK(copies.front().first == internal);
    CHECK(copies.front().second == output);
}

TEST_CASE("one color export resource fans out through epilogues instead of direct rebinding") {
    RasterFixture fixture;
    termin::RenderTargetContext second;
    fixture.add_target(second, "TargetB");
    fixture.add_color_pass();
    fixture.pipeline.set_color_export("final_color", termin::ColorContent::DisplayLinear, fixture.target.name);
    fixture.pipeline.set_color_export("final_color", termin::ColorContent::DisplayLinear, second.name);
    const auto output_a = fixture.bind_output(fixture.target);
    const auto output_b = fixture.bind_output(second);
    fixture.run();

    const auto internal = fixture.single_scope().colors.front().texture;
    CHECK(internal != output_a);
    CHECK(internal != output_b);
    const auto& copies = fixture.device->state.texture_copies;
    REQUIRE(copies.size() == 2);
    CHECK(copies[0].first == internal);
    CHECK(copies[0].second == output_a);
    CHECK(copies[1].first == internal);
    CHECK(copies[1].second == output_b);
}

TEST_CASE("compatible raster clear metadata becomes the physical scope load operation") {
    RasterFixture fixture;
    fixture.add(new ClearRasterProbe("clear_target"));
    fixture.run({"clear_target"});

    CHECK(g_raster_probe_execute_count == 0);
    CHECK(g_raster_probe_record_count == 1);
    const auto& scope = fixture.single_scope();
    CHECK(scope.colors.front().load == tgfx::LoadOp::Clear);
    CHECK(scope.colors.front().clear_color.r == guard::Approx(0.25f));
    CHECK(scope.colors.front().clear_color.g == guard::Approx(0.5f));
    CHECK(scope.colors.front().clear_color.b == guard::Approx(0.75f));
    CHECK(scope.has_depth);
    CHECK(scope.depth.load == tgfx::LoadOp::Clear);
    CHECK(scope.depth.clear_depth == guard::Approx(0.5f));
}

TEST_CASE("resource read before raster write keeps the standalone clear") {
    RasterFixture fixture;
    fixture.add(new ClearedResourceReadProbe("clear_target", "clear_target_after_read"));
    fixture.add(new RasterFusionProbe("clear_target_after_read", "clear_target_after_raster", TC_RASTER_LOAD));
    fixture.run({"clear_target_after_raster"});

    const auto& scopes = fixture.device->state.scopes;
    REQUIRE(scopes.size() == 2);
    const auto& clear_scope = scopes[0].pass;
    REQUIRE(clear_scope.colors.size() == 1);
    CHECK(clear_scope.colors.front().load == tgfx::LoadOp::Clear);
    CHECK(clear_scope.has_depth);
    CHECK(clear_scope.depth.load == tgfx::LoadOp::Clear);
    const auto& raster_scope = scopes[1].pass;
    REQUIRE(raster_scope.colors.size() == 1);
    CHECK(raster_scope.colors.front().load == tgfx::LoadOp::Load);
}

TEST_CASE("compatible resolve is absorbed into the fused raster scope") {
    RasterFixture fixture;
    fixture.add_msaa_passes();
    fixture.add(new ResolveFusionProbe());
    fixture.run({"resolved_target"});

    CHECK(g_raster_probe_execute_count == 0);
    CHECK(g_raster_probe_record_count == 2);
    CHECK(g_resolve_probe_execute_count == 0);
    const auto& color = fixture.single_scope().colors.front();
    CHECK(static_cast<bool>(color.resolve_texture));
    CHECK(fixture.device->texture_desc(color.texture).sample_count == 4);
    CHECK(fixture.device->texture_desc(color.resolve_texture).sample_count == 1);
}

TEST_CASE("first-access resolve suppresses an external target preclear") {
    RasterFixture fixture;
    fixture.add_msaa_passes();
    fixture.add(new ResolveFusionProbe("RT_COLOR", false));
    const auto output = fixture.bind_output(fixture.target);
    fixture.target.clear_color_enabled = true;
    fixture.target.clear_linear_color = {0.8f, 0.2f, 0.1f, 1.0f};
    fixture.run();

    CHECK(fixture.single_scope().colors.front().resolve_texture == output);
}
