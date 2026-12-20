"""Inputs shared by the directional bake, freshness checks and live editor."""

from __future__ import annotations

from dataclasses import dataclass, field
import json

from termin.lighting import Light


def _source(component, light: Light) -> dict:
    # Ignore transforms and runtime shadow-map settings that the integral never
    # sees. In particular a point light has no orientation and the sun no position.
    data = light.to_uniform_dict()
    kind = data["type"]
    if kind not in {"directional", "point", "spot"}:
        raise ValueError(f"{component.entity.name}: unknown light type {kind!r}")
    source = {"mode": component.bake_mode, "type": kind, "color": data["color"], "intensity": data["intensity"]}
    if kind != "point":
        source["direction"] = data["direction"]
    if kind != "directional":
        source.update(position=data["position"], attenuation=data["attenuation"], range=data["range"])
        if data["range"] is not None and data["range"] > 0:
            source["range_falloff"] = "smoothstep-80-100"
    if kind == "spot":
        source.update(inner_angle=data["inner_angle"], outer_angle=data["outer_angle"])
    return source


def light_counts(manifest: dict) -> dict:
    counts = {"mixed": 0, "baked": 0}
    for uid, item in manifest.items():
        if not uid or not isinstance(item["name"], str) or not item["sources"]:
            raise ValueError("invalid light identity or sources")
        for source in item["sources"]:
            counts[source["mode"]] += 1
    return counts


@dataclass
class LightInputs:
    manifest: dict = field(default_factory=dict)
    mixed: list[Light] = field(default_factory=list)
    baked: list[Light] = field(default_factory=list)

    @classmethod
    def collect(cls, scene) -> LightInputs:
        result = cls()
        entries = []
        for component in scene.get_components_of_type("LightComponent"):
            if not component.enabled or component.bake_mode == "dynamic":
                continue
            entity = component.entity
            # Match the scene's light collector. A hidden mesh may still carry a light.
            if not entity.enabled:
                continue
            if not entity.uuid:
                raise ValueError(f"{entity.name}: baking lights requires a stable entity UUID")
            light = component.to_light()
            source = _source(component, light)
            key = json.dumps(source, sort_keys=True, allow_nan=False)
            entries.append((entity.uuid, key, entity.name, source, light))
        # Keep floating-point accumulation deterministic across scene traversal orders.
        for uid, _, name, source, light in sorted(entries, key=lambda e: e[:2]):
            result.manifest.setdefault(uid, {"name": name, "sources": []})["sources"].append(source)
            if source["mode"] == "mixed":
                result.mixed.append(light)
            elif source["mode"] == "baked":
                result.baked.append(light)
            else:
                raise ValueError(f"{name}: unknown bake mode {source['mode']!r}")
        return result

    def changes(self, previous: dict) -> list:
        changed = []
        for uid in sorted(self.manifest.keys() | previous.keys()):
            old, new = previous.get(uid), self.manifest.get(uid)
            if old and new and old["sources"] == new["sources"]:
                continue
            changed.append({
                "uuid": uid, "name": (new or old)["name"],
                "change": "modified" if old and new else "added" if new else "removed",
            })
        return changed
