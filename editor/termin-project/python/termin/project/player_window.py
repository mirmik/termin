"""Persisted window and frame-rate settings shared by project tools and Player."""

from __future__ import annotations

from dataclasses import asdict, dataclass


def _warn(message: str) -> None:
    from termin.base import log

    log.warning(f"[ProjectSettings] {message}")


@dataclass(frozen=True)
class ProjectPlayerWindowSettings:
    width: int = 1280
    height: int = 720
    fullscreen: bool = True
    vsync: bool = True
    target_fps: int = 0
    software_cursor: bool = False

    def to_dict(self) -> dict:
        return asdict(self)

    @classmethod
    def from_dict(cls, data: object) -> ProjectPlayerWindowSettings:
        if data is None:
            return cls()
        if not isinstance(data, dict):
            _warn("player_window must be an object, using defaults")
            return cls()

        def integer(key: str, default: int, minimum: int) -> int:
            value = data.get(key, default)
            if type(value) is int and minimum <= value <= 2_147_483_647:
                return value
            _warn(f"player_window.{key} must be an integer >= {minimum}, using {default}")
            return default

        def boolean(key: str, default: bool) -> bool:
            value = data.get(key, default)
            if isinstance(value, bool):
                return value
            _warn(f"player_window.{key} must be a boolean, using {default}")
            return default

        return cls(
            width=integer("width", cls.width, 1),
            height=integer("height", cls.height, 1),
            fullscreen=boolean("fullscreen", cls.fullscreen),
            vsync=boolean("vsync", cls.vsync),
            target_fps=integer("target_fps", cls.target_fps, 0),
            software_cursor=boolean("software_cursor", cls.software_cursor),
        )
