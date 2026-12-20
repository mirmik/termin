"""Little-endian GLB track and skin payloads read by runtime_package_rigs.cpp."""

from __future__ import annotations

from dataclasses import dataclass, field
from pathlib import Path
import struct
from typing import TYPE_CHECKING

from termin.project_build.runtime_package.models import RuntimePackageExportDiagnostic, RuntimeRefs

if TYPE_CHECKING:
    from termin.glb.native import NativeGLBDocument


_PATHS = ("translation", "rotation", "scale", "weights")
_INTERPOLATIONS = ("linear", "step", "cubic_spline")


def _encode_tracks(tracks: list[dict]) -> bytes:
    # GLB time is in seconds. Keep the converted float64 values, including tangents.
    payload = bytearray(struct.pack("<4sI", b"TRA1", len(tracks)))
    for track in tracks:
        times, values = track["times"], track["values"]
        payload.extend(struct.pack(
            "<iBBIII", track["target_node_index"], _PATHS.index(track["path"]),
            _INTERPOLATIONS.index(track["interpolation"]), track["components"], len(times), len(values),
        ))
        payload.extend(times.astype("<f8", copy=False).tobytes())
        payload.extend(values.astype("<f8", copy=False).tobytes())
    return bytes(payload)


def _encode_bones(bones: list[dict]) -> bytes:
    payload = bytearray(struct.pack("<4sI", b"TRS1", len(bones)))
    for bone in bones:
        name = bone["name"].encode("utf-8")
        payload.extend(struct.pack("<iI", bone["parent_index"], len(name)))
        payload.extend(name)
        payload.extend(struct.pack(
            "<26d", *bone["inverse_bind_matrix"].to_column_major(),
            *bone["bind_translation"], *bone["bind_rotation"], *bone["bind_scale"],
        ))
    return bytes(payload)


@dataclass
class RigSources:
    clips: dict[str, tuple[str, bytes]] = field(default_factory=dict)
    skeletons: dict[str, tuple[str, bytes]] = field(default_factory=dict)

    def collect(
        self, document: NativeGLBDocument, spec: dict, clips: dict[str, str], skeletons: dict[str, str],
    ) -> None:
        options = {
            "normalize_scale": spec.get("normalize_scale", False),
            "convert_to_z_up": spec.get("convert_to_z_up", True),
            "blender_z_up_fix": spec.get("blender_z_up_fix", False),
        }
        rig = document.rig_data()
        animations = {clip["name"]: i for i, clip in enumerate(rig["animations"])}
        if clips and len(animations) != len(rig["animations"]):
            raise ValueError("duplicate GLB animation names")
        for uid, key in clips.items():
            if uid in self.clips:
                raise ValueError(f"duplicate animation_clip UUID '{uid}'")
            if key not in animations:
                raise ValueError(f"missing animation '{key}' for UUID '{uid}'")
            tracks = document.prepare_animation_tracks(animations[key], **options)
            if not tracks:
                raise ValueError(f"animation '{key}' ({uid}) has no tracks")
            self.clips[uid] = key, _encode_tracks(tracks)
        skins = {"skeleton" if i == 0 else f"skeleton_{i}": i for i in range(len(rig["skins"]))}
        for uid, key in skeletons.items():
            if uid in self.skeletons:
                raise ValueError(f"duplicate skeleton UUID '{uid}'")
            if key not in skins:
                raise ValueError(f"missing skin '{key}' for UUID '{uid}'")
            index = skins[key]
            bones = document.prepare_skeleton_bones(index, **options)
            if not bones:
                raise ValueError(f"skin '{key}' ({uid}) has no bones")
            self.skeletons[uid] = rig["skins"][index]["name"] or key, _encode_bones(bones)

    def write(
        self, root: Path, refs: RuntimeRefs, resources: list[dict[str, str]],
        diagnostics: list[RuntimePackageExportDiagnostic],
    ) -> None:
        for kind, requested, sources in (
            ("animation_clip", refs.animation_clips, self.clips),
            ("skeleton", refs.skeletons, self.skeletons),
        ):
            for uid in sorted(requested):
                path = f"{kind}s/{uid}.bin"
                if uid not in sources:
                    diagnostics.append(RuntimePackageExportDiagnostic(
                        "error", path, f"Cannot resolve {kind} '{requested[uid]}' ({uid}) from GLB metadata",
                    ))
                    continue
                name, payload = sources[uid]
                try:
                    (root / path).parent.mkdir(parents=True, exist_ok=True)
                    (root / path).write_bytes(payload)
                except OSError as exc:
                    diagnostics.append(RuntimePackageExportDiagnostic("error", path, f"Cannot write {kind}: {exc}"))
                    continue
                resources.append({"type": kind, "uuid": uid, "name": name, "path": path})
