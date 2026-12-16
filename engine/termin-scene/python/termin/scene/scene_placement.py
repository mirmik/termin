"""Resolve a layer's parent links and explicit neighbour constraints before projection."""

from __future__ import annotations

from collections.abc import Callable, Iterable


def check_parents(parents: dict[str, str | None], source: str) -> None:
    checked = set()
    for uid in parents:
        chain = set()
        cursor = uid
        while cursor in parents and cursor not in checked:
            if cursor in chain:
                raise ValueError(f"{source}: cycle in entity parents at {cursor!r}")
            chain.add(cursor)
            cursor = parents[cursor]
        checked.update(chain)


def sibling_groups(
    previous: dict[str, str | None],
    parents: dict[str, str | None],
    reordered: Iterable[str | None],
    siblings: Callable[[str | None], list[dict]],
) -> dict[str | None, list[str]]:
    """Collect only affected lists. Move siblings together in their inherited order."""
    groups = {}
    new_items = []
    for uid, parent in parents.items():
        if uid not in previous:
            new_items.append(uid)
            groups[parent] = []
        elif previous[uid] != parent:
            groups[previous[uid]] = []
            groups[parent] = []
    for parent in reordered:
        groups[parent] = []

    incoming = []
    for parent, items in groups.items():
        for node in siblings(parent):
            uid = node["uuid"]
            if parents[uid] == parent:
                items.append(uid)
            else:
                incoming.append(uid)
    for uid in incoming:
        groups[parents[uid]].append(uid)
    for uid in new_items:
        groups[parents[uid]].append(uid)
    return groups


def ordered_siblings(
    siblings: list[str], after: dict[str, str | None], path: str,
    *, anchors: dict[str, str] | None = None,
) -> tuple[list[str], set[str]]:
    """Splice chains into the inherited list and report requests with a lost anchor."""
    if not after:
        return siblings, set()
    if anchors is None:
        anchors = {item: item for item in siblings}
    claimed = {}
    successor = {}
    missing = set()
    for item, anchor in after.items():
        if anchor in claimed:
            raise ValueError(f"{path}: ambiguous placement of {claimed[anchor]!r} and {item!r} after {anchor!r}")
        claimed[anchor] = item
        if anchor is not None and anchor not in anchors:
            missing.add(item)
        else:
            successor[anchors[anchor] if anchor is not None else None] = item

    result = []

    def emit_chain(anchor):
        while anchor in successor:
            anchor = successor.pop(anchor)
            result.append(anchor)

    emit_chain(None)
    for item in siblings:
        if item not in after or item in missing:
            result.append(item)
            emit_chain(item)
    if successor:
        raise ValueError(f"{path}: cycle in after links at {next(iter(successor))!r}")
    return result, missing
