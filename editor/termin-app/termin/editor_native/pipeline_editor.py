"""Native pipeline editor shell over the shared pipeline and nodegraph models."""

from __future__ import annotations

from dataclasses import dataclass, field
import logging
from pathlib import Path
from typing import Callable
import weakref

from termin.nodegraph.cpp_view import CppNodeGraphView
from termin.nodegraph.model import Node
from termin.editor_core.pipeline_editor_model import PipelineEditorController
from termin.gui_native import (
    CommandData,
    CommandKind,
    CommandModel,
    DialogAction,
    TcDocument,
    EdgeInsets,
    Point,
    Rect,
    Size,
    WidgetRef,
)

from .dialog_service import NativeDialogService
from .pipeline_nodegraph_presentation import pipeline_node_palette, pipeline_socket_color


_PIPELINE_FILTER = "Pipeline | *.pipeline"
_logger = logging.getLogger(__name__)


def pipeline_preview_targets(rendering_manager, native_viewport):
    """Include the editor viewport once, even when it wraps a managed target."""
    targets = list(rendering_manager.managed_render_targets)
    if native_viewport is not None:
        target = native_viewport.attachment.viewport.render_target
        if target is not None and not any(
            (other.index, other.generation) == (target.index, target.generation) for other in targets
        ):
            targets.append(target)
    return targets


@dataclass
class NativePipelineEditor:
    document: TcDocument
    controller: PipelineEditorController
    dialog_service: NativeDialogService
    dialog: object
    root: WidgetRef
    toolbar: object
    path_label: object
    status_bar: object
    graph_view: CppNodeGraphView
    _mount_graph_view: Callable[[], CppNodeGraphView]
    context_model: CommandModel
    context_menu: object
    viewport: Callable[[], Rect]
    request_render: Callable[[], None]
    default_directory: Path
    _context_actions: dict[str, Callable[[], None]] = field(default_factory=dict)
    _closed: bool = False

    def show(self) -> None:
        if self._closed:
            raise RuntimeError("native pipeline editor is closed")
        if not self.dialog.open and not self.dialog.show(self.viewport()):
            raise RuntimeError("failed to show native pipeline editor")
        self.request_render()

    def load(self, path: str | Path) -> None:
        self.controller.load(path)
        self.refresh()

    def save(self, path: str | Path | None = None) -> None:
        self.controller.save(path)
        self._sync_labels()

    def refresh(self) -> None:
        if self._closed:
            raise RuntimeError("native pipeline editor is closed")
        if self.graph_view.closed:
            # The native view releases its root on a failed graph replacement.
            self.graph_view = self._mount_graph_view()
        else:
            self.graph_view.set_graph(self.controller.graph)
        self._sync_labels()

    def execute_toolbar(self, stable_id: str) -> None:
        if stable_id == "open":
            self._show_open()
        elif stable_id == "save":
            if self.controller.file_path is None:
                self._show_save()
            else:
                self.save()
        elif stable_id == "save-as":
            self._show_save()

    def show_context(self, event: dict) -> None:
        world = Point(event["world_x"], event["world_y"])
        commands = []
        self._context_actions.clear()
        if event["kind"] == "node":
            node_id = event["node_id"]
            node = self.controller.graph.nodes[node_id]
            if node.data.get("graph_type") in ("ColorGradingPass", "MultiviewColorGradingPass"):
                if self.controller.preview is not None:
                    commands.append(CommandData("stop-preview", "Stop Preview"))
                    self._context_actions["stop-preview"] = self._stop_preview
                for index, destination in enumerate(self.controller.preview_destinations(node)):
                    key = f"preview-{index}"
                    commands.append(CommandData(key, f"Preview on {destination.label}"))
                    self._context_actions[key] = lambda dest=destination: self._start_preview(node, dest)
                commands.append(CommandData("import-lut", "Import 3D LUT (.cube)..."))
                self._context_actions["import-lut"] = lambda: self._show_lut_import(node)
                if node.params.get("lut"):
                    commands.append(CommandData("remove-lut", "Remove 3D LUT"))
                    self._context_actions["remove-lut"] = lambda: self._set_lut(node, "")
            commands.extend(
                [
                    CommandData("delete-node", "Delete Node"),
                    CommandData("rename-node", "Rename..."),
                    CommandData("separator", kind=CommandKind.Separator),
                ]
            )
            self._context_actions["delete-node"] = lambda: self._delete_node(node_id)
            self._context_actions["rename-node"] = lambda: self._rename_node(node_id)
        elif event["kind"] == "edge":
            edge_id = event["edge_id"]
            commands.extend(
                [
                    CommandData("delete-edge", "Delete Connection"),
                    CommandData("separator", kind=CommandKind.Separator),
                ]
            )
            self._context_actions["delete-edge"] = lambda: self._delete_edge(edge_id)
        commands.extend(self._create_commands(world))
        self.context_model.set_commands(commands)
        screen = Point(*self.graph_view.world_to_screen(world.x, world.y))
        if not self.context_menu.show(screen, self.viewport()):
            raise RuntimeError("failed to show native pipeline context menu")
        self.request_render()

    def execute_context(self, stable_id: str) -> None:
        action = self._context_actions.get(stable_id)
        if action is not None:
            action()

    def close(self) -> None:
        if self._closed:
            return
        self._closed = True
        self.controller.stop_preview()
        if self.context_menu.open:
            self.context_menu.dismiss()
        if self.dialog.open:
            self.dialog.activate("close")
        self.graph_view.close()
        if self.document.is_alive(self.context_menu.handle):
            self.document.destroy_widget_recursive(self.context_menu.handle)
        if self.document.is_alive(self.dialog.handle):
            self.document.destroy_widget(self.dialog.handle)

    def _create_commands(self, world: Point) -> list[CommandData]:
        specs = [
            ("render-target-input", "Add Render Target Input", "render_target_input", "RenderTargetInput"),
            ("pipeline-output", "Add Pipeline Output", "pipeline_output", "PipelineOutput"),
            ("output", "Add Output Render Target", "output", "RenderTarget"),
            ("fbo", "Add FBO", "resource", "FBO"),
            ("color-texture", "Add Color Texture", "resource", "Color Texture"),
            ("multiview-fbo", "Add Multiview FBO", "resource", "Multiview FBO"),
            ("multiview-color", "Add Multiview Color Texture", "resource", "Multiview Color Texture"),
            ("multiview-depth", "Add Multiview Depth Texture", "resource", "Multiview Depth Texture"),
            ("depth-texture", "Add Depth Texture", "resource", "Depth Texture"),
            ("shadow-maps", "Add Shadow Maps", "resource", "Shadow Maps"),
            ("external-rt", "Add External RT", "external_rt", "External RT"),
            ("fbo-split", "Add FBO Split", "fbo_split", "FBO Split"),
            ("xr-multiview-target", "Add XR Multiview Target", "external_xr_multiview_fbo", "XR Multiview Target"),
            ("multiview-fbo-split", "Add Multiview FBO Split", "multiview_fbo_split", "Multiview FBO Split"),
            ("multiview-fbo-join", "Add Multiview FBO Join", "multiview_fbo_join", "Multiview FBO Join"),
            ("fbo-join", "Add FBO Join", "fbo_join", "FBO Join"),
        ]
        commands = []
        for stable_id, label, node_type, graph_type in specs:
            command_id = f"add-{stable_id}"
            commands.append(CommandData(command_id, label))
            self._context_actions[command_id] = lambda n=node_type, g=graph_type: self._create_node(
                n,
                g,
                world,
            )
        commands.append(CommandData("separator-passes", kind=CommandKind.Separator))
        for index, (class_name, node_type, label) in enumerate(self.controller.available_passes()):
            command_id = f"add-pass-{index}"
            commands.append(CommandData(command_id, label))
            self._context_actions[command_id] = lambda c=class_name, n=node_type: self._create_node(
                n,
                c,
                world,
            )
        return commands

    def _create_node(self, node_type: str, graph_type: str, world: Point) -> None:
        self.controller.create_node(node_type, graph_type, world.x, world.y)
        self.refresh()

    def _delete_node(self, node_id: str) -> None:
        if self.controller.remove_node(node_id):
            self.refresh()

    def _delete_edge(self, edge_id: str) -> None:
        if self.controller.remove_edge(edge_id):
            self.refresh()

    def _rename_node(self, node_id: str) -> None:
        node = self.controller.graph.nodes.get(node_id)
        if node is None:
            return

        def renamed(value: str | None) -> None:
            if value is not None and self.controller.rename_node(node_id, value):
                self.refresh()

        self.dialog_service.show_input(
            "Rename Pipeline Node",
            "Name:",
            str(node.data.get("instance_name", node.title)),
            renamed,
        )

    def _start_preview(self, node: Node, destination) -> None:
        self.controller.start_preview(node, destination)
        self._sync_labels()

    def _stop_preview(self) -> None:
        self.controller.stop_preview()
        self._sync_labels()

    def _set_lut(self, node: Node, data: str) -> None:
        self.controller.set_param(node, "lut", data)
        if not data or not node.params.get("lut_weight"):
            self.controller.set_param(node, "lut_weight", 1.0 if data else 0.0)
        self.refresh()

    def _show_lut_import(self, node: Node) -> None:
        from termin.render_passes import ColorGradingPass

        graph = self.controller.graph

        def loaded(path: str | None) -> None:
            if not path or self._closed or self.controller.graph is not graph or node.id not in graph.nodes:
                return
            try:
                data = Path(path).read_text(encoding="utf-8-sig")
                if not ColorGradingPass.validate_lut(data):
                    raise ValueError("The LUT file is empty")
                self._set_lut(node, data)
            except (OSError, ValueError) as error:
                _logger.exception("Could not import LUT %s", path)
                self.dialog_service.show_error("Import 3D LUT", str(error))

        self.dialog_service.show_open_file("Import 3D LUT", str(self._current_directory()), "Cube | *.cube", loaded)

    def _show_open(self) -> None:
        directory = self._current_directory()
        self.dialog_service.show_open_file(
            "Open Scene Pipeline",
            str(directory),
            _PIPELINE_FILTER,
            lambda path: self.load(path) if path else None,
        )

    def _show_save(self) -> None:
        directory = self._current_directory()
        name = "pipeline.pipeline"
        if self.controller.file_path is not None:
            name = self.controller.file_path.name
        self.dialog_service.show_save_file(
            "Save Pipeline",
            str(directory),
            _PIPELINE_FILTER,
            lambda path: self.save(path) if path else None,
            default_name=name,
        )

    def _current_directory(self) -> Path:
        if self.controller.file_path is not None:
            return self.controller.file_path.parent
        return self.default_directory

    def _sync_labels(self) -> None:
        self.path_label.text = (
            "(no file)" if self.controller.file_path is None else str(self.controller.file_path)
        )
        preview = self.controller.preview
        self.status_bar.text = (
            f"Preview on {preview.destination.label}" if preview else self.controller.status
        )
        self.request_render()


def build_native_pipeline_editor(
    document: TcDocument,
    controller: PipelineEditorController,
    *,
    dialog_service: NativeDialogService,
    viewport: Callable[[], Rect],
    request_render: Callable[[], None],
    default_directory: str | Path,
) -> NativePipelineEditor:
    content = document.create_vstack("native-pipeline-editor")
    content.stable_id = "editor.pipeline-editor"
    content.preferred_size = Size(1180.0, 760.0)
    content.set_layout_spacing(4.0)
    content.set_layout_padding(EdgeInsets(4.0, 4.0, 4.0, 4.0))
    toolbar_model = CommandModel()
    toolbar_model.set_commands(
        [
            CommandData("open", "Open"),
            CommandData("save", "Save"),
            CommandData("save-as", "Save As"),
        ]
    )
    toolbar = document.create_tool_bar(toolbar_model)
    content.add_fixed_child(toolbar.widget, 36.0)
    path_label = document.create_status_bar("(no file)")
    content.add_fixed_child(path_label.widget, 24.0)
    weak_result: weakref.ReferenceType[NativePipelineEditor] | None = None

    def context_requested(event: dict) -> None:
        owner = weak_result() if weak_result is not None else None
        if owner is not None:
            owner.show_context(event)

    def param_changed(node: Node, name: str, _value: object) -> None:
        controller.synchronize_param(node, name)

    def graph_changed(_revision: int) -> None:
        controller.notify_graph_changed()
        owner = weak_result() if weak_result is not None else None
        if owner is not None:
            owner._sync_labels()

    graph_host = document.create_vstack("native-pipeline-editor-graph")
    content.add_stretch_child(graph_host)

    def mount_graph_view() -> CppNodeGraphView:
        view = CppNodeGraphView(
            document,
            controller.graph_controller,
            node_palette=pipeline_node_palette,
            socket_color=pipeline_socket_color,
            on_context=context_requested,
            on_param_changed=param_changed,
            on_graph_changed=graph_changed,
            on_request_render=request_render,
        )
        graph_host.add_stretch_child(document.ref(view.root_handle))
        return view

    graph_view = mount_graph_view()
    status = document.create_status_bar(controller.status)
    content.add_fixed_child(status.widget, 24.0)
    dialog = document.create_dialog("Pipeline Editor")
    dialog.set_content(content)
    dialog.actions = [DialogAction("close", "Close", is_cancel=True)]
    context_model = CommandModel()
    context_menu = document.create_menu(context_model)
    result = NativePipelineEditor(
        document=document,
        controller=controller,
        dialog_service=dialog_service,
        dialog=dialog,
        root=content,
        toolbar=toolbar,
        path_label=path_label,
        status_bar=status,
        graph_view=graph_view,
        _mount_graph_view=mount_graph_view,
        context_model=context_model,
        context_menu=context_menu,
        viewport=viewport,
        request_render=request_render,
        default_directory=Path(default_directory),
    )
    weak_result = weakref.ref(result)

    def toolbar_action(_index: int, _command_id: int, command) -> None:
        owner = weak_result()
        if owner is not None:
            owner.execute_toolbar(command.stable_id)

    def context_action(_index: int, _command_id: int, command) -> None:
        owner = weak_result()
        if owner is not None:
            owner.execute_context(command.stable_id)

    toolbar.connect_activated(toolbar_action)
    def finished(_result) -> None:
        owner = weak_result()
        if owner is not None and not owner._closed:
            owner._stop_preview()

    dialog.connect_finished(finished)
    context_menu.connect_activated(context_action)
    return result


def connect_pipeline_editor_command(menu_bar, command_id: int, editor: NativePipelineEditor) -> None:
    weak_editor = weakref.ref(editor)

    def activated(_menu_index: int, activated_id: int, _command) -> None:
        if activated_id != command_id:
            return
        owner = weak_editor()
        if owner is not None:
            owner.show()

    menu_bar.connect_activated(activated)


__all__ = [
    "NativePipelineEditor",
    "build_native_pipeline_editor",
    "connect_pipeline_editor_command",
    "pipeline_preview_targets",
]
