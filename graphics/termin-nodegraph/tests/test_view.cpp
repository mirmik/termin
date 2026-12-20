#include <cassert>
#include <cmath>
#include <memory>
#include <limits>
#include <stdexcept>
#include <string>

#include <termin/gui_native/checkbox.hpp>
#include <termin/gui_native/combo_box.hpp>
#include <termin/gui_native/document_builder.hpp>
#include <termin/gui_native/label.hpp>
#include <termin/gui_native/scene_view.hpp>
#include <termin/gui_native/spin_box.hpp>
#include <termin/gui_native/text_input.hpp>
#include <termin/nodegraph/view.hpp>
#include <termin_visual_scene/scene2d.hpp>

namespace ng = termin::nodegraph;
namespace ui = termin::gui_native;

namespace {

    template <typename T> T* widget_body(ui::TcDocument document, tc_widget_handle handle) {
        tc_widget* widget = tc_ui_document_resolve_widget(document.handle(), handle);
        if (widget == nullptr || widget->body == nullptr)
            return nullptr;
        return dynamic_cast<T*>(static_cast<ui::Widget*>(widget->body));
    }

    ng::NodeDescriptor editable_node(std::string id) {
        ng::NodeDescriptor node;
        node.id = std::move(id);
        node.kind = "generic.editable";
        node.title = "Editable";
        node.x = -120.0f;
        node.y = -80.0f;
        node.width = 240.0f;
        node.height = 120.0f;
        node.params["enabled"] = false;
        node.params["mode"] = "fast";
        node.params["count"] = std::int64_t{2};
        node.params["gain"] = 0.5;
        node.params["caption"] = "original";
        node.data["param_specs"] = tc::trent::dict();
        node.data["param_specs"]["enabled"]["kind"] = "bool";
        node.data["param_specs"]["enabled"]["label"] = "Enabled";
        node.data["param_specs"]["mode"]["kind"] = "enum";
        node.data["param_specs"]["mode"]["label"] = "Mode";
        node.data["param_specs"]["mode"]["items"] = tc::trent::list();
        node.data["param_specs"]["mode"]["items"].push_back("fast");
        node.data["param_specs"]["mode"]["items"].push_back("quality");
        node.data["param_specs"]["count"]["kind"] = "int";
        node.data["param_specs"]["count"]["min"] = std::int64_t{0};
        node.data["param_specs"]["count"]["max"] = std::int64_t{10};
        node.data["param_specs"]["gain"]["kind"] = "float";
        node.data["param_specs"]["gain"]["min"] = 0.0;
        node.data["param_specs"]["gain"]["max"] = 2.0;
        node.data["param_specs"]["gain"]["step"] = 0.25;
        node.data["param_specs"]["caption"]["kind"] = "text";
        return node;
    }

    class StyledPresentation final : public ng::DefaultPresentationPolicy {
    public:
        std::vector<ng::ParameterEditorDescriptor> parameter_editors(const ng::Node& node) const override {
            auto descriptors = DefaultPresentationPolicy::parameter_editors(node);
            for (auto& descriptor : descriptors) {
                if (descriptor.name != "enabled")
                    continue;
                tc_ui_style_override style{};
                style.fields = TC_UI_STYLE_ACCENT;
                style.value.accent = {0.2f, 0.8f, 0.4f, 1.0f};
                descriptor.style = style;
            }
            return descriptors;
        }
    };

    void test_vector_parameter() {
        const auto handle = tc_ui_document_create();
        ui::TcDocument document(handle);
        ng::Graph graph;
        auto node = editable_node("rgb");
        node.params["lift"] = tc::trent::list();
        for (const double value : {0.25, 0.5, 0.75})
            node.params["lift"].push_back(value);
        node.data["param_specs"]["lift"]["kind"] = "vec3";
        node.data["param_specs"]["lift"]["label"] = "Lift";
        node.data["param_specs"]["lift"]["components"] = "RGB";
        const auto created = graph.create_node(node);
        assert(created);
        ng::NodeGraphView view(document, &graph);
        assert(document.add_root(*view.scene_view()));
        document.layout_roots({0, 0, 900, 650});
        auto* red = widget_body<ui::SpinBox>(document, view.parameter_widget(created.value, "lift[0]"));
        auto* green = widget_body<ui::SpinBox>(document, view.parameter_widget(created.value, "lift[1]"));
        auto* blue = widget_body<ui::SpinBox>(document, view.parameter_widget(created.value, "lift[2]"));
        assert(red && green && blue);
        assert(red->value() == 0.25 && green->value() == 0.5 && blue->value() == 0.75);
        int changes = 0;
        view.set_parameter_changed_callback([&](const ng::Node&, const std::string& name, tc::trent_view value) {
            assert(name == "lift" && value.is_list() && value.size() == 3);
            ++changes;
        });
        red->set_value(-0.25);
        blue->set_value(0.125);
        const auto snapshot = graph.node(created.value);
        const auto rgb = snapshot->params.view().get("lift");
        assert(changes == 2 && !snapshot->params.contains("lift[0]"));
        assert(rgb[0].as_numer() == -0.25 && rgb[1].as_numer() == 0.5 && rgb[2].as_numer() == 0.125);
        view.close();
        tc_ui_document_destroy(handle);
    }

    void test_exact_numeric_parameters() {
        const auto document_handle = tc_ui_document_create();
        ui::TcDocument document(document_handle);
        ng::Graph graph;
        auto node = editable_node("numeric");
        const double original = 1.2345678901234567;
        node.params["gain"] = original;
        node.params["large"] = std::numeric_limits<std::int64_t>::max();
        node.params["small"] = std::numeric_limits<std::int64_t>::min();
        for (const char* name : {"large", "small"}) {
            node.data["param_specs"][name]["kind"] = "int";
            node.data["param_specs"][name]["min"] = -std::ldexp(1.0, 63);
            node.data["param_specs"][name]["max"] = std::ldexp(1.0, 63);
            node.data["param_specs"][name]["step"] = 1.0;
        }
        const auto created = graph.create_node(node);
        assert(created);
        ng::NodeGraphView view(document, &graph);
        assert(document.add_root(*view.scene_view()));
        document.layout_roots({0, 0, 900, 650});
        auto* gain = widget_body<ui::SpinBox>(document, view.parameter_widget(created.value, "gain"));
        auto* large = widget_body<ui::SpinBox>(document, view.parameter_widget(created.value, "large"));
        auto* small = widget_body<ui::SpinBox>(document, view.parameter_widget(created.value, "small"));
        assert(gain && large && small);
        assert(gain->value() == original);
        assert(large->integer_mode() && large->integer_value() == std::numeric_limits<std::int64_t>::max());
        assert(small->integer_mode() && small->integer_value() == std::numeric_limits<std::int64_t>::min());

        // Focusing/submitting with a three-decimal display does not round data.
        tc_ui_pointer_event pointer{TC_UI_POINTER_DOWN, gain->bounds().x + 4, gain->bounds().y + 4,
                                    0, 1, 0, 0, 0, TC_UI_POINTER_CANCEL_EXPLICIT};
        assert(gain->pointer_event(document_handle, &pointer) == TC_UI_EVENT_HANDLED);
        assert(gain->editing());
        const auto revision = graph.revision();
        tc_ui_key_event key{TC_UI_KEY_DOWN, TC_UI_KEY_ENTER, 0, 0, false};
        assert(gain->key_event(document_handle, &key) == TC_UI_EVENT_HANDLED);
        assert(graph.revision() == revision && gain->value() == original);
        const double next = std::nextafter(original, 2.0);
        gain->set_value(next);
        assert(graph.node(created.value)->params.view().get("gain").as_numer() == next);

        // Full-width integer stepping saturates instead of overflowing and exact
        // changes above 2^53 survive both widget storage and graph callbacks.
        key.key = TC_UI_KEY_UP_ARROW;
        assert(large->key_event(document_handle, &key) == TC_UI_EVENT_HANDLED);
        assert(large->integer_value() == std::numeric_limits<std::int64_t>::max());
        key.key = TC_UI_KEY_DOWN_ARROW;
        assert(small->key_event(document_handle, &key) == TC_UI_EVENT_HANDLED);
        assert(small->integer_value() == std::numeric_limits<std::int64_t>::min());
        large->set_integer_value(9007199254740993LL);
        assert(graph.node(created.value)->params.view().get("large").as_integer() == 9007199254740993LL);
        key.key = TC_UI_KEY_UP_ARROW;
        assert(large->key_event(document_handle, &key) == TC_UI_EVENT_HANDLED);
        assert(graph.node(created.value)->params.view().get("large").as_integer() == 9007199254740994LL);

        pointer.x = large->bounds().x + 4;
        pointer.y = large->bounds().y + 4;
        assert(large->pointer_event(document_handle, &pointer) == TC_UI_EVENT_HANDLED);
        key.key = TC_UI_KEY_A;
        key.modifiers = TC_UI_MOD_CTRL;
        assert(large->key_event(document_handle, &key) == TC_UI_EVENT_HANDLED);
        tc_ui_text_event text{"9223372036854775807"};
        assert(large->text_event(document_handle, &text) == TC_UI_EVENT_HANDLED);
        key.key = TC_UI_KEY_ENTER;
        key.modifiers = 0;
        assert(large->key_event(document_handle, &key) == TC_UI_EVENT_HANDLED);
        assert(graph.node(created.value)->params.view().get("large").as_integer() == std::numeric_limits<std::int64_t>::max());
        assert(large->pointer_event(document_handle, &pointer) == TC_UI_EVENT_HANDLED);
        key.key = TC_UI_KEY_A;
        key.modifiers = TC_UI_MOD_CTRL;
        large->key_event(document_handle, &key);
        text.text = "9223372036854775808";
        large->text_event(document_handle, &text);
        key.key = TC_UI_KEY_ENTER;
        key.modifiers = 0;
        large->key_event(document_handle, &key);
        assert(graph.node(created.value)->params.view().get("large").as_integer() == std::numeric_limits<std::int64_t>::max());
        view.close();
        tc_ui_document_destroy(document_handle);
    }

    void test_external_teardown(bool destroy_document) {
        const auto handle = tc_ui_document_create();
        ui::TcDocument document{handle};
        const auto metrics = tc_ui_presentation_metrics_identity({900.0f, 650.0f});
        assert(tc_ui_document_set_presentation_metrics(handle, &metrics));
        ui::DocumentBuilder builder(document);
        const auto unrelated = builder.make_root<ui::Label>("Other root").handle();
        ng::Graph graph;
        const auto node = graph.create_node(editable_node("external"));
        assert(node);
        auto policy = std::make_shared<StyledPresentation>();
        const std::weak_ptr<StyledPresentation> policy_lifetime = policy;
        auto held_by_callbacks = std::make_shared<int>(1);
        const std::weak_ptr<int> callback_lifetime = held_by_callbacks;
        ng::NodeGraphView view(document, &graph, std::move(policy), [held_by_callbacks](ui::TcDocument owner, const ng::Node&) {
            ui::DocumentBuilder body(owner);
            ng::NodeBodyContent content;
            content.widget = body.make<ui::Label>("Body").handle();
            content.layout.height = 32.0f;
            content.update = [held_by_callbacks](const ng::Node&) {};
            return std::optional(std::move(content));
        });
        view.set_graph_changed_callback([held_by_callbacks](std::uint64_t) {});
        held_by_callbacks.reset();
        int closed_count = 0;
        view.set_closed_callback([&] {
            assert(view.closed());
            assert(view.graph() == nullptr && view.scene_view() == nullptr);
            assert(policy_lifetime.expired() && callback_lifetime.expired());
            ++closed_count;
        });
        assert(document.add_root(*view.scene_view()));
        document.layout_roots({0.0f, 0.0f, 900.0f, 650.0f});
        const auto root = view.root_widget();
        const auto param = view.parameter_widget(node.value, "enabled");
        const auto body = view.body_widget(node.value);
        const auto scene = view.projection()->scene();
        assert(tc_ui_document_is_alive(handle, root));
        assert(tc_ui_document_is_alive(handle, param));
        assert(tc_ui_document_is_alive(handle, body));

        if (destroy_document) {
            tc_ui_document_destroy(handle);
        } else {
            assert(tc_ui_document_destroy_widget(handle, root));
            assert(tc_ui_document_is_alive(handle, unrelated));
            assert(tc_ui_document_live_widget_count(handle) == 1);
        }
        assert(view.closed() && closed_count == 1);
        assert(tc_widget_handle_is_invalid(view.root_widget()));
        assert(!tc_ui_document_is_alive(handle, root));
        assert(!tc_ui_document_is_alive(handle, param));
        assert(!tc_ui_document_is_alive(handle, body));
        assert(!termin::visual::TcVisualScene{scene}.valid());
        view.close();
        assert(closed_count == 1);
        if (!destroy_document)
            tc_ui_document_destroy(handle);
    }

    void test_body_provider_cannot_consume_document_root() {
        const auto handle = tc_ui_document_create();
        ui::TcDocument document{handle};
        ui::DocumentBuilder builder(document);
        const auto unrelated = builder.make_root<ui::Label>("Other root").handle();
        ng::Graph graph;
        assert(graph.create_node(editable_node("invalid-body")));
        try {
            ng::NodeGraphView view(document, &graph, {}, [unrelated](ui::TcDocument, const ng::Node&) {
                ng::NodeBodyContent content;
                content.widget = unrelated;
                content.layout.height = 32.0f;
                return std::optional(content);
            });
            assert(false);
        } catch (const std::runtime_error&) {
            assert(tc_ui_document_is_alive(handle, unrelated));
            assert(tc_ui_document_live_widget_count(handle) == 1);
        }
        tc_ui_document_destroy(handle);
    }

    void test_structural_notification_sees_rebuilt_portals() {
        const auto handle = tc_ui_document_create();
        ui::TcDocument document{handle};
        const auto metrics = tc_ui_presentation_metrics_identity({900.0f, 650.0f});
        assert(tc_ui_document_set_presentation_metrics(handle, &metrics));
        ng::Graph graph;
        auto output = editable_node("output");
        output.x = -280.0f;
        output.outputs.push_back({"out", "value", false});
        auto input = editable_node("input");
        input.x = 80.0f;
        input.inputs.push_back({"in", "value", false});
        const auto from = graph.create_node(output);
        const auto to = graph.create_node(input);
        assert(from && to);
        ng::NodeGraphView view(document, &graph);
        assert(document.add_root(*view.scene_view()));
        document.layout_roots({0.0f, 0.0f, 900.0f, 650.0f});
        auto previous = view.parameter_widget(to.value, "enabled");
        assert(tc_ui_document_is_alive(handle, previous));
        int notifications = 0;
        view.set_graph_changed_callback([&](std::uint64_t revision) {
            ++notifications;
            assert(revision == graph.revision());
            assert(revision == view.projection()->projected_revision());
            assert(!tc_ui_document_is_alive(handle, previous));
            const auto current = view.parameter_widget(to.value, "enabled");
            if (notifications == 1) {
                assert(graph.edges().size() == 1);
                assert(tc_ui_document_is_alive(handle, current));
                previous = current;
            } else {
                assert(!graph.node(to.value) && graph.edges().empty());
                assert(tc_widget_handle_is_invalid(current));
            }
        });
        const auto dispatch = [&](tc_ui_pointer_event_type type, tc_ui_point world) {
            const auto screen = view.scene_view()->world_to_screen(world);
            const tc_ui_pointer_event event{type, screen.x, screen.y, 0, 1, 0, 0, 0, TC_UI_POINTER_CANCEL_EXPLICIT};
            assert(document.dispatch_pointer_event(event) == TC_UI_EVENT_HANDLED);
        };
        constexpr float socket_y = 36.0f;
        dispatch(TC_UI_POINTER_DOWN, {output.x + output.width, output.y + socket_y});
        dispatch(TC_UI_POINTER_UP, {input.x, input.y + socket_y});
        assert(notifications == 1);
        dispatch(TC_UI_POINTER_DOWN, {input.x + 30.0f, input.y + 10.0f});
        dispatch(TC_UI_POINTER_UP, {input.x + 30.0f, input.y + 10.0f});
        const tc_ui_key_event remove{TC_UI_KEY_DOWN, TC_UI_KEY_DELETE, 0, 0, false};
        assert(document.dispatch_key_event(remove) == TC_UI_EVENT_HANDLED);
        assert(notifications == 2);
        view.close();
        tc_ui_document_destroy(handle);
    }

} // namespace

int main() {
    test_vector_parameter();
    test_exact_numeric_parameters();
    test_external_teardown(false);
    test_external_teardown(true);
    test_body_provider_cannot_consume_document_root();
    test_structural_notification_sees_rebuilt_portals();
    const tc_ui_document_handle document_handle = tc_ui_document_create();
    assert(!tc_ui_document_handle_is_invalid(document_handle));
    ui::TcDocument document{document_handle};

    ng::Graph graph;
    const auto created = graph.create_node(editable_node("node"));
    assert(created);

    int body_created = 0;
    int body_updated = 0;
    ng::NodeGraphView view(document,
                           &graph,
                           std::make_shared<StyledPresentation>(),
                           [&](ui::TcDocument owner, const ng::Node&) -> std::optional<ng::NodeBodyContent> {
                               ++body_created;
                               ui::DocumentBuilder builder(owner);
                               auto& label = builder.make<ui::Label>("Embedded body", 12.0f);
                               label.set_stable_id("nodegraph.body");
                               ng::NodeBodyContent content;
                               content.widget = label.handle();
                               content.layout.height = 32.0f;
                               content.update = [&](const ng::Node&) {
                                   ++body_updated;
                               };
                               return content;
                           });
    assert(!view.closed());
    assert(body_created == 1);
    assert(view.graph() == &graph);
    assert(!tc_widget_handle_is_invalid(view.root_widget()));
    assert(document.add_root(*view.scene_view()));
    document.layout_roots({0.0f, 0.0f, 900.0f, 650.0f});
    assert(view.projection()->node_visual_height(created.value) > 120.0f);

    const tc_widget_handle enabled_handle = view.parameter_widget(created.value, "enabled");
    const tc_widget_handle mode_handle = view.parameter_widget(created.value, "mode");
    const tc_widget_handle count_handle = view.parameter_widget(created.value, "count");
    const tc_widget_handle gain_handle = view.parameter_widget(created.value, "gain");
    const tc_widget_handle caption_handle = view.parameter_widget(created.value, "caption");
    const tc_widget_handle body_handle = view.body_widget(created.value);
    assert(!tc_widget_handle_is_invalid(enabled_handle));
    assert(!tc_widget_handle_is_invalid(mode_handle));
    assert(!tc_widget_handle_is_invalid(count_handle));
    assert(!tc_widget_handle_is_invalid(gain_handle));
    assert(!tc_widget_handle_is_invalid(caption_handle));
    assert(!tc_widget_handle_is_invalid(body_handle));
    const auto presented = view.projection()->parameter_editors(created.value);
    assert(presented.size() == 5);
    assert(presented.front().name == "enabled" && presented.front().label == "Enabled");

    tc_widget* enabled_raw = tc_ui_document_resolve_widget(document_handle, enabled_handle);
    assert(enabled_raw && enabled_raw->parent == view.scene_view()->c_widget());
    assert((tc_widget_style_override(enabled_raw).fields & TC_UI_STYLE_ACCENT) != 0);
    view.scene_view()->set_zoom(1.7f, {450.0f, 325.0f});
    view.scene_view()->set_offset({420.0f, 260.0f});
    document.layout_roots({0.0f, 0.0f, 900.0f, 650.0f});
    assert(std::fabs(tc_widget_subtree_transform(enabled_raw).scale - 1.7f) < 1.0e-5f);

    int parameter_changes = 0;
    int graph_changes = 0;
    std::uint64_t observed_revision = 0;
    std::string observed_name;
    view.set_parameter_changed_callback([&](const ng::Node& node, const std::string& name, tc::trent_view value) {
        ++parameter_changes;
        observed_revision = graph.revision();
        observed_name = name;
        assert(node.params.view().get(name).raw_type() == value.raw_type());
    });
    view.set_graph_changed_callback([&](std::uint64_t revision) {
        ++graph_changes;
        assert(revision == graph.revision());
    });

    std::uint64_t revision = graph.revision();
    widget_body<ui::Checkbox>(document, enabled_handle)->set_checked(true);
    assert(graph.revision() == ++revision);
    assert(graph.node(created.value)->params.view().get("enabled").as_bool());

    auto* mode = widget_body<ui::ComboBox>(document, mode_handle);
    assert(mode->item_count() == 2 && mode->selected_text() == "fast");
    mode->set_selected_index(1);
    assert(graph.revision() == ++revision);
    assert(graph.node(created.value)->params.view().get("mode").as_string() == "quality");

    auto* count = widget_body<ui::SpinBox>(document, count_handle);
    assert(count->min_value() == 0.0f && count->max_value() == 10.0f && count->step() == 1.0f &&
           count->decimals() == 0);
    count->set_value(7.0f);
    assert(graph.revision() == ++revision);
    assert(graph.node(created.value)->params.view().get("count").as_integer() == 7);

    auto* gain = widget_body<ui::SpinBox>(document, gain_handle);
    assert(gain->min_value() == 0.0f && gain->max_value() == 2.0f && gain->step() == 0.25f && gain->decimals() == 3);
    gain->set_value(1.25f);
    assert(graph.revision() == ++revision);
    assert(std::fabs(graph.node(created.value)->params.view().get("gain").as_numer() - 1.25) < 1.0e-6);

    auto* caption = widget_body<ui::TextInput>(document, caption_handle);
    caption->submitted().emit(*caption, "changed");
    assert(graph.revision() == ++revision);
    assert(graph.node(created.value)->params.view().get("caption").as_string() == "changed");
    assert(parameter_changes == 5 && graph_changes == 5);
    assert(observed_revision == graph.revision() && observed_name == "caption");
    assert(view.projection()->projected_revision() == graph.revision());

    int contexts = 0;
    view.set_context_requested_callback([&](float, float, std::optional<ng::SemanticHit> hit) {
        ++contexts;
        assert(hit && hit->semantic.kind == ng::SemanticKind::Node);
    });
    assert(view.projection()->pointer(
        {ng::PointerPhase::Down, ng::PointerButton::Right, -100.0f, -70.0f, view.scene_view()->zoom()}));
    assert(contexts == 1);

    const tc_widget_handle old_enabled = enabled_handle;
    assert(graph.move_node(created.value, 30.0f, 40.0f));
    assert(view.sync());
    assert(body_updated == 1);
    assert(!tc_ui_document_is_alive(document_handle, old_enabled));
    assert(!tc_widget_handle_is_invalid(view.parameter_widget(created.value, "enabled")));
    assert(view.body_widget(created.value).index == body_handle.index);
    assert(view.set_graph(&graph));
    assert(body_created == 1 && body_updated == 2);
    assert(tc_widget_handle_eq(view.body_widget(created.value), body_handle));

    ng::Graph replacement;
    const auto replacement_node = replacement.create_node(editable_node("replacement"));
    assert(replacement_node);
    const tc_widget_handle old_body = body_handle;
    assert(view.set_graph(&replacement));
    assert(!tc_ui_document_is_alive(document_handle, old_body));
    assert(body_created == 2);
    assert(!tc_widget_handle_is_invalid(view.body_widget(replacement_node.value)));

    const tc_widget_handle root = view.root_widget();
    const tc_widget_handle replacement_param = view.parameter_widget(replacement_node.value, "enabled");
    const tc_widget_handle replacement_body = view.body_widget(replacement_node.value);
    const tc_visual_scene_handle scene = view.projection()->scene();
    view.close();
    assert(view.closed());
    assert(!tc_ui_document_is_alive(document_handle, root));
    assert(!tc_ui_document_is_alive(document_handle, replacement_param));
    assert(!tc_ui_document_is_alive(document_handle, replacement_body));
    assert(!termin::visual::TcVisualScene{scene}.valid());
    view.close();
    tc_ui_document_destroy(document_handle);
    return 0;
}
