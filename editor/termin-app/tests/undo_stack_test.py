import pytest

from termin.editor_core.undo_stack import UndoCommand, UndoStack


class _SetValue(UndoCommand):
    def __init__(self, target, value):
        super().__init__()
        self.target = target
        self.before = target[0]
        self.after = value

    def do(self):
        self.target[0] = self.after

    def undo(self):
        self.target[0] = self.before

    def merge_with(self, other):
        if not isinstance(other, _SetValue) or other.target is not self.target:
            return False
        self.after = other.after
        return True


@pytest.mark.parametrize("depth, discarded", [(0, 0), (2, 1)])
def test_history_round_trip_stops_at_oldest_retained_edit(depth, discarded):
    stack = UndoStack(max_depth=depth)
    value = [0]
    assert stack.undo() is None and stack.redo() is None
    assert not stack.can_undo and not stack.can_redo

    edits = []
    for new in (1, 3, 7):
        edits.append(_SetValue(value, new))
        stack.push(edits[-1])
        assert value == [new]
        assert stack.can_undo and not stack.can_redo

    retained = edits[discarded:]
    assert len(stack) == len(retained)
    for edit in reversed(retained):
        assert stack.undo() is edit
        assert value == [edit.before]
        assert stack.can_redo
        assert stack.can_undo == (edit is not retained[0])
    assert stack.undo() is None
    assert value == [retained[0].before]

    for edit in retained:
        assert stack.redo() is edit
        assert value == [edit.after]
        assert stack.can_undo
        assert stack.can_redo == (edit is not retained[-1])
    assert stack.redo() is None
    assert value == [7]


@pytest.mark.parametrize("merge, previous", [(False, 1), (True, 0)])
def test_new_edit_discards_redo_even_when_merged(merge, previous):
    stack = UndoStack()
    value = [0]
    stack.push(_SetValue(value, 1))
    stack.push(_SetValue(value, 3))
    stack.undo()
    assert value == [1] and stack.can_redo

    stack.push(_SetValue(value, 5), merge=merge)
    assert value == [5] and not stack.can_redo
    assert stack.redo() is None
    stack.undo()
    assert value == [previous]
    assert stack.can_undo == (not merge)
    stack.redo()
    assert value == [5]


def test_rejected_merge_keeps_both_edits_undoable():
    stack = UndoStack()
    first, second = [0], [0]
    stack.push(_SetValue(first, 1))
    stack.push(_SetValue(second, 10), merge=True)
    assert (first, second) == ([1], [10])
    stack.undo()
    assert (first, second) == ([1], [0])
    stack.undo()
    assert (first, second) == ([0], [0])
