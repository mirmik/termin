"""Render phase names persisted by the editor and read by the lightweight player."""

import re


PROJECT_RENDER_PHASE_CAPACITY = 48
# tc_phase.h reserves a final NUL in each 32-byte phase field.
MAX_RENDER_PHASE_NAME_LENGTH = 31
_BUILTIN_RENDER_PHASE_NAMES = frozenset({
    "opaque", "transparent", "normal", "depth", "id", "shadow", "ui",
    "editor", "editor_debug", "editor_debug_transparent",
})
_RENDER_PHASE_NAME_PATTERN = re.compile(r"^[A-Za-z0-9_.-]+$")


class RenderPhaseNameError(ValueError):
    """Project phase declarations cannot be represented by the renderer."""


def normalize_render_phase_names(value: object) -> list[str]:
    if value is None:
        return [""] * PROJECT_RENDER_PHASE_CAPACITY
    if not isinstance(value, list) or len(value) != PROJECT_RENDER_PHASE_CAPACITY:
        raise RenderPhaseNameError(
            "render_phase_names must be a list with exactly "
            f"{PROJECT_RENDER_PHASE_CAPACITY} entries"
        )

    result: list[str] = []
    used: set[str] = set()
    for index, raw_name in enumerate(value):
        if not isinstance(raw_name, str):
            raise RenderPhaseNameError(f"render_phase_names[{index}] must be a string")
        name = raw_name.strip()
        if not name:
            result.append("")
            continue
        if len(name) > MAX_RENDER_PHASE_NAME_LENGTH:
            raise RenderPhaseNameError(
                f"render_phase_names[{index}] exceeds {MAX_RENDER_PHASE_NAME_LENGTH} ASCII characters"
            )
        if name in _BUILTIN_RENDER_PHASE_NAMES:
            raise RenderPhaseNameError(
                f"render_phase_names[{index}] duplicates built-in phase '{name}'"
            )
        if not _RENDER_PHASE_NAME_PATTERN.fullmatch(name):
            raise RenderPhaseNameError(f"render_phase_names[{index}] has invalid name '{name}'")
        if name in used:
            raise RenderPhaseNameError(f"render phase '{name}' is assigned more than once")
        used.add(name)
        result.append(name)
    return result
