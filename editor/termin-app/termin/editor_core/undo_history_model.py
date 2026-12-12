"""Toolkit-neutral snapshots for the editor undo/redo history."""

from __future__ import annotations

from dataclasses import dataclass
from typing import TYPE_CHECKING

from termin.editor_core.signal import Signal
from termin.editor_core.undo_stack import UndoCommand, UndoStack

if TYPE_CHECKING:
    from termin.scene import TcScene


@dataclass(frozen=True)
class UndoHistoryEntry:
    index: int
    text: str


@dataclass(frozen=True)
class UndoHistorySnapshot:
    done: tuple[UndoHistoryEntry, ...]
    undone: tuple[UndoHistoryEntry, ...]


def _entries(commands: list[UndoCommand]) -> tuple[UndoHistoryEntry, ...]:
    return tuple(
        UndoHistoryEntry(index, command.text or command.__class__.__name__)
        for index, command in enumerate(commands)
    )


class UndoHistoryController:
    """Expose the history of the scene currently presented in the editor."""

    def __init__(self, undo_stack: UndoStack, *, scene: TcScene | None = None) -> None:
        self._undo_stack = undo_stack
        self._histories: list[tuple[TcScene, UndoStack]] = []
        if scene is not None:
            self._histories.append((scene, undo_stack))
        self.changed = Signal()

    @property
    def stack(self) -> UndoStack:
        return self._undo_stack

    def discard_closed_scenes(self) -> None:
        self._histories = [(owner, stack) for owner, stack in self._histories if owner.is_alive()]

    def set_scene(self, scene: TcScene | None) -> None:
        """Suspend both branches while another instance (including a Play copy) is shown."""
        self.discard_closed_scenes()
        for owner, stack in self._histories:
            if scene is not None and owner.equal(scene):
                self._undo_stack = stack
                break
        else:
            self._undo_stack = UndoStack(max_depth=self._undo_stack.max_depth)
            if scene is not None:
                self._histories.append((scene, self._undo_stack))
        self.refresh()

    @property
    def snapshot(self) -> UndoHistorySnapshot:
        return UndoHistorySnapshot(
            done=_entries(self._undo_stack.done_commands),
            undone=_entries(self._undo_stack.undone_commands),
        )

    def refresh(self) -> UndoHistorySnapshot:
        snapshot = self.snapshot
        self.changed.emit(snapshot)
        return snapshot


__all__ = ["UndoHistoryController", "UndoHistoryEntry", "UndoHistorySnapshot"]
