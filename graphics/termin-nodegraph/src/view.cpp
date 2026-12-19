#include <termin/nodegraph/view.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <exception>
#include <map>
#include <limits>
#include <set>
#include <stdexcept>
#include <utility>
#include <vector>

#include <tcbase/input_enums.hpp>
#include <tcbase/tc_log.hpp>
#include <termin/gui_native/checkbox.hpp>
#include <termin/gui_native/combo_box.hpp>
#include <termin/gui_native/document_builder.hpp>
#include <termin/gui_native/scene_view.hpp>
#include <termin/gui_native/spin_box.hpp>
#include <termin/gui_native/text_input.hpp>

namespace termin::nodegraph {
    namespace {

        bool valid_layout(const NodeBodyLayout& layout, float node_width) {
            return std::isfinite(layout.height) && layout.height > 0.0f && std::isfinite(layout.inset_left) &&
                   layout.inset_left >= 0.0f && std::isfinite(layout.inset_right) && layout.inset_right >= 0.0f &&
                   std::isfinite(layout.inset_top) && layout.inset_top >= 0.0f && std::isfinite(layout.inset_bottom) &&
                   layout.inset_bottom >= 0.0f && std::isfinite(layout.gap_before) && layout.gap_before >= 0.0f &&
                   layout.inset_left + layout.inset_right < node_width;
        }

        ParameterEditorKind resolved_kind(ParameterEditorKind kind, tc::trent_view value) {
            if (kind != ParameterEditorKind::Automatic)
                return kind;
            if (value.is_bool())
                return ParameterEditorKind::Boolean;
            if (value.is_integer())
                return ParameterEditorKind::Integer;
            if (value.is_numer())
                return ParameterEditorKind::FloatingPoint;
            return ParameterEditorKind::Text;
        }

        std::string text_value(tc::trent_view value) {
            if (value.is_string())
                return value.as_string();
            if (value.is_bool())
                return value.as_bool() ? "true" : "false";
            if (value.is_integer())
                return std::to_string(value.as_integer());
            if (value.is_numer())
                return std::to_string(value.as_numer());
            return {};
        }

        PointerPhase pointer_phase(tc_ui_pointer_event_type type) {
            switch (type) {
            case TC_UI_POINTER_DOWN:
                return PointerPhase::Down;
            case TC_UI_POINTER_UP:
                return PointerPhase::Up;
            case TC_UI_POINTER_CANCEL:
                return PointerPhase::Cancel;
            case TC_UI_POINTER_MOVE:
            case TC_UI_POINTER_WHEEL:
            case TC_UI_POINTER_ENTER:
            case TC_UI_POINTER_LEAVE:
                return PointerPhase::Move;
            }
            return PointerPhase::Move;
        }

        PointerButton pointer_button(int button) {
            if (button == tcbase::mouse_button_value(tcbase::MouseButton::LEFT))
                return PointerButton::Left;
            if (button == tcbase::mouse_button_value(tcbase::MouseButton::RIGHT))
                return PointerButton::Right;
            if (button == tcbase::mouse_button_value(tcbase::MouseButton::MIDDLE))
                return PointerButton::Middle;
            return PointerButton::None;
        }

    } // namespace

    struct NodeGraphView::Impl {
        class RootWidget final : public gui_native::SceneView {
        public:
            RootWidget(termin::visual::TcVisualScene scene, Impl& owner)
                : SceneView(scene), owner_(owner) {}

            void layout(tc_ui_document_handle document, tc_ui_rect rect) override {
                // Parameter observers can change graph topology. Rebuild during
                // layout, after the parameter widget has finished its event.
                if (owner_.projection_is_stale())
                    owner_.rebuild();
                SceneView::layout(document, rect);
            }

            void on_destroy(tc_ui_document_handle document) override {
                SceneView::on_destroy(document);
                owner_.close(false);
            }

        private:
            Impl& owner_;
        };

        struct ParameterWidget {
            NodeHandle node;
            std::string node_id;
            std::string name;
            tc_widget_handle widget = tc_widget_handle_invalid();
        };

        struct BodyWidget {
            NodeHandle node;
            std::string node_id;
            NodeBodyContent content;
        };

        gui_native::TcDocument document;
        BodyContentProvider body_content_provider;
        NodeGraphProjection projection;
        gui_native::SceneView* view = nullptr;
        std::vector<ParameterWidget> parameter_widgets;
        std::map<std::string, BodyWidget> body_widgets;
        RequestRenderCallback request_render_callback;
        GraphChangedCallback graph_changed_callback;
        ParameterChangedCallback parameter_changed_callback;
        ContextRequestedCallback context_requested_callback;
        ClosedCallback closed_callback;
        bool defer_projection_change = false;
        bool is_closed = false;

        Impl(gui_native::TcDocument owner_document,
             Graph* graph,
             std::shared_ptr<const PresentationPolicy> owner_presentation,
             BodyContentProvider provider)
            : document(owner_document),
              body_content_provider(std::move(provider)),
              projection(graph, std::move(owner_presentation), true) {}

        ~Impl() {
            close();
        }

        bool open() const {
            return !is_closed && document.valid() && view != nullptr && !projection.closed();
        }

        bool projection_is_stale() const {
            const auto* graph = projection.graph();
            return graph && graph->revision() != projection.projected_revision();
        }

        void initialize() {
            if (!document.valid() || projection.graph() == nullptr)
                throw std::invalid_argument("NodeGraphView requires a valid document and graph");
            try {
                gui_native::DocumentBuilder builder(document);
                view = &builder.make<RootWidget>(termin::visual::TcVisualScene{projection.scene()}, *this);
                view->set_stable_id("nodegraph.native-view");
                view->set_preferred_size({900.0f, 650.0f});
                view->set_scene_colors(
                    {0.09f, 0.10f, 0.12f, 1.0f}, {0.15f, 0.16f, 0.20f, 1.0f}, {0.24f, 0.27f, 0.34f, 1.0f});
                view->set_offset({500.0f, 320.0f});
                projection.set_body_layout_provider([this](const Node& node) -> std::optional<NodeBodyLayout> {
                    const auto found = body_widgets.find(node.id);
                    return found == body_widgets.end() ? std::nullopt : std::optional(found->second.content.layout);
                });
                projection.set_request_render_callback([this] { request_render(); });
                projection.set_graph_changed_callback([this](std::uint64_t revision) {
                    if (!defer_projection_change)
                        notify_graph_changed(revision);
                });
                projection.set_context_requested_callback([this](float x, float y, std::optional<SemanticHit> hit) {
                    if (context_requested_callback)
                        context_requested_callback(x, y, std::move(hit));
                });
                view->set_pointer_handler([this](gui_native::SceneView&,
                                                 tc_ui_point world,
                                                 const tc_ui_pointer_event& event) { return pointer(world, event); });
                view->set_key_handler(
                    [this](gui_native::SceneView&, const tc_ui_key_event& event) { return key(event); });
                if (!rebuild())
                    throw std::runtime_error("failed to build native nodegraph view");
            } catch (...) {
                close();
                throw;
            }
        }

        void request_render() const noexcept {
            if (view)
                view->invalidate_scene();
            if (!request_render_callback)
                return;
            try {
                request_render_callback();
            } catch (const std::exception& error) {
                tc::Log::error(error, "[termin-nodegraph/view] request-render callback failed");
            } catch (...) {
                tc::Log::error("[termin-nodegraph/view] request-render callback failed: unknown exception");
            }
        }

        void notify_graph_changed(std::uint64_t revision) const noexcept {
            if (!graph_changed_callback)
                return;
            try {
                graph_changed_callback(revision);
            } catch (const std::exception& error) {
                tc::Log::error(error, "[termin-nodegraph/view] graph-changed callback failed");
            } catch (...) {
                tc::Log::error("[termin-nodegraph/view] graph-changed callback failed: unknown exception");
            }
        }

        void notify_parameter_changed(const Node& node, const std::string& name, tc::trent_view value) const noexcept {
            if (!parameter_changed_callback)
                return;
            try {
                parameter_changed_callback(node, name, value);
            } catch (const std::exception& error) {
                tc::Log::error(error, "[termin-nodegraph/view] parameter-changed callback failed");
            } catch (...) {
                tc::Log::error("[termin-nodegraph/view] parameter-changed callback failed: unknown exception");
            }
        }

        void clear_portals() {
            if (view)
                view->clear_widget_portals();
        }

        void destroy_parameter_widgets() {
            for (const ParameterWidget& entry : parameter_widgets) {
                if (document.valid() && tc_ui_document_is_alive(document.handle(), entry.widget) &&
                    !tc_ui_document_destroy_widget_recursive(document.handle(), entry.widget)) {
                    tc::Log::error("[termin-nodegraph/view] failed to destroy parameter widget '%s.%s'",
                                   entry.node_id.c_str(),
                                   entry.name.c_str());
                }
            }
            parameter_widgets.clear();
        }

        void destroy_body_widget(BodyWidget& entry) {
            const tc_widget_handle widget = entry.content.widget;
            if (document.valid() && tc_ui_document_is_alive(document.handle(), widget) &&
                !tc_ui_document_destroy_widget_recursive(document.handle(), widget)) {
                tc::Log::error("[termin-nodegraph/view] failed to destroy body widget for '%s'", entry.node_id.c_str());
            }
        }

        void destroy_body_widgets() {
            for (auto& [id, entry] : body_widgets) {
                (void)id;
                destroy_body_widget(entry);
            }
            body_widgets.clear();
        }

        bool accepts_body_widget(tc_widget_handle handle) const {
            const auto owner = document.handle();
            if (!tc_ui_document_is_alive(owner, handle) || tc_widget_handle_eq(view->handle(), handle))
                return false;
            const tc_widget* widget = tc_ui_document_resolve_widget_const(owner, handle);
            if (widget == nullptr || widget->parent != nullptr)
                return false;
            for (std::size_t i = 0; i < tc_ui_document_root_count(owner); ++i) {
                if (tc_widget_handle_eq(tc_ui_document_root_at(owner, i), handle))
                    return false;
            }
            for (std::size_t i = 0; i < tc_ui_document_overlay_count(owner); ++i) {
                if (tc_widget_handle_eq(tc_ui_document_overlay_at(owner, i), handle))
                    return false;
            }
            return true;
        }

        bool prepare_body_widgets() {
            Graph* graph = projection.graph();
            if (graph == nullptr)
                return false;
            std::set<std::string> live_ids;
            std::set<std::pair<std::uint32_t, std::uint32_t>> claimed;
            for (const auto& [id, entry] : body_widgets) {
                (void)id;
                const auto widget = entry.content.widget;
                claimed.emplace(widget.index, widget.generation);
            }
            for (const Node& node : graph->nodes()) {
                live_ids.insert(node.id);
                auto found = body_widgets.find(node.id);
                if (found != body_widgets.end()) {
                    if (!accepts_body_widget(found->second.content.widget) ||
                        !valid_layout(found->second.content.layout, node.width)) {
                        tc::Log::error("[termin-nodegraph/view] retained body became invalid for '%s'", node.id.c_str());
                        return false;
                    }
                    found->second.node = node.handle;
                    if (found->second.content.update) {
                        try {
                            found->second.content.update(node);
                        } catch (const std::exception& error) {
                            tc::Log::error(
                                error, "[termin-nodegraph/view] body update failed for '%s'", node.id.c_str());
                            return false;
                        } catch (...) {
                            tc::Log::error("[termin-nodegraph/view] body update failed for '%s': unknown exception",
                                           node.id.c_str());
                            return false;
                        }
                    }
                    continue;
                }
                if (!body_content_provider)
                    continue;
                std::optional<NodeBodyContent> content;
                try {
                    content = body_content_provider(document, node);
                } catch (const std::exception& error) {
                    tc::Log::error(error, "[termin-nodegraph/view] body provider failed for '%s'", node.id.c_str());
                    return false;
                } catch (...) {
                    tc::Log::error("[termin-nodegraph/view] body provider failed for '%s': unknown exception",
                                   node.id.c_str());
                    return false;
                }
                if (!content)
                    continue;
                if (!accepts_body_widget(content->widget)) {
                    tc::Log::error("[termin-nodegraph/view] body widget for '%s' must be detached in the owning document",
                                   node.id.c_str());
                    return false;
                }
                const auto widget_key = std::pair{content->widget.index, content->widget.generation};
                if (!claimed.insert(widget_key).second) {
                    tc::Log::error("[termin-nodegraph/view] body provider reused a widget for '%s'", node.id.c_str());
                    return false;
                }
                if (!valid_layout(content->layout, node.width)) {
                    tc::Log::error("[termin-nodegraph/view] invalid body layout for '%s'", node.id.c_str());
                    tc_ui_document_destroy_widget_recursive(document.handle(), content->widget);
                    return false;
                }
                body_widgets.emplace(node.id, BodyWidget{node.handle, node.id, std::move(*content)});
            }
            for (auto iterator = body_widgets.begin(); iterator != body_widgets.end();) {
                if (live_ids.contains(iterator->first)) {
                    ++iterator;
                    continue;
                }
                destroy_body_widget(iterator->second);
                iterator = body_widgets.erase(iterator);
            }
            return true;
        }

        gui_native::Widget*
        create_parameter_widget(const Node& node, const ParameterEditorDescriptor& descriptor, tc::trent_view value) {
            gui_native::DocumentBuilder builder(document);
            gui_native::Widget* widget = nullptr;
            const ParameterEditorKind kind = resolved_kind(descriptor.kind, value);
            if (kind == ParameterEditorKind::Boolean) {
                auto& control = builder.make<gui_native::Checkbox>(value.as_bool());
                control.changed().connect(
                    [this, node_handle = node.handle, name = descriptor.name](gui_native::Checkbox&, bool checked) {
                        set_parameter(node_handle, name, tc::trent(checked));
                    });
                widget = &control;
            } else if (kind == ParameterEditorKind::Enumeration) {
                auto& control = builder.make<gui_native::ComboBox>();
                std::vector<std::string> values;
                int selected = -1;
                const bool integer = value.is_integer();
                const std::string current = integer ? std::to_string(value.as_integer()) : value.as_string();
                for (const ParameterChoice& choice : descriptor.choices) {
                    values.push_back(choice.value);
                    control.add_item(choice.label);
                    if (choice.value == current)
                        selected = static_cast<int>(values.size()) - 1;
                }
                if (selected < 0 && !current.empty()) {
                    values.push_back(current);
                    control.add_item(current);
                    selected = static_cast<int>(values.size()) - 1;
                }
                control.set_selected_index(selected);
                control.changed().connect(
                    [this, node_handle = node.handle, name = descriptor.name, integer, values = std::move(values)](
                        gui_native::ComboBox&, int index, const std::string& text) {
                        const std::string next = index >= 0 && index < static_cast<int>(values.size())
                                                     ? values[static_cast<std::size_t>(index)]
                                                     : text;
                        if (integer) {
                            std::int64_t number;
                            const auto end = next.data() + next.size();
                            const auto parsed = std::from_chars(next.data(), end, number);
                            if (parsed.ec != std::errc{} || parsed.ptr != end) {
                                tc::Log::error("[termin-nodegraph/view] invalid integer choice for '%s'", name.c_str());
                                return;
                            }
                            set_parameter(node_handle, name, tc::trent(number));
                        } else {
                            set_parameter(node_handle, name, tc::trent(next));
                        }
                    });
                widget = &control;
            } else if (kind == ParameterEditorKind::Integer) {
                const double limit = std::ldexp(1.0, 63);
                if (!value.is_integer() || !std::isfinite(descriptor.minimum) || !std::isfinite(descriptor.maximum) ||
                    descriptor.minimum >= limit || descriptor.maximum < -limit ||
                    !std::isfinite(descriptor.step) || descriptor.step < 1 || descriptor.step >= limit ||
                    std::trunc(descriptor.step) != descriptor.step) {
                    tc::Log::error("[termin-nodegraph/view] invalid signed 64-bit integer parameter descriptor '%s.%s'",
                                   node.id.c_str(), descriptor.name.c_str());
                    return nullptr;
                }
                const auto minimum = descriptor.minimum <= -limit ? std::numeric_limits<std::int64_t>::min()
                                                                  : static_cast<std::int64_t>(std::ceil(descriptor.minimum));
                const auto maximum = descriptor.maximum >= limit ? std::numeric_limits<std::int64_t>::max()
                                                                 : static_cast<std::int64_t>(std::floor(descriptor.maximum));
                if (maximum < minimum) {
                    tc::Log::error("[termin-nodegraph/view] integer parameter range contains no integers: '%s.%s'",
                                   node.id.c_str(), descriptor.name.c_str());
                    return nullptr;
                }
                auto& control = builder.make<gui_native::SpinBox>();
                control.set_integer_range(minimum, maximum);
                control.set_integer_step(static_cast<std::int64_t>(descriptor.step));
                control.set_integer_value(value.as_integer());
                control.set_decimals(0);
                control.integer_changed().connect([this, node_handle = node.handle, name = descriptor.name](
                                                       gui_native::SpinBox&, std::int64_t number) {
                    set_parameter(node_handle, name, tc::trent(number));
                });
                widget = &control;
            } else if (kind == ParameterEditorKind::FloatingPoint) {
                auto& control = builder.make<gui_native::SpinBox>();
                control.set_range(descriptor.minimum, descriptor.maximum);
                control.set_step(descriptor.step);
                control.set_decimals(descriptor.decimals);
                control.set_value(value.as_numer());
                control.changed().connect([this, node_handle = node.handle, name = descriptor.name,
                                           component = descriptor.component](gui_native::SpinBox&, double number) {
                    if (!component) {
                        set_parameter(node_handle, name, tc::trent(number));
                        return;
                    }
                    // A sibling widget may already have edited this list.
                    // Read the current snapshot before replacing one channel.
                    Graph* graph = projection.graph();
                    if (!open() || !graph)
                        return;
                    const auto current = graph->node(node_handle);
                    const auto vector = current ? current->params.view().get(component->parameter) : tc::trent_view{};
                    if (!vector.is_list() || vector.size() != 3) {
                        tc::Log::error("[termin-nodegraph/view] missing vector parameter '%s'", name.c_str());
                        return;
                    }
                    auto updated = tc::trent::copy_of(vector.raw());
                    updated[component->index] = number;
                    set_parameter(node_handle, component->parameter, std::move(updated));
                });
                widget = &control;
            } else {
                auto& control = builder.make<gui_native::TextInput>(text_value(value));
                control.submitted().connect([this, node_handle = node.handle, name = descriptor.name](
                                                gui_native::TextInput&, const std::string& text) {
                    set_parameter(node_handle, name, tc::trent(text));
                });
                widget = &control;
            }
            widget->set_stable_id("nodegraph.param." + node.id + "." + descriptor.name);
            if (descriptor.style && !widget->set_style_override(*descriptor.style)) {
                tc::Log::error("[termin-nodegraph/view] failed to apply style for parameter '%s.%s'",
                               node.id.c_str(),
                               descriptor.name.c_str());
                tc_ui_document_destroy_widget_recursive(document.handle(), widget->handle());
                return nullptr;
            }
            return widget;
        }

        bool attach_portals() {
            Graph* graph = projection.graph();
            if (graph == nullptr || view == nullptr)
                return false;
            for (const Node& node : graph->nodes()) {
                for (const ParameterEditorDescriptor& descriptor : projection.parameter_editors(node.handle)) {
                    const tc::trent_view value = descriptor.value(node);
                    gui_native::Widget* widget = create_parameter_widget(node, descriptor, value);
                    if (widget == nullptr)
                        return false;
                    const tc_graphic_item_handle anchor = projection.parameter_item(node.handle, descriptor.name);
                    if (tc_graphic_item_handle_is_invalid(anchor) ||
                        !view->set_widget_portal(anchor, widget->handle())) {
                        tc::Log::error("[termin-nodegraph/view] failed to attach parameter portal '%s.%s'",
                                       node.id.c_str(),
                                       descriptor.name.c_str());
                        tc_ui_document_destroy_widget_recursive(document.handle(), widget->handle());
                        return false;
                    }
                    parameter_widgets.push_back({node.handle, node.id, descriptor.name, widget->handle()});
                }
                const auto body = body_widgets.find(node.id);
                if (body == body_widgets.end())
                    continue;
                const tc_graphic_item_handle anchor = projection.body_item(node.handle);
                if (tc_graphic_item_handle_is_invalid(anchor) ||
                    !view->set_widget_portal(anchor, body->second.content.widget)) {
                    tc::Log::error("[termin-nodegraph/view] failed to attach body portal '%s'", node.id.c_str());
                    return false;
                }
            }
            request_render();
            return true;
        }

        bool rebuild() {
            if (!open()) {
                tc::Log::error("[termin-nodegraph/view] cannot rebuild a closed or invalid view");
                return false;
            }
            clear_portals();
            destroy_parameter_widgets();
            if (!prepare_body_widgets() || !projection.rebuild() || !attach_portals()) {
                clear_portals();
                destroy_parameter_widgets();
                return false;
            }
            return true;
        }

        bool refresh_after_projection_rebuild() {
            clear_portals();
            destroy_parameter_widgets();
            if (prepare_body_widgets() && attach_portals())
                return true;
            clear_portals();
            destroy_parameter_widgets();
            return false;
        }

        bool set_parameter(NodeHandle node_handle, const std::string& name, tc::trent value) {
            Graph* graph = projection.graph();
            if (!open() || graph == nullptr)
                return false;
            const auto result = graph->set_node_param(node_handle, name, *value.raw());
            if (!result) {
                tc::Log::error("[termin-nodegraph/view] parameter mutation failed for '%s': %s",
                               name.c_str(),
                               result.message.c_str());
                return false;
            }
            projection.acknowledge_graph_revision();
            const auto node = graph->node(node_handle);
            if (!node) {
                tc::Log::error("[termin-nodegraph/view] parameter mutation lost its node snapshot");
                return false;
            }
            const tc::trent_view current = node->params.view().get(name);
            notify_parameter_changed(*node, name, current);
            notify_graph_changed(graph->revision());
            request_render();
            return true;
        }

        template <typename Input> bool dispatch_structural_input(Input&& input) {
            const auto* before_graph = projection.graph();
            const std::uint64_t before = before_graph ? before_graph->revision() : 0;
            const bool handled = [&] {
                struct RestoreNotification {
                    bool& deferred;
                    bool prior;
                    ~RestoreNotification() { deferred = prior; }
                };
                RestoreNotification restore{defer_projection_change, std::exchange(defer_projection_change, true)};
                return input();
            }();
            if (const auto* graph = projection.graph(); graph && graph->revision() != before) {
                if (!refresh_after_projection_rebuild())
                    tc::Log::error("[termin-nodegraph/view] failed to restore portals after editing graph topology");
                notify_graph_changed(graph->revision());
            }
            return handled;
        }

        bool pointer(tc_ui_point world, const tc_ui_pointer_event& event) {
            if (!open() || event.type == TC_UI_POINTER_WHEEL || event.type == TC_UI_POINTER_ENTER ||
                event.type == TC_UI_POINTER_LEAVE)
                return false;
            if (projection_is_stale() && !rebuild())
                return false;
            const PointerInput input{
                pointer_phase(event.type), pointer_button(event.button), world.x, world.y, view->zoom()};
            if (event.type == TC_UI_POINTER_UP && projection.pending_connection())
                return dispatch_structural_input([&] { return projection.pointer(input); });
            return projection.pointer(input);
        }

        bool key(const tc_ui_key_event& event) {
            if (!open() || event.type != TC_UI_KEY_DOWN || event.key != TC_UI_KEY_DELETE)
                return false;
            return dispatch_structural_input([this] { return projection.delete_selection(); });
        }

        void close(bool destroy_root = true) noexcept {
            if (is_closed)
                return;
            is_closed = true;
            gui_native::SceneView* live_view = std::exchange(view, nullptr);
            const tc_widget_handle root = live_view && destroy_root ? live_view->handle() : tc_widget_handle_invalid();
            if (live_view && document.valid() && tc_ui_document_is_alive(document.handle(), root)) {
                live_view->set_pointer_handler({});
                live_view->set_key_handler({});
                live_view->clear_widget_portals();
            }
            destroy_parameter_widgets();
            destroy_body_widgets();
            if (document.valid() && tc_ui_document_is_alive(document.handle(), root)) {
                if (!tc_ui_document_destroy_widget_recursive(document.handle(), root))
                    tc::Log::error("[termin-nodegraph/view] failed to destroy root widget");
            }
            projection.close();
            body_content_provider = {};
            request_render_callback = {};
            graph_changed_callback = {};
            parameter_changed_callback = {};
            context_requested_callback = {};
            auto callback = std::move(closed_callback);
            if (!callback)
                return;
            try {
                callback();
            } catch (const std::exception& error) {
                tc::Log::error(error, "[termin-nodegraph/view] closed callback failed");
            } catch (...) {
                tc::Log::error("[termin-nodegraph/view] closed callback failed: unknown exception");
            }
        }
    };

    NodeGraphView::NodeGraphView(gui_native::TcDocument document,
                                 Graph* graph,
                                 std::shared_ptr<const PresentationPolicy> presentation,
                                 BodyContentProvider body_content_provider)
        : impl_(std::make_unique<Impl>(document, graph, std::move(presentation), std::move(body_content_provider))) {
        impl_->initialize();
    }

    NodeGraphView::~NodeGraphView() = default;
    NodeGraphView::NodeGraphView(NodeGraphView&&) noexcept = default;
    NodeGraphView& NodeGraphView::operator=(NodeGraphView&&) noexcept = default;

    void NodeGraphView::close() noexcept {
        if (impl_)
            impl_->close();
    }

    bool NodeGraphView::closed() const {
        return !impl_ || impl_->is_closed;
    }

    gui_native::TcDocument NodeGraphView::document() const {
        return impl_ ? impl_->document : gui_native::TcDocument{};
    }

    Graph* NodeGraphView::graph() const {
        return impl_ ? impl_->projection.graph() : nullptr;
    }

    tc_widget_handle NodeGraphView::root_widget() const {
        return impl_ && impl_->view ? impl_->view->handle() : tc_widget_handle_invalid();
    }

    gui_native::SceneView* NodeGraphView::scene_view() const {
        return impl_ ? impl_->view : nullptr;
    }

    NodeGraphProjection* NodeGraphView::projection() const {
        return impl_ ? &impl_->projection : nullptr;
    }

    bool NodeGraphView::set_graph(Graph* graph) {
        if (closed() || graph == nullptr) {
            tc::Log::error("[termin-nodegraph/view] cannot install an invalid graph");
            return false;
        }
        if (graph == impl_->projection.graph())
            return impl_->rebuild();
        impl_->clear_portals();
        impl_->destroy_parameter_widgets();
        impl_->destroy_body_widgets();
        if (!impl_->projection.set_graph(graph))
            return false;
        return impl_->rebuild();
    }

    bool NodeGraphView::rebuild() {
        return impl_ && impl_->rebuild();
    }

    bool NodeGraphView::sync() {
        return !closed() && impl_->projection_is_stale() && impl_->rebuild();
    }

    tc_widget_handle NodeGraphView::parameter_widget(NodeHandle node, const std::string& name) const {
        if (!impl_)
            return tc_widget_handle_invalid();
        const auto found =
            std::find_if(impl_->parameter_widgets.begin(),
                         impl_->parameter_widgets.end(),
                         [&](const Impl::ParameterWidget& entry) { return entry.node == node && entry.name == name; });
        return found == impl_->parameter_widgets.end() ? tc_widget_handle_invalid() : found->widget;
    }

    tc_widget_handle NodeGraphView::body_widget(NodeHandle node) const {
        if (!impl_ || impl_->projection.graph() == nullptr)
            return tc_widget_handle_invalid();
        const auto snapshot = impl_->projection.graph()->node(node);
        if (!snapshot)
            return tc_widget_handle_invalid();
        const auto found = impl_->body_widgets.find(snapshot->id);
        return found == impl_->body_widgets.end() ? tc_widget_handle_invalid() : found->second.content.widget;
    }

    void NodeGraphView::set_request_render_callback(RequestRenderCallback callback) {
        if (impl_)
            impl_->request_render_callback = std::move(callback);
    }

    void NodeGraphView::set_graph_changed_callback(GraphChangedCallback callback) {
        if (impl_)
            impl_->graph_changed_callback = std::move(callback);
    }

    void NodeGraphView::set_parameter_changed_callback(ParameterChangedCallback callback) {
        if (impl_)
            impl_->parameter_changed_callback = std::move(callback);
    }

    void NodeGraphView::set_context_requested_callback(ContextRequestedCallback callback) {
        if (impl_)
            impl_->context_requested_callback = std::move(callback);
    }

    void NodeGraphView::set_closed_callback(ClosedCallback callback) {
        if (!closed())
            impl_->closed_callback = std::move(callback);
    }

} // namespace termin::nodegraph
