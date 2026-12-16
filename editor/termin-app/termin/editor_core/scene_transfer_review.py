"""Choose local scene edits and review the effect of moving them into a generator."""

from __future__ import annotations

from collections.abc import Callable
from pathlib import Path
from typing import TYPE_CHECKING

from termin.base import log

if TYPE_CHECKING:
    from .dialog_service import DialogService
    from .scene_file_controller import SceneFileController
    from .undo_stack import UndoCommand


_TITLE = "Transfer to Generator"


class SceneTransferReview:
    def __init__(
        self, controller: SceneFileController, dialogs: DialogService,
        project_root: Path, push: Callable[[UndoCommand], None],
    ):
        self.controller = controller
        self.dialogs = dialogs
        self.project_root = project_root
        self.push = push
        self.session = controller.editing

    def show(self):
        if self.session is None:
            self._message("Open a derived scene first.")
            return
        try:
            self.view = self.session.view
            self.entries = self.session.transfer_entries()
            if not self.entries:
                self._message("The open layer has no local changes to transfer.")
                return
            self.dialogs.show_multi_choice(
                title=_TITLE,
                message="Choose local changes to compare with a separately generated base. "
                        "Use Ctrl to toggle or Shift to select a range.",
                items=[entry.label for entry in self.entries],
                confirm="Choose Base...",
                on_result=lambda indices: self._run(indices, self._choose_base),
            )
        except Exception as error:
            self._error(error)

    def _message(self, message):
        self.dialogs.show_choice(_TITLE, message, ["Close"], lambda _: None, cancel="Close")

    def _error(self, error):
        log.exception("[SceneOverrides] Could not transfer changes to the generator")
        self.dialogs.show_error(_TITLE, str(error))

    def _run(self, result, action):
        if not result:
            return
        try:
            if self.controller.editing is not self.session or self.session.view is not self.view:
                raise ValueError("The scene changed. Review the current layer again.")
            action(result)
        except Exception as error:
            self._error(error)

    def _choose_base(self, indices):
        selected = tuple(self.entries[i] for i in indices)
        self.dialogs.show_open_file(
            title="Choose Generated Base",
            directory=str(self.project_root),
            filter_string="Scene Files (*.scene)",
            on_result=lambda path: self._run(path, lambda value: self._compare(selected, Path(value))),
        )

    def _compare(self, selected, path):
        review = self.session.compare_transfer(self.project_root, path, selected)
        if not review.matches:
            self.dialogs.show_review(
                title=_TITLE, message="The scenes differ. Adjust the generator and compare again.",
                details=review.details, choices=["Close"], cancel="Close", on_result=lambda _: None,
            )
            return

        def finish(choice):
            if choice == "Apply":
                self._run(choice, lambda _: self.push(review.action()))

        self.dialogs.show_review(
            title=_TITLE,
            message="The scenes match. Apply removes the selected entries from the open layer in one undoable step.",
            details=review.details, choices=["Apply", "Cancel"], cancel="Cancel", on_result=finish,
        )
