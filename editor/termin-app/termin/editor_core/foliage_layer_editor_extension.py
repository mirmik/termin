"""Toolkit-neutral foliage painting extension and presentation state."""

from __future__ import annotations

from collections.abc import Callable
from dataclasses import dataclass
from itertools import product
import math
import random

from termin.base import Action, Key, log
from termin.geombase import Affine3d, Basis3d, Ray3, SrgbColor, Vec3

from termin.foliage import FoliageInstance, TcFoliageData
from termin.mesh import TcMesh
from termin.scene import GeneralTransform3


_COLOR_INSTANCE = (0.35, 1.00, 0.25, 1.00)
_COLOR_BRUSH = (0.05, 0.95, 1.00, 1.00)
_COLOR_ERASE = (1.00, 0.32, 0.20, 1.00)
_COLOR_NORMAL = (1.00, 0.90, 0.25, 1.00)
_VALID_MODES = frozenset(("idle", "paint", "erase"))


@dataclass(frozen=True)
class FoliageBrushSnapshot:
    mode: str
    radius: float
    stamp_count: int
    asset_name: str | None
    instance_count: int


@dataclass
class _BrushHit:
    world_point: Vec3
    world_normal: Vec3


@dataclass
class _StampSurface:
    """Project a stamp onto the picked mesh, including its component offset."""

    mesh: TcMesh
    to_world: Affine3d
    to_mesh: Affine3d
    direction: Vec3

    @classmethod
    def from_entity(cls, entity, normal: Vec3) -> _StampSurface | None:
        from termin.mesh.components import MeshComponent

        component = entity.get_component(MeshComponent) if entity is not None and entity.valid() else None
        if component is None or not component.mesh.is_valid:
            log.error("[FoliageLayerEditor] cannot sample the picked mesh")
            return None
        offset = component.get_mesh_offset_matrix().to_double()
        basis = Basis3d(
            offset.transform_direction(Vec3.unit_x()),
            offset.transform_direction(Vec3.unit_y()),
            offset.transform_direction(Vec3.unit_z()),
        )
        to_world = entity.transform.global_affine() @ Affine3d(basis, offset.get_translation())
        to_mesh = to_world.try_inverse()
        if to_mesh is None:
            log.error("[FoliageLayerEditor] cannot invert the picked mesh transform")
            return None
        return cls(component.mesh, to_world, to_mesh, to_mesh.transform_vector(-normal))

    def project(self, point: Vec3, half_depth: float) -> _BrushHit | None:
        # A chord of the world-space brush sphere. The signed range starts
        # on the positive-normal side and ends on the opposite side.
        reach = half_depth * self.direction.norm()
        hit = self.mesh.raycast(
            Ray3(self.to_mesh.transform_point(point), self.direction),
            min_distance=-reach,
            max_distance=reach,
        )
        if hit is None:
            return None
        normal = self.to_world.try_transform_normal(hit.normal)
        normal = normal.try_normalized() if normal is not None else None
        if normal is None:
            log.error("[FoliageLayerEditor] cannot transform sampled mesh normal")
            return None
        return _BrushHit(self.to_world.transform_point(hit.position), normal)


class _RootSpacing:
    """World-space neighbours shared by existing roots and the current stamp."""

    def __init__(self, spacing: float, radius: float):
        self.spacing = spacing
        # A cell can be wider than the exclusion zone. Keep its index finite
        # for arbitrarily small spacing without changing the distance test.
        self._cell_size = max(spacing, radius / 128)
        self._cells: dict[tuple[int, int, int], list[Vec3]] = {}

    def _cell(self, point: Vec3) -> tuple[int, int, int]:
        return tuple(math.floor(v / self._cell_size) for v in point)

    def add(self, point: Vec3) -> None:
        if self.spacing > 0.0:
            self._cells.setdefault(self._cell(point), []).append(point)

    def overlaps(self, point: Vec3) -> bool:
        if self.spacing == 0.0:
            return False
        x, y, z = self._cell(point)
        for dx, dy, dz in product((-1, 0, 1), repeat=3):
            for other in self._cells.get((x + dx, y + dy, z + dz), ()):
                if (other - point).norm() < self.spacing:
                    return True
        return False


class FoliageLayerEditorExtension:
    """Own foliage brush behavior independently from its frontend widgets."""

    def __init__(self) -> None:
        self._editor = None
        self._entity = None
        self._component_ref = None
        self._component = None
        self._mode = "idle"
        self._radius = 0.5
        self._stamp_count = 1
        self._last_hit: _BrushHit | None = None
        self._tool_active = False
        self._changed_handler: Callable[[FoliageBrushSnapshot], None] | None = None

    @property
    def snapshot(self) -> FoliageBrushSnapshot:
        handle = self._foliage_handle()
        return FoliageBrushSnapshot(
            mode=self._mode,
            radius=self._radius,
            stamp_count=self._stamp_count,
            asset_name=None if handle is None else handle.name,
            instance_count=0 if handle is None else handle.instance_count,
        )

    def set_changed_handler(
        self,
        handler: Callable[[FoliageBrushSnapshot], None] | None,
    ) -> None:
        self._changed_handler = handler
        if handler is not None:
            handler(self.snapshot)

    def attach(self, editor, entity, component_ref) -> None:
        self._editor = editor
        self._entity = entity
        self._component_ref = component_ref
        self._component = component_ref.to_python()
        if self._component is None:
            log.error("[FoliageLayerEditor] failed to resolve FoliageLayerComponent object")
        editor.add_viewport_click_interceptor(self._on_viewport_click)
        editor.add_viewport_key_handler(self._on_key)
        editor.add_viewport_overlay_drawer(self._draw_overlay)
        self._notify_changed()
        log.info("[FoliageLayerEditor] extension attached")

    def detach(self) -> None:
        editor = self._editor
        self._set_tool_active(False)
        if editor is not None:
            editor.remove_viewport_click_interceptor(self._on_viewport_click)
            editor.remove_viewport_key_handler(self._on_key)
            editor.remove_viewport_overlay_drawer(self._draw_overlay)
        self._editor = None
        self._entity = None
        self._component_ref = None
        self._component = None
        self._mode = "idle"
        self._last_hit = None
        self._changed_handler = None
        log.info("[FoliageLayerEditor] extension detached")

    def set_mode(self, mode: str) -> None:
        if mode not in _VALID_MODES:
            log.error(f"[FoliageLayerEditor] invalid brush mode '{mode}'")
            raise ValueError(f"invalid foliage brush mode: {mode}")
        self._mode = mode
        self._set_tool_active(mode != "idle")
        self._notify_changed()
        self._request_viewport_update()
        log.info(f"[FoliageLayerEditor] mode={mode}")

    def change_radius(self, delta: float) -> None:
        self._radius = max(0.05, min(10.0, self._radius + delta))
        self._notify_changed()
        self._request_viewport_update()

    def change_count(self, delta: int) -> None:
        self._stamp_count = max(1, min(128, self._stamp_count + delta))
        self._notify_changed()

    def _notify_changed(self) -> None:
        handler = self._changed_handler
        if handler is not None:
            handler(self.snapshot)

    def _set_tool_active(self, active: bool) -> None:
        if self._tool_active == active:
            return
        editor = self._editor
        if editor is None:
            self._tool_active = active
            return
        if active:
            editor.begin_viewport_tool()
        else:
            editor.end_viewport_tool()
        self._tool_active = active

    def _on_key(self, event) -> bool:
        if self._mode == "idle":
            return False
        if event.key != Key.ESCAPE.value or event.action != Action.PRESS.value:
            return False
        self.set_mode("idle")
        return True

    def _on_viewport_click(self, event) -> bool:
        if self._mode == "idle":
            return False
        surface = event.surface
        if not surface.has_mesh_hit:
            log.error("[FoliageLayerEditor] brush click ignored: no mesh surface hit")
            return True

        handle = self._foliage_handle()
        if handle is None:
            log.error("[FoliageLayerEditor] brush click ignored: foliage asset is not selected")
            return True

        world_point = surface.mesh_point
        world_normal = surface.mesh_normal.try_normalized()
        if world_normal is None or not world_point.is_finite():
            log.error("[FoliageLayerEditor] brush click ignored: invalid mesh hit")
            return True
        entity = self._entity
        if entity is None or not entity.valid():
            log.error("[FoliageLayerEditor] brush click ignored: layer entity is not available")
            return True

        self._last_hit = _BrushHit(world_point, world_normal)
        if self._mode == "paint":
            changed = self._paint(handle, entity.transform, self._last_hit, surface.entity)
        elif self._mode == "erase":
            removed = handle.remove_instances_in_world_radius(world_point, self._radius, entity.transform)
            log.info(f"[FoliageLayerEditor] erased foliage count={removed} total={handle.instance_count}")
            changed = removed > 0
        else:
            changed = False

        if changed and not handle.save():
            log.error(f"[FoliageLayerEditor] failed to save foliage asset: {handle.source_path}")
        self._notify_changed()
        self._request_viewport_update()
        return True

    def _paint(
        self,
        handle: TcFoliageData,
        layer: GeneralTransform3,
        center: _BrushHit,
        surface_entity,
    ) -> bool:
        density = float(self._component.density)
        spacing = float(self._component.min_spacing)
        slope = float(self._component.slope_limit_degrees)
        target = density * math.pi * self._radius * self._radius
        if not (
            math.isfinite(target) and density >= 0.0
            and math.isfinite(spacing) and spacing >= 0.0
            and 0.0 <= slope <= 180.0
        ):
            log.error("[FoliageLayerEditor] invalid density, minimum spacing or slope limit")
            return False
        min_up = math.cos(math.radians(slope)) - 1.0e-12
        if center.world_normal.z < min_up or target == 0.0:
            return False
        to_world = layer.global_affine()
        to_layer = to_world.try_inverse()
        if to_layer is None:
            log.error("[FoliageLayerEditor] cannot invert the layer transform")
            return False

        # Density is a target per square metre. Count bounds the number of
        # attempts even on a dense layer or at the edge of a narrow mesh.
        remaining = math.ceil(target)
        roots = _RootSpacing(spacing, self._radius)
        radius_sq = self._radius * self._radius
        neighbourhood = self._radius + spacing
        for root in handle.instances:
            point = to_world.transform_point(Vec3(root.px, root.py, root.pz))
            distance_sq = (point - center.world_point).norm_squared()
            if distance_sq <= radius_sq:
                remaining -= 1
                if remaining == 0:
                    return False
            if distance_sq <= neighbourhood * neighbourhood:
                roots.add(point)

        surface = None
        if self._stamp_count > 1:
            surface = _StampSurface.from_entity(surface_entity, center.world_normal)
            if surface is None:
                return False
            tangent_a, tangent_b = _basis_from_normal(center.world_normal)
        rng = random.Random((handle.version + 1) * 1000003 + handle.instance_count)
        added = 0
        for _ in range(self._stamp_count):
            hit = center
            if surface is not None:
                ox, oy = _random_disk(rng, self._radius)
                sample = center.world_point + tangent_a * ox + tangent_b * oy
                hit = surface.project(sample, math.sqrt(max(0.0, radius_sq - ox * ox - oy * oy)))
                if hit is None or hit.world_normal.z < min_up:
                    continue
            paint_local_point = to_layer.transform_point(hit.world_point)
            # The renderer rotates the growth axis without stretching the prototype.
            local_normal = layer.transform_direction_inverse(hit.world_normal)
            instance = FoliageInstance()
            instance.px = float(paint_local_point.x)
            instance.py = float(paint_local_point.y)
            instance.pz = float(paint_local_point.z)
            # Use the actual float32 root that the next stamp will read.
            stored = to_world.transform_point(Vec3(instance.px, instance.py, instance.pz))
            if not stored.is_finite():
                log.error("[FoliageLayerEditor] skipped a non-finite foliage root")
                continue
            if (stored - center.world_point).norm_squared() > radius_sq or roots.overlaps(stored):
                continue
            instance.nx = float(local_normal.x)
            instance.ny = float(local_normal.y)
            instance.nz = float(local_normal.z)
            instance.yaw = float(rng.uniform(0.0, math.tau))
            instance.scale = float(self._random_scale(rng))
            instance.variant = 0
            instance.seed = rng.randrange(0, 2**32)
            if not handle.add_instance(instance):
                log.error("[FoliageLayerEditor] failed to add foliage instance")
                break
            roots.add(stored)
            added += 1
            if added == remaining:
                break
        log.info(
            "[FoliageLayerEditor] painted foliage "
            f"count={added} total={handle.instance_count}"
        )
        return added > 0

    def _random_scale(self, rng: random.Random) -> float:
        component = self._component
        if component is None:
            return 1.0
        lo = float(component.scale_min)
        hi = float(component.scale_max)
        if hi < lo:
            lo, hi = hi, lo
        if abs(hi - lo) < 0.000001:
            return lo
        return rng.uniform(lo, hi)

    def _foliage_handle(self) -> TcFoliageData | None:
        component = self._component
        if component is None:
            return None
        uuid = component.foliage_uuid
        if not uuid:
            return None

        handle = TcFoliageData.from_uuid(uuid)
        if handle.is_valid:
            handle.ensure_loaded()
            return handle

        editor = self._editor
        if editor is None:
            return None
        record = editor.resource_manager.external_assets.get_by_uuid("foliage_data", uuid)
        if record is None:
            return None
        handle = TcFoliageData.declare(record.uuid, record.name, record.path)
        if not handle.is_valid:
            return None
        handle.ensure_loaded()
        return handle

    def _world_point_from_local(self, point: Vec3) -> Vec3 | None:
        entity = self._entity
        if entity is None or not entity.valid():
            return None
        return entity.transform.transform_point(point)

    def _request_viewport_update(self) -> None:
        editor = self._editor
        if editor is not None:
            editor.request_viewport_update()

    def _draw_overlay(self) -> None:
        handle = self._foliage_handle()
        if handle is None:
            return

        from termin.render import ImmediateRenderer

        renderer = ImmediateRenderer.instance()
        for instance in handle.instances:
            world = self._world_point_from_local(Vec3(instance.px, instance.py, instance.pz))
            if world is not None:
                renderer.sphere_wireframe(world, 0.07, _color(_COLOR_INSTANCE), 8, False)

        hit = self._last_hit
        if hit is None or self._mode == "idle":
            return
        color = _COLOR_ERASE if self._mode == "erase" else _COLOR_BRUSH
        renderer.sphere_wireframe(hit.world_point, self._radius, _color(color), 24, False)
        renderer.line(
            hit.world_point,
            hit.world_point + hit.world_normal * 0.5,
            _color(_COLOR_NORMAL),
            False,
        )


def _color(value: tuple[float, float, float, float]) -> SrgbColor:
    return SrgbColor(value[0], value[1], value[2], value[3])


def _basis_from_normal(normal: Vec3) -> tuple[Vec3, Vec3]:
    helper = Vec3(0.0, 0.0, 1.0)
    if abs(normal.z) > 0.92:
        helper = Vec3(1.0, 0.0, 0.0)
    tangent_a = helper.cross(normal).normalized()
    tangent_b = normal.cross(tangent_a)
    return tangent_a, tangent_b


def _random_disk(rng: random.Random, radius: float) -> tuple[float, float]:
    angle = rng.uniform(0.0, math.tau)
    distance = math.sqrt(rng.uniform(0.0, 1.0)) * radius
    return (math.cos(angle) * distance, math.sin(angle) * distance)


__all__ = [
    "FoliageBrushSnapshot",
    "FoliageLayerEditorExtension",
]
