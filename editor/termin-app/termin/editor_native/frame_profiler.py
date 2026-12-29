"""Window host for the C++ native frame profiler.

Capture storage, statistics, selection and native model updates live in
``FrameProfilerController``.  This module only attaches its native models to
the editor's process-wide secondary-window/event-loop infrastructure.
"""

from __future__ import annotations

from dataclasses import dataclass
import weakref
from typing import TYPE_CHECKING

from termin.base import log
from termin.editor._editor_native import FrameProfilerController
from termin.gui_native import (
    TcDocument,
    EdgeInsets,
    Size,
    TableColumn,
    TableColumnModel,
    TableColumnPolicy,
    TreeExpansionModel,
    WidgetRef,
    tc_ui_document_create,
    tc_ui_document_destroy,
)

if TYPE_CHECKING:
    from termin.editor_native.ui_host import EditorWindowRegistry, EditorWindowSlot


def _ref(document: TcDocument, reference) -> WidgetRef:
    return reference if isinstance(reference, WidgetRef) else document.ref(reference.handle)


@dataclass
class NativeFrameProfiler:
    document: TcDocument
    window_manager: EditorWindowRegistry
    controller: FrameProfilerController
    root: WidgetRef
    remote_port: object
    remote_token: object
    connect_remote_button: object
    use_local_button: object
    toolbar: object
    timeline: object
    section_table: object
    window: EditorWindowSlot | None = None
    _closed: bool = False
    _syncing_selection: bool = False

    def show(self) -> bool:
        if self._closed:
            raise RuntimeError("native frame profiler is closed")
        if self.window is not None and not self.window.closed:
            return False
        self.controller.start_capture()
        self.controller.update()
        try:
            self.window = self.window_manager.create_window(
                "Frame Profiler",
                1180,
                760,
                document=self.document,
                on_close=self._on_window_closed,
            )
        except Exception:
            self.controller.pause()
            raise
        self.request_render()
        return True

    def update(self) -> bool:
        if self.window is None or self.window.closed:
            return False
        changed = self.controller.update()
        if changed:
            self._sync_timeline_from_controller()
            self.request_render()
        return changed

    @property
    def needs_polling(self) -> bool:
        """Only a visible remote source needs a host-side polling deadline.

        Local capture is serviced after actual host frames. Polling it on a
        timer would turn the profiler's own repaint into a source of new frames.
        """
        return (not self._closed and self.window is not None and not self.window.closed
                and self.controller.using_remote_source)

    def _sync_timeline_from_controller(self) -> None:
        """Project controller state without treating it as user input."""
        self._syncing_selection = True
        try:
            selected = self.controller.selected_frame_number
            if selected >= 0 and self.timeline.selected_id != selected:
                self.timeline.select(selected)
            # Enabling follow selects the newest sample and emits a selection
            # event.  Project the controller's selection first so that this
            # setter cannot echo a programmatic selection back as user input.
            self.timeline.follow_latest = self.controller.follow_latest
        finally:
            self._syncing_selection = False

    def clear(self) -> None:
        self.controller.clear()
        self.request_render()

    def dismiss(self) -> None:
        if self.window is not None and not self.window.closed:
            self.window.close()

    def close(self) -> None:
        if self._closed:
            return
        self._closed = True
        self.dismiss()
        self.controller.close()
        if self.document.is_alive(self.root.handle):
            self.document.destroy_widget_recursive(self.root.handle)
        tc_ui_document_destroy(self.document)

    def request_render(self) -> None:
        if self.window is not None and not self.window.closed:
            self.window.request_render_update()

    def _on_window_closed(self) -> None:
        self.window = None
        self.controller.pause()


def build_native_frame_profiler(
    window_manager: EditorWindowRegistry,
    controller: FrameProfilerController,
) -> NativeFrameProfiler:
    document = tc_ui_document_create()
    try:
        return _build_native_frame_profiler(document, window_manager, controller)
    except Exception:
        tc_ui_document_destroy(document)
        raise


def _build_native_frame_profiler(
    document: TcDocument,
    window_manager: EditorWindowRegistry,
    controller: FrameProfilerController,
) -> NativeFrameProfiler:
    root = document.create_vstack("native-frame-profiler")
    root.stable_id = "editor.frame-profiler"
    root.preferred_size = Size(1180.0, 760.0)
    root.set_layout_padding(EdgeInsets(5.0, 5.0, 5.0, 5.0))
    root.set_layout_spacing(5.0)
    if not document.add_root(root.handle):
        raise RuntimeError("failed to add native frame profiler root")

    connection = document.create_hstack("frame-profiler-connection")
    connection.set_layout_spacing(4.0)
    remote_label = document.create_status_bar("ADB loopback port")
    connection.add_fixed_child(_ref(document, remote_label), 122.0)
    remote_port = document.create_text_input("46051")
    connection.add_fixed_child(_ref(document, remote_port), 78.0)
    token_label = document.create_status_bar("Token")
    connection.add_fixed_child(_ref(document, token_label), 44.0)
    remote_token = document.create_text_input()
    remote_token.placeholder = "per-launch token"
    connection.add_stretch_child(_ref(document, remote_token))
    connect_remote_button = document.create_button("Connect")
    connection.add_fixed_child(_ref(document, connect_remote_button), 82.0)
    use_local_button = document.create_button("Use local")
    connection.add_fixed_child(_ref(document, use_local_button), 88.0)
    root.add_fixed_child(connection, 32.0)

    toolbar = document.create_tool_bar(controller.command_model)
    root.add_fixed_child(_ref(document, toolbar), 30.0)
    summary = document.create_rich_text_view(controller.summary_model)
    summary.show_scrollbar = False
    root.add_fixed_child(_ref(document, summary), 24.0)

    timeline = document.create_frame_timeline(controller.timeline_model)
    timeline.window_size = 180
    timeline.set_warning_ratio(controller.hitch_ratio)
    root.add_fixed_child(_ref(document, timeline), 220.0)

    section_columns = TableColumnModel()
    section_columns.set_columns(
        [
            TableColumn("section", "Section", TableColumnPolicy.Stretch, min_width=180.0),
            TableColumn("inclusive", "Incl ms", TableColumnPolicy.Fixed, width=74.0),
            TableColumn("self", "Self ms", TableColumnPolicy.Fixed, width=74.0),
            TableColumn("percent", "% frame", TableColumnPolicy.Fixed, width=68.0),
            TableColumn("coverage", "Child %", TableColumnPolicy.Fixed, width=66.0),
            TableColumn("calls", "N", TableColumnPolicy.Fixed, width=42.0),
        ]
    )
    section_expansion = TreeExpansionModel()
    section_table = document.create_tree_table_widget(
        controller.section_model,
        section_columns,
        section_expansion,
    )
    detail_view = document.create_rich_text_view(controller.detail_model)
    details = document.create_splitter(True, "frame-profiler-details")
    details.set_first(_ref(document, section_table))
    details.set_second(_ref(document, detail_view))
    details.set_min_extents(420.0, 240.0)
    details.split_fraction = 0.72
    root.add_stretch_child(_ref(document, details))

    status = document.create_rich_text_view(controller.status_model)
    status.show_scrollbar = False
    root.add_fixed_child(_ref(document, status), 24.0)

    profiler = NativeFrameProfiler(
        document=document,
        window_manager=window_manager,
        controller=controller,
        root=root,
        remote_port=remote_port,
        remote_token=remote_token,
        connect_remote_button=connect_remote_button,
        use_local_button=use_local_button,
        toolbar=toolbar,
        timeline=timeline,
        section_table=section_table,
    )
    weak_profiler = weakref.ref(profiler)

    def activated(_index: int, command_id: int, _command) -> None:
        owner = weak_profiler()
        if owner is not None and owner.controller.activate(command_id):
            owner._sync_timeline_from_controller()
            owner.request_render()

    def selected(frame_number: int) -> None:
        owner = weak_profiler()
        if owner is None or frame_number < 0:
            return
        if owner._syncing_selection or frame_number == owner.controller.selected_frame_number:
            return
        owner.controller.select_frame(frame_number)
        owner.request_render()

    def section_selected(node: int) -> None:
        owner = weak_profiler()
        if owner is not None:
            owner.controller.show_section_details(node)
            owner.request_render()

    def connect_remote() -> None:
        owner = weak_profiler()
        if owner is None:
            return
        try:
            port = int(owner.remote_port.text)
        except ValueError:
            port = 0
        if not 1 <= port <= 65535 or not owner.remote_token.text:
            message = "Enter a port from 1 to 65535 and a non-empty session token."
            log.error(f"[Frame Profiler] {message}")
            owner.controller.status_model.set_text(message)
            owner.request_render()
            return
        if owner.controller.connect_remote(port, owner.remote_token.text):
            owner._sync_timeline_from_controller()
            owner.request_render()

    def use_local() -> None:
        owner = weak_profiler()
        if owner is not None and owner.controller.disconnect_remote():
            owner._sync_timeline_from_controller()
            owner.request_render()

    toolbar.connect_activated(activated)
    timeline.connect_selection_changed(selected)
    section_table.connect_selection_changed(section_selected)
    remote_port.connect_submitted(lambda _text: connect_remote())
    remote_token.connect_submitted(lambda _text: connect_remote())
    connect_remote_button.connect_clicked(connect_remote)
    use_local_button.connect_clicked(use_local)
    return profiler


def connect_frame_profiler_command(menu_bar, command_id: int, profiler) -> None:
    weak_profiler = weakref.ref(profiler)

    def activated(_menu_index: int, activated_id: int, _command) -> None:
        if activated_id != command_id:
            return
        owner = weak_profiler()
        if owner is not None:
            owner.show()

    menu_bar.connect_activated(activated)


__all__ = [
    "NativeFrameProfiler",
    "build_native_frame_profiler",
    "connect_frame_profiler_command",
]
