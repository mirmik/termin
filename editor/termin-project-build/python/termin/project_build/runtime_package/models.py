"""Shared models for runtime package export."""

from __future__ import annotations

from dataclasses import dataclass, field
from pathlib import Path
from typing import Any


@dataclass
class RuntimePackageExportDiagnostic:
    level: str
    path: str
    message: str

    def to_dict(self) -> dict[str, str]:
        return {
            "level": self.level,
            "path": self.path,
            "message": self.message,
        }


@dataclass
class RuntimePackageExportResult:
    package_dir: Path
    manifest_path: Path
    scene_path: Path
    scene_paths: dict[str, Path] = field(default_factory=dict)
    runtime_backends: tuple[str, ...] = ()
    diagnostics: list[RuntimePackageExportDiagnostic] = field(default_factory=list)


@dataclass
class RuntimeRefs:
    meshes: dict[str, str] = field(default_factory=dict)
    materials: dict[str, str] = field(default_factory=dict)
    textures: dict[str, str] = field(default_factory=dict)
    audio_clips: dict[str, str] = field(default_factory=dict)
    animation_clips: dict[str, str] = field(default_factory=dict)
    skeletons: dict[str, str] = field(default_factory=dict)
    navmeshes: dict[str, str] = field(default_factory=dict)
    foliage_data: dict[str, str] = field(default_factory=dict)
    pipelines: dict[str, str] = field(default_factory=dict)
    sprites: dict[str, str] = field(default_factory=dict)
    sprite_animation_clips: dict[str, str] = field(default_factory=dict)
    tile_maps: dict[str, str] = field(default_factory=dict)
    ui_documents: dict[str, str] = field(default_factory=dict)


@dataclass
class ShaderSpec:
    uuid: str
    name: str
    source_path: str
    vertex_source: str
    fragment_source: str
    language: str
    geometry_source: str = ""
    vertex_entry: str = "main"
    fragment_entry: str = "main"
    geometry_entry: str = "main"
    allow_precompiled_default: bool = False
    features: int = 0
    surface_producer: dict[str, Any] | None = None
    surface_interface_source: str = ""
    surface_interface_identity: str = ""
    source_identity: str = ""
    artifact_role: str = "executable"
    register_in_runtime: bool = True
