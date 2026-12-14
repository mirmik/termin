#include "guard_main.h"
#include "pipeline_test_support.hpp"
#include "termin/editor/frame_graph_debugger_source.hpp"
#include "termin/editor/frame_graph_debugger_view.hpp"
#include "termin/render/frame_graph_capture.hpp"
#include "termin/render/frame_graph_schedule.hpp"
#include "termin/render/frame_graph_debugger.hpp"
#include "termin/render/frame_pass.hpp"
#include "termin/render/graph_compiler.hpp"
#include "termin/render/render_attachment_context.hpp"
#include "termin/render/rendering_manager.hpp"
#include "termin/render/tc_pass.hpp"
#include "termin/render/tc_pipeline_template.hpp"
#include "termin/render/tc_scene_render_ext.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
#include <set>
#include <string>
#include <tcbase/trent/json.h>
#include <tgfx/tgfx_texture_handle.hpp>

extern "C" {
#include "core/tc_component.h"
#include "core/tc_entity_pool.h"
#include "core/tc_entity_pool_registry.h"
#include "core/tc_render_lifecycle.h"
#include "core/tc_scene.h"
#include "core/tc_scene_render_mount.h"
#include "inspect/tc_inspect_pass_adapter.h"
#include "render/tc_display.h"
#include "render/tc_frame_graph.h"
#include "render/tc_pass.h"
#include "render/tc_pipeline.h"
#include "render/tc_pipeline_pool.h"
#include "render/tc_pipeline_template_registry.h"
#include "render/tc_render_target.h"
#include "render/tc_render_target_pool.h"
#include "render/tc_viewport.h"
#include "render/tc_viewport_pool.h"
#include "tgfx/resources/tc_texture.h"
#include "tgfx/resources/tc_texture_registry.h"
}

#include <termin/gui_native/box_layout.hpp>
#include <termin/gui_native/combo_box.hpp>

#include <termin/gui_native/canvas.hpp>
#include <termin/gui_native/status_bar.hpp>
#include <termin/gui_native/tc_document.hpp>

using termin::FrameGraphDebugger;
using termin::FrameGraphDebuggerMode;
using termin::FrameGraphDebuggerState;
using termin::FrameGraphDebuggerSuspendReason;
using termin::FrameGraphDebuggerView;
using termin::RenderingManager;
using termin::RenderPipeline;
using termin::RenderTopology;
using termin::ResourceSpec;
using termin::TcPipelineTemplate;
using termin::test::make_empty_pipeline_template;

TEST_CASE("Framegraph preview dimensions preserve aspect ratio under a long-edge bound") {
    CHECK(termin::bounded_frame_graph_capture_dimensions(3840, 2160, 960) == std::make_pair(960, 540));
    CHECK(termin::bounded_frame_graph_capture_dimensions(800, 1200, 600) == std::make_pair(400, 600));
    CHECK(termin::bounded_frame_graph_capture_dimensions(320, 200, 960) == std::make_pair(320, 200));
    CHECK(termin::bounded_frame_graph_capture_dimensions(1, 4096, 1) == std::make_pair(1, 1));
}

namespace {

    class TestFrameGraphDebuggerSource final : public termin::IFrameGraphDebuggerSource {
    public:
        TestFrameGraphDebuggerSource() {
            state_ = std::make_shared<termin::FrameGraphDebuggerSnapshot>();
            state_->revision = 9;
            state_->state = FrameGraphDebuggerState::Error;
            state_->status_detail = "transport failed";
        }

        std::shared_ptr<const termin::FrameGraphDebuggerSnapshot> snapshot() const override {
            return state_;
        }
        bool refresh() override {
            ++refresh_count;
            return true;
        }
        void finish_frame() override {
            ++finish_count;
        }
        void connect() override {
            ++connect_count;
        }
        void disconnect() override {
            ++disconnect_count;
        }
        void close() override {
            ++close_count;
        }
        bool select_target(std::uint64_t) override {
            return false;
        }
        bool select_pass(std::optional<std::uint64_t>) override {
            return false;
        }
        void set_mode(FrameGraphDebuggerMode mode) override {
            state_->mode = mode;
        }
        void set_selected_symbol(const std::string& value) override {
            state_->selected_symbol = value;
        }
        void set_selected_resource(const std::string& value) override {
            state_->selected_resource = value;
        }
        void set_channel_mode(int value) override {
            state_->channel_mode = value;
        }
        void set_paused(bool value) override {
            state_->paused = value;
        }
        void set_highlight_hdr(bool value) override {
            state_->highlight_hdr = value;
        }
        std::string analyze_hdr() override {
            return "No capture available";
        }
        bool render_image(tgfx::RenderContext2&,
                          tgfx::TextureHandle,
                          termin::FrameGraphDebuggerImageKind,
                          std::uint32_t,
                          std::uint32_t,
                          int,
                          bool) override {
            return false;
        }
        std::vector<std::uint8_t> read_depth_normalized(tgfx::IRenderDevice&, int*, int*) override {
            return {};
        }

        int refresh_count = 0;
        int finish_count = 0;
        int connect_count = 0;
        int disconnect_count = 0;
        int close_count = 0;

    private:
        std::shared_ptr<termin::FrameGraphDebuggerSnapshot> state_;
    };

    struct RenderLifecycleCounter {
        tc_component component;
        int attach_count = 0;
        int detach_count = 0;
        bool attach_context_valid = false;
        bool detach_context_valid = false;
        bool detach_saw_pipeline = false;
        std::optional<termin::RenderAttachmentContext> retained_context;
    };

    void lifecycle_counter_on_render_attach(tc_component* component, const tc_render_attachment_context* context) {
        auto* counter = reinterpret_cast<RenderLifecycleCounter*>(component);
        counter->attach_count++;
        counter->attach_context_valid = tc_render_attachment_context_valid(context);
        counter->retained_context = *reinterpret_cast<const termin::RenderAttachmentContext*>(context);
    }

    void lifecycle_counter_on_render_detach(tc_component* component, const tc_render_attachment_context* context) {
        auto* counter = reinterpret_cast<RenderLifecycleCounter*>(component);
        counter->detach_count++;
        counter->detach_context_valid = tc_render_attachment_context_valid(context);
        counter->detach_saw_pipeline =
            tc_pipeline_handle_valid(tc_render_attachment_context_get_pipeline(context, "lifecycle-template"));
        counter->retained_context = *reinterpret_cast<const termin::RenderAttachmentContext*>(context);
    }

    const tc_render_lifecycle_vtable lifecycle_counter_render_vtable = {
        .on_render_attach = lifecycle_counter_on_render_attach,
        .on_render_detach = lifecycle_counter_on_render_detach,
    };

    RenderLifecycleCounter make_render_lifecycle_counter() {
        RenderLifecycleCounter counter;
        tc_component_init(&counter.component, nullptr);
        REQUIRE(tc_render_lifecycle_capability_attach(&counter.component, &lifecycle_counter_render_vtable, &counter));
        return counter;
    }

    class FrameGraphDebuggerProbePass final : public termin::CxxFramePass {
    public:
        FrameGraphDebuggerProbePass() {
            pass_name_set("DebuggerProbe");
        }

        std::set<const char*> compute_reads() const override {
            return {"input_color"};
        }

        std::set<const char*> compute_writes() const override {
            return {"probe_color"};
        }

        std::vector<std::string> get_internal_symbols() const override {
            return {"before_probe", "after_probe"};
        }
    };

} // namespace

TEST_CASE("RenderingManager detach_scene removes attached scene") {
    RenderTopology topology;
    RenderingManager manager(topology);

    tc_scene_handle scene = tc_scene_new();
    REQUIRE(tc_scene_handle_valid(scene));
    tc_scene_set_name(scene, "rendering-manager-test");

    manager.attach_scene_full(scene);
    REQUIRE_EQ(manager.attached_scenes().size(), 1u);
    CHECK(tc_scene_handle_eq(manager.attached_scenes()[0], scene));

    manager.detach_scene(scene);
    CHECK_EQ(manager.attached_scenes().size(), 0u);

    manager.attach_scene_full(scene);
    REQUIRE_EQ(manager.attached_scenes().size(), 1u);

    manager.detach_scene_full(scene);
    CHECK_EQ(manager.attached_scenes().size(), 0u);

    tc_scene_free(scene);
}

TEST_CASE("RenderingManager render lifecycle notifications are not duplicated") {
    RenderTopology topology;
    RenderingManager manager(topology);
    tc_scene_render_mount_extension_init();

    tc_scene_handle scene = tc_scene_new();
    REQUIRE(tc_scene_handle_valid(scene));
    tc_scene_set_name(scene, "rendering-manager-lifecycle-test");

    tc_entity_pool* pool = tc_scene_entity_pool(scene);
    REQUIRE(pool != nullptr);
    tc_entity_id entity = tc_entity_pool_alloc(pool, "LifecycleEntity");
    REQUIRE(tc_entity_id_valid(entity));

    RenderLifecycleCounter counter = make_render_lifecycle_counter();
    tc_entity_pool_add_component(pool, entity, &counter.component);

    TcPipelineTemplate pipeline = make_empty_pipeline_template("lifecycle-template");
    REQUIRE(pipeline.is_valid());
    REQUIRE(tc_scene_add_pipeline_template(scene, pipeline.handle));

    manager.attach_scene(scene);
    CHECK_EQ(counter.attach_count, 1);
    CHECK_EQ(counter.detach_count, 0);
    CHECK(counter.attach_context_valid);
    REQUIRE(counter.retained_context.has_value());
    CHECK(counter.retained_context->valid());

    manager.attach_scene(scene);
    CHECK_EQ(counter.attach_count, 2);
    CHECK_EQ(counter.detach_count, 1);
    CHECK(counter.retained_context->valid());

    manager.detach_scene(scene);
    CHECK_EQ(counter.attach_count, 2);
    CHECK_EQ(counter.detach_count, 2);
    CHECK(counter.detach_context_valid);
    CHECK(counter.detach_saw_pipeline);
    CHECK(!counter.retained_context->valid());

    tc_scene_free(scene);
}

TEST_CASE("Scene render mount strongly owns canonical pipeline templates") {
    tc_scene_render_mount_extension_init();
    tc_scene_handle scene = tc_scene_new();
    REQUIRE(tc_scene_handle_valid(scene));

    TcPipelineTemplate external = make_empty_pipeline_template("mounted-resource");
    const tc_pipeline_template_handle original = external.handle;
    REQUIRE(tc_scene_add_pipeline_template(scene, original));
    REQUIRE(tc_pipeline_template_get(original)->header.ref_count == 2);

    external = TcPipelineTemplate();
    REQUIRE(tc_pipeline_template_is_valid(original));
    REQUIRE(tc_pipeline_template_get(original)->header.ref_count == 1);

    TcPipelineTemplate mounted = termin::scene_pipeline_template_at(termin::TcSceneRef(scene), 0);
    REQUIRE(mounted.is_valid());
    CHECK(std::string(mounted.name()) == "mounted-resource");
    REQUIRE(tc_pipeline_template_get(original)->header.ref_count == 2);

    tc_scene_clear_pipeline_templates(scene);
    REQUIRE(tc_pipeline_template_is_valid(original));
    REQUIRE(tc_pipeline_template_get(original)->header.ref_count == 1);
    tc_scene_free(scene);

    mounted = TcPipelineTemplate();
    CHECK_FALSE(tc_pipeline_template_is_valid(original));
}

TEST_CASE("RenderingManager preserves host viewport until forced scene teardown") {
    RenderTopology topology;
    RenderingManager manager(topology);
    tc_scene_handle scene = tc_scene_new();
    REQUIRE(tc_scene_handle_valid(scene));

    tc_display_handle editor_display = tc_display_new("HostDisplay", nullptr);
    REQUIRE(tc_display_handle_valid(editor_display));
    tc_viewport_handle editor_viewport = tc_viewport_new("HostViewport", scene);
    REQUIRE(tc_viewport_handle_valid(editor_viewport));
    tc_display_add_viewport(editor_display, editor_viewport);
    manager.add_editor_display(editor_display);

    manager.attach_scene(scene);
    manager.detach_scene_full(scene);

    CHECK_EQ(tc_display_get_viewport_count(editor_display), 1u);
    CHECK_EQ(topology.viewports(scene).size(), 1u);
    CHECK(!topology.is_attached(scene));

    manager.detach_scene_full(scene, true);
    CHECK_EQ(tc_display_get_viewport_count(editor_display), 0u);
    CHECK(topology.viewports(scene).empty());

    manager.remove_editor_display(editor_display);
    tc_display_free(editor_display);
    tc_scene_free(scene);
}

TEST_CASE("FrameGraphDebugger polls live RenderingManager targets") {
    RenderTopology topology;
    RenderingManager manager(topology);
    tc_scene_handle scene = tc_scene_new();
    REQUIRE(tc_scene_handle_valid(scene));
    tc_display_handle display = tc_display_new("DebugDisplay", nullptr);
    REQUIRE(tc_display_handle_valid(display));
    tc_render_target_handle target = tc_render_target_new("DebugTarget");
    REQUIRE(tc_render_target_handle_valid(target));
    tc_render_target_set_scene(target, scene);
    tc_pipeline_handle pipeline = tc_pipeline_create("DebugPipeline");
    REQUIRE(tc_pipeline_handle_valid(pipeline));
    tc_render_target_set_pipeline(target, pipeline);
    tc_viewport_handle viewport = tc_viewport_new("DebugViewport", scene);
    REQUIRE(tc_viewport_handle_valid(viewport));
    tc_viewport_set_render_target(viewport, target);
    tc_display_add_viewport(display, viewport);
    manager.add_editor_display(display);

    FrameGraphDebugger debugger(manager);
    REQUIRE_EQ(debugger.targets().size(), 1u);
    CHECK(tc_viewport_handle_eq(debugger.targets()[0].id.viewport, viewport));
    CHECK(tc_render_target_handle_eq(debugger.targets()[0].id.render_target, target));
    CHECK(debugger.targets()[0].pipeline.index == pipeline.index);
    CHECK(debugger.targets()[0].pipeline.generation == pipeline.generation);
    CHECK(debugger.targets()[0].renderable);
    CHECK(debugger.select_target_at(0));
    CHECK(debugger.state() == FrameGraphDebuggerState::Bound);
    CHECK(debugger.resolved_pipeline().index == pipeline.index);
    CHECK(debugger.resolved_pipeline().generation == pipeline.generation);

    debugger.close();
    debugger.close();
    CHECK(debugger.state() == FrameGraphDebuggerState::Unbound);
    CHECK(debugger.targets().empty());
    CHECK_FALSE(debugger.refresh());
    CHECK_FALSE(debugger.select_target_at(0));
    CHECK_FALSE(debugger.capture_tex());

    manager.remove_editor_display(display);
    tc_display_remove_viewport(display, viewport);
    tc_viewport_free(viewport);
    tc_pipeline_destroy(pipeline);
    tc_render_target_free(target);
    tc_display_free(display);
    tc_scene_free(scene);
}

TEST_CASE("FrameGraphDebuggerView builds a stable C++ tool tree and keeps document lifecycle explicit") {
    RenderTopology topology;
    RenderingManager manager(topology);
    FrameGraphDebugger debugger(manager);
    const tc_ui_document_handle handle = tc_ui_document_create();
    REQUIRE(tc_ui_document_is_valid(handle));
    termin::gui_native::TcDocument document(handle);
    int render_requests = 0;

    FrameGraphDebuggerView view(document, debugger, [&render_requests]() { ++render_requests; });
    REQUIRE_EQ(tc_ui_document_root_count(handle), 1u);
    CHECK_EQ(std::string(view.root_widget()->stable_id()), "editor.framegraph-debugger");
    CHECK_EQ(std::string(view.target_combo()->stable_id()), "editor.framegraph.target");
    CHECK_EQ(std::string(view.mode_combo()->stable_id()), "editor.framegraph.mode");
    CHECK_EQ(std::string(view.pass_combo()->stable_id()), "editor.framegraph.pass");
    CHECK_EQ(std::string(view.symbol_combo()->stable_id()), "editor.framegraph.symbol");
    CHECK_EQ(std::string(view.resource_combo()->stable_id()), "editor.framegraph.resource");
    CHECK_EQ(std::string(view.main_sampling_combo()->stable_id()), "editor.framegraph.main-sampling");
    CHECK_EQ(std::string(view.depth_sampling_combo()->stable_id()), "editor.framegraph.depth-sampling");
    CHECK_EQ(view.main_sampling_combo()->selected_index(), 0);
    CHECK_EQ(view.depth_sampling_combo()->selected_index(), 0);
    CHECK_EQ(view.main_preview_canvas()->texture_sampling(), TC_UI_TEXTURE_SAMPLING_LINEAR);
    CHECK_EQ(view.depth_preview_canvas()->texture_sampling(), TC_UI_TEXTURE_SAMPLING_LINEAR);

    view.main_sampling_combo()->set_selected_index(1);
    CHECK_EQ(view.main_preview_canvas()->texture_sampling(), TC_UI_TEXTURE_SAMPLING_NEAREST);
    CHECK_EQ(view.depth_preview_canvas()->texture_sampling(), TC_UI_TEXTURE_SAMPLING_LINEAR);
    view.depth_sampling_combo()->set_selected_index(1);
    CHECK_EQ(view.depth_preview_canvas()->texture_sampling(), TC_UI_TEXTURE_SAMPLING_NEAREST);
    view.main_sampling_combo()->set_selected_index(0);
    CHECK_EQ(view.main_preview_canvas()->texture_sampling(), TC_UI_TEXTURE_SAMPLING_LINEAR);

    CHECK(view.activate());
    CHECK(view.active());
    CHECK_EQ(view.state_status()->text(), "Unbound");
    view.mode_combo()->set_selected_index(1);
    CHECK(debugger.mode() == FrameGraphDebuggerMode::BetweenPasses);
    CHECK_FALSE(view.inside_panel()->visible());
    CHECK(view.between_panel()->visible());
    CHECK(render_requests > 0);

    const tc_widget_handle root = view.root_handle();
    view.close();
    CHECK(view.closed());
    CHECK_FALSE(tc_ui_document_is_alive(handle, root));
    CHECK(tc_ui_document_is_valid(handle));
    tc_ui_document_destroy(handle);
}

TEST_CASE("FrameGraphDebuggerView projects source errors and closes the source session") {
    const tc_ui_document_handle handle = tc_ui_document_create();
    termin::gui_native::TcDocument document(handle);
    auto source = std::make_shared<TestFrameGraphDebuggerSource>();
    FrameGraphDebuggerView view(document, source);

    CHECK(view.activate());
    CHECK_EQ(view.state_status()->text(), "Error: transport failed");
    CHECK_EQ(source->refresh_count, 1);
    CHECK_EQ(source->connect_count, 1);
    CHECK(view.update());
    CHECK_EQ(source->finish_count, 1);
    CHECK_EQ(source->refresh_count, 2);

    view.close();
    CHECK_EQ(source->disconnect_count, 1);
    CHECK_EQ(source->close_count, 1);
    tc_ui_document_destroy(handle);
}

TEST_CASE("LocalFrameGraphDebuggerSource projects values, commands, revisions and teardown") {
    RenderTopology topology;
    RenderingManager manager(topology);
    tc_scene_handle scene = tc_scene_new();
    tc_render_target_handle target = tc_render_target_new("SourceTarget");
    tc_render_target_set_scene(target, scene);
    tc_pipeline_handle pipeline_handle = tc_pipeline_create("SourcePipeline");
    RenderPipeline pipeline(pipeline_handle);
    pipeline.add_pass((new FrameGraphDebuggerProbePass())->tc_pass_ptr());
    tc_render_target_set_pipeline(target, pipeline_handle);
    tc_viewport_handle viewport = tc_viewport_new("SourceViewport", scene);
    tc_viewport_set_render_target(viewport, target);
    tc_display_handle display = tc_display_new("SourceDisplay", nullptr);
    tc_display_add_viewport(display, viewport);
    manager.add_editor_display(display);

    FrameGraphDebugger debugger(manager);
    auto source = termin::make_local_frame_graph_debugger_source(debugger);
    auto snapshot = source->snapshot();
    REQUIRE_EQ(snapshot->targets.size(), 1u);
    CHECK(snapshot->targets[0].id != 0);
    CHECK_EQ(snapshot->targets[0].label, "SourceDisplay / SourceViewport / SourceTarget");
    REQUIRE_EQ(snapshot->passes.size(), 1u);
    CHECK_EQ(snapshot->passes[0].authored_index, 0u);
    CHECK_EQ(snapshot->passes[0].name, "DebuggerProbe");
    REQUIRE_EQ(snapshot->passes[0].internal_symbols.size(), 2u);

    const std::uint64_t initial_revision = snapshot->revision;
    CHECK(source->select_target(snapshot->targets[0].id));
    CHECK(source->select_pass(snapshot->passes[0].id));
    source->set_selected_symbol("before_probe");
    source->set_mode(FrameGraphDebuggerMode::BetweenPasses);
    REQUIRE_FALSE(source->snapshot()->resources.empty());
    source->set_selected_resource(source->snapshot()->resources.front());
    source->set_channel_mode(3);
    source->set_paused(true);
    source->set_highlight_hdr(true);
    snapshot = source->snapshot();
    CHECK(snapshot->revision > initial_revision);
    CHECK_EQ(snapshot->selected_symbol, "before_probe");
    CHECK(snapshot->mode == FrameGraphDebuggerMode::BetweenPasses);
    CHECK_FALSE(snapshot->selected_resource.empty());
    CHECK_EQ(snapshot->channel_mode, 3);
    CHECK(snapshot->paused);
    CHECK(snapshot->highlight_hdr);
    CHECK_FALSE(source->select_target(0));
    CHECK_FALSE(source->select_pass(0));

    manager.remove_editor_display(display);
    CHECK(source->refresh());
    snapshot = source->snapshot();
    CHECK(snapshot->state == FrameGraphDebuggerState::Suspended);
    CHECK(snapshot->suspend_reason == FrameGraphDebuggerSuspendReason::TargetRemoved);

    source->close();
    snapshot = source->snapshot();
    CHECK(snapshot->state == FrameGraphDebuggerState::Unbound);
    CHECK_EQ(snapshot->status_detail, "local source closed");
    CHECK_FALSE(snapshot->main_image.available);
    CHECK_FALSE(snapshot->depth_image.available);
    CHECK_FALSE(source->refresh());

    tc_display_remove_viewport(display, viewport);
    tc_viewport_free(viewport);
    tc_pipeline_destroy(pipeline_handle);
    tc_render_target_free(target);
    tc_display_free(display);
    tc_scene_free(scene);
}

TEST_CASE("FrameGraphDebuggerView projects topology, actions, selection and suspension") {
    RenderTopology topology;
    RenderingManager manager(topology);
    tc_scene_handle scene = tc_scene_new();
    tc_render_target_handle target = tc_render_target_new("DebugTarget");
    tc_render_target_set_scene(target, scene);
    tc_pipeline_handle pipeline_handle = tc_pipeline_create("DebugPipeline");
    RenderPipeline pipeline(pipeline_handle);
    pipeline.add_pass((new FrameGraphDebuggerProbePass())->tc_pass_ptr());
    tc_render_target_set_pipeline(target, pipeline_handle);
    tc_viewport_handle viewport = tc_viewport_new("DebugViewport", scene);
    tc_viewport_set_render_target(viewport, target);
    tc_display_handle display = tc_display_new("DebugDisplay", nullptr);
    tc_display_add_viewport(display, viewport);
    manager.add_editor_display(display);

    FrameGraphDebugger debugger(manager);
    const tc_ui_document_handle handle = tc_ui_document_create();
    termin::gui_native::TcDocument document(handle);
    FrameGraphDebuggerView view(document, debugger);

    REQUIRE(view.activate());
    REQUIRE(debugger.selected_target_index().has_value());
    CHECK_EQ(*debugger.selected_target_index(), 0u);
    REQUIRE(debugger.selected_pass_index().has_value());
    CHECK_EQ(*debugger.selected_pass_index(), 0u);
    CHECK_EQ(debugger.selected_symbol(), "before_probe");
    REQUIRE_EQ(view.pass_indices().size(), 1u);
    CHECK_EQ(view.pass_indices()[0], 0u);
    CHECK_EQ(view.target_combo()->selected_index(), 0);
    CHECK_EQ(view.pass_combo()->selected_index(), 0);

    view.mode_combo()->set_selected_index(1);
    REQUIRE(view.resource_combo()->item_count() > 0);
    view.resource_combo()->set_selected_index(0);
    const std::string selected_resource = debugger.selected_resource();
    CHECK_FALSE(selected_resource.empty());
    CHECK(view.show_resource(selected_resource));
    CHECK(debugger.mode() == FrameGraphDebuggerMode::BetweenPasses);

    manager.remove_editor_display(display);
    CHECK(view.update());
    CHECK(debugger.state() == FrameGraphDebuggerState::Suspended);
    CHECK_EQ(view.state_status()->text(), "Suspended: target removed");
    CHECK_EQ(debugger.selected_resource(), selected_resource);

    view.close();
    tc_ui_document_destroy(handle);
    tc_display_remove_viewport(display, viewport);
    tc_viewport_free(viewport);
    tc_pipeline_destroy(pipeline_handle);
    tc_render_target_free(target);
    tc_display_free(display);
    tc_scene_free(scene);
}

TEST_CASE("FrameGraphDebugger owns pass symbol and resource selection") {
    RenderTopology topology;
    RenderingManager manager(topology);
    tc_scene_handle scene = tc_scene_new();
    tc_render_target_handle target = tc_render_target_new("DebugTarget");
    tc_render_target_set_scene(target, scene);
    tc_pipeline_handle pipeline_handle = tc_pipeline_create("DebugPipeline");
    RenderPipeline pipeline(pipeline_handle);
    pipeline.add_pass((new FrameGraphDebuggerProbePass())->tc_pass_ptr());
    tc_render_target_set_pipeline(target, pipeline_handle);
    tc_viewport_handle viewport = tc_viewport_new("DebugViewport", scene);
    tc_viewport_set_render_target(viewport, target);
    tc_display_handle display = tc_display_new("DebugDisplay", nullptr);
    tc_display_add_viewport(display, viewport);
    manager.add_editor_display(display);

    FrameGraphDebugger debugger(manager);
    REQUIRE_EQ(debugger.passes().size(), 1u);
    CHECK_EQ(debugger.passes()[0].name, "DebuggerProbe");
    REQUIRE_EQ(debugger.passes()[0].reads.size(), 1u);
    CHECK_EQ(debugger.passes()[0].reads[0], "input_color");
    REQUIRE_EQ(debugger.passes()[0].writes.size(), 1u);
    CHECK_EQ(debugger.passes()[0].writes[0], "probe_color");
    REQUIRE_EQ(debugger.passes()[0].internal_symbols.size(), 2u);
    CHECK_EQ(debugger.passes()[0].internal_symbols[0], "after_probe");
    CHECK_EQ(debugger.passes()[0].internal_symbols[1], "before_probe");

    debugger.set_selected_pass(0);
    CHECK_EQ(debugger.selected_pass_name(), "DebuggerProbe");
    CHECK_EQ(debugger.selected_symbol(), "before_probe");
    CHECK(debugger.request_internal(0, "after_probe"));
    CHECK(debugger.mode() == FrameGraphDebuggerMode::InsidePass);
    CHECK(debugger.state() == FrameGraphDebuggerState::WaitingFrame);
    CHECK_FALSE(debugger.request_internal(0, "missing"));

    debugger.set_selected_resource("probe_color");
    debugger.set_mode(FrameGraphDebuggerMode::BetweenPasses);
    CHECK_EQ(debugger.selected_resource(), "probe_color");
    CHECK_EQ(debugger.requested_resource(), "probe_color");
    CHECK(debugger.state() == FrameGraphDebuggerState::WaitingFrame);

    manager.remove_editor_display(display);
    tc_display_remove_viewport(display, viewport);
    tc_viewport_free(viewport);
    tc_pipeline_destroy(pipeline_handle);
    tc_render_target_free(target);
    tc_display_free(display);
    tc_scene_free(scene);
}

TEST_CASE("FrameGraphDebugger reconciles pipeline replacement and target removal") {
    RenderTopology topology;
    RenderingManager manager(topology);
    tc_scene_handle scene = tc_scene_new();
    REQUIRE(tc_scene_handle_valid(scene));
    tc_display_handle display = tc_display_new("DebugDisplay", nullptr);
    REQUIRE(tc_display_handle_valid(display));
    tc_render_target_handle target = tc_render_target_new("DebugTarget");
    REQUIRE(tc_render_target_handle_valid(target));
    tc_render_target_set_scene(target, scene);
    tc_pipeline_handle first_pipeline = tc_pipeline_create("FirstPipeline");
    REQUIRE(tc_pipeline_handle_valid(first_pipeline));
    tc_render_target_set_pipeline(target, first_pipeline);
    tc_viewport_handle viewport = tc_viewport_new("DebugViewport", scene);
    REQUIRE(tc_viewport_handle_valid(viewport));
    tc_viewport_set_render_target(viewport, target);
    tc_display_add_viewport(display, viewport);
    manager.add_editor_display(display);

    FrameGraphDebugger debugger(manager);
    REQUIRE(debugger.select_target_at(0));
    debugger.request_resource("probe_color");
    CHECK(debugger.state() == FrameGraphDebuggerState::WaitingFrame);
    const uint64_t first_request_generation = debugger.request_generation();

    tc_pipeline_handle second_pipeline = tc_pipeline_create("SecondPipeline");
    REQUIRE(tc_pipeline_handle_valid(second_pipeline));
    tc_render_target_set_pipeline(target, second_pipeline);
    CHECK(debugger.refresh());
    CHECK(debugger.state() == FrameGraphDebuggerState::WaitingFrame);
    CHECK(debugger.resolved_pipeline().index == second_pipeline.index);
    CHECK(debugger.resolved_pipeline().generation == second_pipeline.generation);
    CHECK(debugger.request_generation() > first_request_generation);

    manager.remove_editor_display(display);
    CHECK(debugger.refresh());
    CHECK(debugger.state() == FrameGraphDebuggerState::Suspended);
    CHECK(debugger.suspend_reason() == FrameGraphDebuggerSuspendReason::TargetRemoved);
    CHECK_FALSE(tc_pipeline_handle_valid(debugger.resolved_pipeline()));

    tc_display_remove_viewport(display, viewport);
    tc_viewport_free(viewport);
    tc_pipeline_destroy(first_pipeline);
    tc_pipeline_destroy(second_pipeline);
    tc_render_target_free(target);
    tc_display_free(display);
    tc_scene_free(scene);
}

TEST_CASE("FrameGraphDebugger exact target follows recreated viewport only on connect") {
    RenderTopology topology;
    RenderingManager manager(topology);
    tc_scene_handle scene = tc_scene_new();
    REQUIRE(tc_scene_handle_valid(scene));
    tc_display_handle display = tc_display_new("DebugDisplay", nullptr);
    REQUIRE(tc_display_handle_valid(display));
    tc_render_target_handle target = tc_render_target_new("DebugTarget");
    REQUIRE(tc_render_target_handle_valid(target));
    tc_render_target_set_scene(target, scene);
    tc_pipeline_handle pipeline = tc_pipeline_create("DebugPipeline");
    REQUIRE(tc_pipeline_handle_valid(pipeline));
    tc_render_target_set_pipeline(target, pipeline);
    tc_viewport_handle first_viewport = tc_viewport_new("DebugViewport", scene);
    REQUIRE(tc_viewport_handle_valid(first_viewport));
    tc_viewport_set_render_target(first_viewport, target);
    tc_display_add_viewport(display, first_viewport);
    manager.add_editor_display(display);

    FrameGraphDebugger debugger(manager);
    REQUIRE(debugger.select_target_at(0));
    const auto exact_id = debugger.targets()[0].id;

    manager.remove_editor_display(display);
    tc_display_remove_viewport(display, first_viewport);
    tc_viewport_free(first_viewport);

    tc_viewport_handle replacement = tc_viewport_new("DebugViewport", scene);
    REQUIRE(tc_viewport_handle_valid(replacement));
    tc_viewport_set_render_target(replacement, target);
    tc_display_add_viewport(display, replacement);
    manager.add_editor_display(display);

    CHECK(debugger.refresh());
    REQUIRE_EQ(debugger.targets().size(), 1u);
    CHECK_FALSE(debugger.targets()[0].id == exact_id);
    CHECK(debugger.state() == FrameGraphDebuggerState::Suspended);
    CHECK(debugger.suspend_reason() == FrameGraphDebuggerSuspendReason::TargetRemoved);

    debugger.connect();
    REQUIRE(debugger.selected_target_index().has_value());
    CHECK_EQ(*debugger.selected_target_index(), 0u);
    CHECK(debugger.targets()[0].id == debugger.selected_target()->id);
    CHECK(debugger.state() == FrameGraphDebuggerState::Bound);
    CHECK(debugger.suspend_reason() == FrameGraphDebuggerSuspendReason::None);

    manager.remove_editor_display(display);
    tc_display_remove_viewport(display, replacement);
    tc_viewport_free(replacement);
    tc_pipeline_destroy(pipeline);
    tc_render_target_free(target);
    tc_display_free(display);
    tc_scene_free(scene);
}

TEST_CASE("RenderingManager rolls back partial topology when pipeline attach fails") {
    RenderTopology topology;
    RenderingManager manager(topology);
    tc_scene_render_mount_extension_init();

    const size_t baseline_targets = tc_render_target_pool_count();
    tc_scene_handle scene = tc_scene_new();
    REQUIRE(tc_scene_handle_valid(scene));

    tc_render_target_config target_config;
    tc_render_target_config_init(&target_config);
    target_config.name = "RollbackTarget";
    tc_scene_add_render_target_config(scene, &target_config);

    TcPipelineTemplate first = make_empty_pipeline_template("rollback-template");
    TcPipelineTemplate duplicate = TcPipelineTemplate::declare("rollback-template-duplicate-uuid", "rollback-template");
    tc_pipeline_template_payload_desc duplicate_payload = {};
    duplicate_payload.descriptor_version = TC_PIPELINE_TEMPLATE_DESCRIPTOR_VERSION;
    duplicate_payload.execution_model = TC_PIPELINE_EXECUTION_SINGLE_VIEW;
    duplicate_payload.name = "rollback-template";
    REQUIRE(tc_pipeline_template_set_payload(duplicate.get(), &duplicate_payload));
    REQUIRE(tc_scene_add_pipeline_template(scene, first.handle));
    REQUIRE(tc_scene_add_pipeline_template(scene, duplicate.handle));

    CHECK(manager.attach_scene_full(scene).empty());
    CHECK(!topology.is_attached(scene));
    CHECK(topology.render_targets(scene).empty());
    CHECK(manager.managed_render_targets().empty());
    CHECK_EQ(tc_render_target_pool_count(), baseline_targets);

    tc_scene_free(scene);
}

TEST_CASE("RenderTopology preserves live pipelines when replacement instantiation fails") {
    RenderTopology topology;
    tc_scene_render_mount_extension_init();
    tc_scene_handle scene = tc_scene_new();
    REQUIRE(tc_scene_handle_valid(scene));

    TcPipelineTemplate live = make_empty_pipeline_template("stable-pipeline");
    REQUIRE(tc_scene_add_pipeline_template(scene, live.handle));
    REQUIRE(topology.attach_scene(scene));
    tc_pipeline_handle original = topology.get_pipeline(scene, "stable-pipeline");
    REQUIRE(tc_pipeline_handle_valid(original));

    TcPipelineTemplate duplicate = TcPipelineTemplate::declare("failed-replacement-uuid", "stable-pipeline");
    tc_pipeline_template_payload_desc duplicate_payload = {};
    duplicate_payload.descriptor_version = TC_PIPELINE_TEMPLATE_DESCRIPTOR_VERSION;
    duplicate_payload.execution_model = TC_PIPELINE_EXECUTION_SINGLE_VIEW;
    duplicate_payload.name = "stable-pipeline";
    REQUIRE(tc_pipeline_template_set_payload(duplicate.get(), &duplicate_payload));
    REQUIRE(tc_scene_add_pipeline_template(scene, duplicate.handle));
    CHECK(!topology.attach_scene(scene));
    CHECK(tc_pipeline_handle_eq(topology.get_pipeline(scene, "stable-pipeline"), original));
    CHECK(tc_pipeline_pool_alive(original));

    topology.detach_scene(scene);
    tc_scene_free(scene);
}

TEST_CASE("RenderingManager attach_scene_full binds config viewports to scene") {
    RenderTopology topology;
    RenderingManager manager(topology);
    const size_t baseline_displays = tc_display_pool_count();

    tc_scene_handle scene = tc_scene_new();
    REQUIRE(tc_scene_handle_valid(scene));
    tc_scene_set_name(scene, "rendering-manager-viewport-scene-test");
    tc_scene_render_mount_extension_init();

    manager.set_display_factory([](const std::string& name) { return tc_display_new(name.c_str(), nullptr); });

    tc_render_target_config rt_config;
    tc_render_target_config_init(&rt_config);
    rt_config.name = "SceneRT";
    rt_config.dynamic_resolution = true;
    rt_config.color_format = "rgba8";
    rt_config.depth_format = "depth24";
    rt_config.clear_color = true;
    rt_config.clear_linear_color = {0.02f, 0.03f, 0.07f, 1.0f};
    rt_config.clear_depth = true;
    rt_config.clear_depth_value = 0.75f;
    rt_config.pipeline_name = "Default";
    tc_scene_add_render_target_config(scene, &rt_config);

    tc_viewport_config config;
    tc_viewport_config_init(&config);
    config.name = "MainViewport";
    config.display_name = "Display0";
    config.region[0] = 0.0f;
    config.region[1] = 0.0f;
    config.region[2] = 1.0f;
    config.region[3] = 1.0f;
    config.enabled = true;
    config.render_target_name = "SceneRT";
    tc_scene_add_viewport_config(scene, &config);

    auto viewports = manager.attach_scene_full(scene);
    REQUIRE_EQ(viewports.size(), 1u);

    tc_display_handle display = manager.get_display_by_name("Display0");
    REQUIRE(tc_display_handle_valid(display));
    REQUIRE_EQ(tc_display_get_viewport_count(display), 1u);

    tc_viewport_handle viewport = tc_display_get_first_viewport(display);
    REQUIRE(tc_viewport_handle_valid(viewport));
    CHECK(tc_scene_handle_eq(tc_viewport_get_scene(viewport), scene));
    tc_render_target_handle rt = tc_viewport_get_render_target(viewport);
    REQUIRE(tc_render_target_handle_valid(rt));
    CHECK(std::string(tc_render_target_get_name(rt)) == "SceneRT");
    CHECK(tc_render_target_get_dynamic_resolution(rt));
    CHECK(tc_render_target_get_color_format(rt) == TC_TEXTURE_RGBA8);
    CHECK(tc_render_target_get_depth_format(rt) == TC_TEXTURE_DEPTH24);
    CHECK(tc_render_target_get_clear_color_enabled(rt));
    tc_linear_color clear_color{};
    tc_render_target_get_clear_linear_color(rt, &clear_color);
    CHECK(std::fabs(clear_color.r - 0.02f) < 0.0001f);
    CHECK(std::fabs(clear_color.g - 0.03f) < 0.0001f);
    CHECK(std::fabs(clear_color.b - 0.07f) < 0.0001f);
    CHECK(std::fabs(clear_color.a - 1.0f) < 0.0001f);
    CHECK(tc_render_target_get_clear_depth_enabled(rt));
    CHECK(std::fabs(tc_render_target_get_clear_depth_value(rt) - 0.75f) < 0.0001f);
    CHECK(tc_pipeline_handle_valid(tc_render_target_get_pipeline(rt)));

    manager.detach_scene_full(scene);
    manager.remove_display(display);
    tc_display_free(display);
    CHECK_EQ(tc_display_pool_count(), baseline_displays);
    tc_scene_free(scene);
}

TEST_CASE("RenderingManager restores scene render targets for headless hosts") {
    RenderTopology topology;
    RenderingManager manager(topology);
    tc_scene_render_mount_extension_init();

    const size_t baseline_targets = tc_render_target_pool_count();
    const size_t baseline_pipelines = tc_pipeline_pool_count();
    const size_t baseline_displays = tc_display_pool_count();
    const size_t baseline_viewports = tc_viewport_pool_count();

    manager.set_pipeline_factory([](const std::string& name) { return tc_pipeline_create(name.c_str()); });

    tc_scene_handle scene = tc_scene_new();
    REQUIRE(tc_scene_handle_valid(scene));
    tc_scene_set_name(scene, "headless-render-target-scene");

    tc_render_target_config config;
    tc_render_target_config_init(&config);
    config.name = "HeadlessTexture";
    config.kind = "texture_2d";
    config.width = 768;
    config.height = 512;
    config.dynamic_resolution = false;
    config.pipeline_uuid = "headless-pipeline";
    tc_scene_add_render_target_config(scene, &config);

    REQUIRE(manager.attach_scene_render_targets(scene));
    CHECK(!topology.is_attached(scene));
    CHECK_EQ(tc_display_pool_count(), baseline_displays);
    CHECK_EQ(tc_viewport_pool_count(), baseline_viewports);
    REQUIRE_EQ(manager.managed_render_targets().size(), 1u);

    const tc_render_target_handle target = topology.find_render_target(scene, "HeadlessTexture");
    REQUIRE(tc_render_target_handle_valid(target));
    CHECK_EQ(tc_render_target_get_width(target), 768);
    CHECK_EQ(tc_render_target_get_height(target), 512);
    CHECK(!tc_render_target_get_dynamic_resolution(target));
    CHECK(tc_pipeline_handle_valid(tc_render_target_get_pipeline(target)));

    manager.detach_scene_full(scene);
    CHECK_EQ(tc_render_target_pool_count(), baseline_targets);
    CHECK_EQ(tc_pipeline_pool_count(), baseline_pipelines);
    CHECK(manager.managed_render_targets().empty());

    tc_scene_free(scene);
}

TEST_CASE("RenderingManager attach_scene_full keeps config viewport empty without render target") {
    RenderTopology topology;
    RenderingManager manager(topology);
    const size_t baseline_displays = tc_display_pool_count();

    tc_scene_handle scene = tc_scene_new();
    REQUIRE(tc_scene_handle_valid(scene));
    tc_scene_set_name(scene, "rendering-manager-empty-viewport-scene-test");
    tc_scene_render_mount_extension_init();

    manager.set_display_factory([](const std::string& name) { return tc_display_new(name.c_str(), nullptr); });

    const size_t baseline_targets = tc_render_target_pool_count();

    tc_viewport_config config;
    tc_viewport_config_init(&config);
    config.name = "EmptyViewport";
    config.display_name = "Display0";
    config.region[0] = 0.0f;
    config.region[1] = 0.0f;
    config.region[2] = 1.0f;
    config.region[3] = 1.0f;
    config.enabled = true;
    tc_scene_add_viewport_config(scene, &config);

    auto viewports = manager.attach_scene_full(scene);
    REQUIRE_EQ(viewports.size(), 1u);

    tc_display_handle display = manager.get_display_by_name("Display0");
    REQUIRE(tc_display_handle_valid(display));
    REQUIRE_EQ(tc_display_get_viewport_count(display), 1u);

    tc_viewport_handle viewport = tc_display_get_first_viewport(display);
    REQUIRE(tc_viewport_handle_valid(viewport));
    CHECK(tc_scene_handle_eq(tc_viewport_get_scene(viewport), scene));
    CHECK(!tc_render_target_handle_valid(tc_viewport_get_render_target(viewport)));
    CHECK_EQ(manager.managed_render_targets().size(), 0u);
    CHECK_EQ(tc_render_target_pool_count(), baseline_targets);

    manager.detach_scene_full(scene);
    manager.remove_display(display);
    tc_display_free(display);
    CHECK_EQ(tc_display_pool_count(), baseline_displays);
    tc_scene_free(scene);
}

TEST_CASE("Viewport references render target without owning it") {
    tc_viewport_handle viewport = tc_viewport_new("flat-viewport", TC_SCENE_HANDLE_INVALID);
    REQUIRE(tc_viewport_handle_valid(viewport));

    CHECK(!tc_render_target_handle_valid(tc_viewport_get_render_target(viewport)));

    tc_render_target_handle first = tc_render_target_new("first-target");
    tc_render_target_handle second = tc_render_target_new("second-target");
    REQUIRE(tc_render_target_handle_valid(first));
    REQUIRE(tc_render_target_handle_valid(second));
    CHECK(!tc_render_target_get_dynamic_resolution(first));

    tc_render_target_set_dynamic_resolution(first, true);
    CHECK(tc_render_target_get_dynamic_resolution(first));

    tc_viewport_set_render_target(viewport, first);
    CHECK(tc_render_target_handle_eq(tc_viewport_get_render_target(viewport), first));
    CHECK(tc_viewport_get_override_resolution(viewport));

    tc_viewport_set_override_resolution(viewport, false);
    CHECK(!tc_render_target_get_dynamic_resolution(first));

    tc_viewport_set_render_target(viewport, second);
    CHECK(tc_render_target_alive(first));
    CHECK(tc_render_target_handle_eq(tc_viewport_get_render_target(viewport), second));

    tc_viewport_free(viewport);
    CHECK(tc_render_target_alive(second));

    tc_render_target_free(first);
    tc_render_target_free(second);
}

TEST_CASE("Render target ensure_textures refreshes owned texture size") {
    tc_render_target_handle rt = tc_render_target_new("resize-target");
    REQUIRE(tc_render_target_handle_valid(rt));

    tc_render_target_set_width(rt, 128);
    tc_render_target_set_height(rt, 64);
    tc_render_target_ensure_textures(rt);

    const auto handle = tc_render_target_get_color_texture(rt);
    auto color = termin::TcTextureRead::read(handle);
    REQUIRE(color);
    CHECK_EQ(color->width, 128u);
    CHECK_EQ(color->height, 64u);

    REQUIRE(tc_texture_configure_target(handle, 32, 32, TC_TEXTURE_RGBA8, TC_TEXTURE_ENCODING_LINEAR, color->usage));
    auto temporary = termin::TcTextureRead::read(handle);
    REQUIRE(temporary);
    tc_render_target_ensure_textures(rt);

    auto restored = termin::TcTextureRead::read(handle);
    REQUIRE(restored);
    CHECK_EQ(restored->width, 128u);
    CHECK_EQ(restored->height, 64u);
    CHECK_EQ(restored->format, color->format);
    CHECK(restored->version > temporary->version);
    CHECK_EQ(temporary->width, 32u);
    CHECK_EQ(temporary->height, 32u);

    tc_render_target_free(rt);
}

TEST_CASE("RenderingManager attach detach restores editor render counts") {
    RenderTopology topology;
    RenderingManager manager(topology);
    tc_scene_render_mount_extension_init();

    tc_scene_handle editor_scene = tc_scene_new();
    REQUIRE(tc_scene_handle_valid(editor_scene));
    tc_scene_set_name(editor_scene, "editor-counts-scene");

    tc_display_handle editor_display = tc_display_new("Editor", nullptr);
    REQUIRE(tc_display_handle_valid(editor_display));
    const size_t baseline_displays = tc_display_pool_count();
    tc_render_target_handle editor_rt = tc_render_target_new("(Editor)");
    REQUIRE(tc_render_target_handle_valid(editor_rt));
    tc_render_target_set_scene(editor_rt, editor_scene);
    tc_pipeline_handle editor_pipeline = tc_pipeline_create("(Editor)");
    REQUIRE(tc_pipeline_handle_valid(editor_pipeline));
    tc_render_target_set_pipeline(editor_rt, editor_pipeline);
    tc_viewport_handle editor_viewport = tc_viewport_new("(Editor)", editor_scene);
    REQUIRE(tc_viewport_handle_valid(editor_viewport));
    tc_viewport_set_render_target(editor_viewport, editor_rt);
    tc_display_add_viewport(editor_display, editor_viewport);
    manager.add_editor_display(editor_display);
    REQUIRE_EQ(topology.viewport_attachments().size(), 1u);

    const size_t baseline_viewports = tc_viewport_pool_count();
    const size_t baseline_targets = tc_render_target_pool_count();
    const size_t baseline_pipelines = tc_pipeline_pool_count();

    manager.set_display_factory([](const std::string& name) {
        tc_display_handle display = tc_display_new(name.c_str(), nullptr);
        tc_display_set_auto_remove_when_empty(display, true);
        return display;
    });
    manager.set_pipeline_factory([](const std::string& name) { return tc_pipeline_create(name.c_str()); });

    tc_scene_handle scene = tc_scene_new();
    REQUIRE(tc_scene_handle_valid(scene));
    tc_scene_set_name(scene, "game-counts-scene");

    tc_render_target_config rt_config;
    tc_render_target_config_init(&rt_config);
    rt_config.name = "GameRT";
    rt_config.pipeline_name = "Default";
    rt_config.dynamic_resolution = true;
    rt_config.color_format = "rgba8";
    rt_config.depth_format = "depth24";
    tc_scene_add_render_target_config(scene, &rt_config);

    tc_viewport_config vp_config;
    tc_viewport_config_init(&vp_config);
    vp_config.name = "GameViewport";
    vp_config.display_name = "GameDisplay";
    vp_config.render_target_name = "GameRT";
    vp_config.region[0] = 0.0f;
    vp_config.region[1] = 0.0f;
    vp_config.region[2] = 1.0f;
    vp_config.region[3] = 1.0f;
    vp_config.enabled = true;
    tc_scene_add_viewport_config(scene, &vp_config);

    auto viewports = manager.attach_scene_full(scene);
    REQUIRE_EQ(viewports.size(), 1u);
    tc_display_handle game_display = manager.get_display_by_name("GameDisplay");
    REQUIRE(tc_display_handle_valid(game_display));
    CHECK_EQ(topology.viewport_attachments().size(), 2u);
    CHECK_EQ(tc_display_get_viewport_count(editor_display), 1u);
    CHECK_EQ(tc_viewport_pool_count(), baseline_viewports + 1);
    CHECK_EQ(tc_render_target_pool_count(), baseline_targets + 1);
    CHECK_EQ(tc_pipeline_pool_count(), baseline_pipelines + 1);
    REQUIRE_EQ(manager.managed_render_targets().size(), 1u);
    tc_render_target_handle restored_rt = manager.managed_render_targets()[0];
    CHECK(tc_render_target_get_dynamic_resolution(restored_rt));
    CHECK(tc_render_target_get_color_format(restored_rt) == TC_TEXTURE_RGBA8);
    CHECK(tc_render_target_get_depth_format(restored_rt) == TC_TEXTURE_DEPTH24);

    manager.detach_scene_full(scene);

    CHECK_EQ(tc_display_get_viewport_count(editor_display), 1u);
    CHECK(tc_render_target_alive(editor_rt));
    CHECK(tc_pipeline_pool_alive(editor_pipeline));
    CHECK_EQ(manager.managed_render_targets().size(), 0u);
    CHECK_EQ(tc_viewport_pool_count(), baseline_viewports);
    CHECK_EQ(tc_render_target_pool_count(), baseline_targets);
    CHECK_EQ(tc_pipeline_pool_count(), baseline_pipelines);
    CHECK_EQ(topology.viewport_attachments().size(), 1u);

    manager.remove_display(game_display);
    tc_display_free(game_display);
    CHECK_EQ(tc_display_pool_count(), baseline_displays);
    manager.remove_editor_display(editor_display);
    CHECK(topology.viewport_attachments().empty());
    tc_display_remove_viewport(editor_display, editor_viewport);
    tc_viewport_free(editor_viewport);
    tc_pipeline_destroy(editor_pipeline);
    tc_render_target_free(editor_rt);
    tc_display_free(editor_display);
    tc_scene_free(scene);
    tc_scene_free(editor_scene);
}

TEST_CASE("Default pipeline keeps internal color FBOs in linear HDR") {
    RenderTopology topology;
    RenderingManager manager(topology);
    tc_pipeline_handle pipeline_handle = manager.make_default_pipeline();
    REQUIRE(tc_pipeline_handle_valid(pipeline_handle));

    RenderPipeline pipeline(pipeline_handle);
    REQUIRE(pipeline.spec_count() > 0);

    bool found_color = false;
    for (size_t i = 0; i < pipeline.spec_count(); i++) {
        const ResourceSpec* spec = pipeline.get_spec_at(i);
        REQUIRE(spec != nullptr);
        if (spec->resource == "color") {
            found_color = true;
            REQUIRE(spec->format.has_value());
            CHECK(*spec->format == "rgba16f");
        }
    }

    CHECK(found_color);
    pipeline.destroy();
}
