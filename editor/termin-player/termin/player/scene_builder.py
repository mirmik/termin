"""Shortcuts for generating new scenes with the native scene and component APIs."""

from __future__ import annotations

import math
from pathlib import Path
from uuid import NAMESPACE_URL, uuid5

from termin.engine import SceneKey, SceneRole
from termin.geombase import Quat, SrgbColor, Vec3
from termin.player.project_authoring import AuthoringProject
from termin.project.scene_paths import project_scene_identity
from termin.render import RenderTargetConfig, ViewportConfig, scene_render_mount
from termin.scene import ComponentRegistry, Entity


def _vector(values, label: str) -> Vec3:
    if len(values) != 3 or not all(math.isfinite(v) for v in values):
        raise ValueError(f"{label} must contain three finite numbers")
    return Vec3(*values)


def _look(direction: Vec3, up: Vec3) -> Quat:
    if direction.norm() == 0 or up.norm() == 0 or direction.normalized().cross(up.normalized()).norm() < 1e-8:
        raise ValueError("view direction and up must be non-zero and not parallel")
    return Quat.look_rotation(direction, up=up)


class SceneBuilder:
    """Build a new scene or an in-memory prefab source in an open authoring project."""

    def __init__(self, project: AuthoringProject, path: str | Path | None = None, *, scene_uuid: str):
        if not isinstance(scene_uuid, str) or not scene_uuid.strip() or "\0" in scene_uuid:
            raise ValueError("scene_uuid must be a non-empty stable ID without NUL characters")
        self.project = project
        if path is None:
            self.path = None
            identity = f"draft:{scene_uuid}"
        else:
            path = Path(path).expanduser()
            self.path = project.project_root / path
            if path.suffix != ".scene" or (not path.is_absolute() and ".." in path.parts):
                raise ValueError("use a project-relative .scene path or an absolute path for an external trial")
            if path.is_absolute() and not path.is_relative_to(project.project_root):
                identity = path.resolve().as_posix()
            else:
                identity = project_scene_identity(project.project_root, path)
        self.key = SceneKey(identity, SceneRole.AUTHORING)
        if project.scene_manager.has_scene(self.key):
            raise ValueError(f"scene already open: {self.key.identity}")
        self.scene = project.scene_manager.create_scene(self.key)
        self.scene.uuid = scene_uuid
        self._namespace = uuid5(NAMESPACE_URL, f"termin/scene/{scene_uuid}")
        self._keys: set[str] = set()

    def entity(
        self, key: str, *, name: str | None = None, parent: Entity | None = None,
        position=(0, 0, 0), rotation: Quat | None = None, scale=(1, 1, 1),
    ) -> Entity:
        """Create a node. Position, quaternion and scale are relative to its parent."""
        if not isinstance(key, str) or not key.strip() or "\0" in key or key in self._keys:
            raise ValueError(f"empty, invalid or duplicate entity key: {key!r}")
        if parent is not None and not parent.scene.equal(self.scene):
            raise ValueError(f"{key}: parent belongs to a different scene")
        translation = _vector(position, "position")
        scaling = _vector(scale, "scale")
        if rotation is not None and (
            not isinstance(rotation, Quat) or not rotation.is_finite() or rotation.norm() < 1e-12
        ):
            raise ValueError(f"{key}: rotation must be a finite non-zero Quat")
        uid = str(uuid5(self._namespace, f"entity/{key}"))
        entity = self.scene.add(Entity(name or key, uuid=uid))
        self._keys.add(key)
        if parent is not None:
            entity.set_parent(parent)
        entity.transform.set_local_position(translation)
        if rotation is not None:
            entity.transform.set_local_rotation(rotation.normalized())
        entity.transform.set_local_scale(scaling)
        return entity

    def component(self, entity: Entity, type_name: str, /, **fields):
        """Attach one registered component of this type and check each inspector write."""
        if not entity.scene.equal(self.scene):
            raise ValueError(f"{entity.name}: component target belongs to a different scene")
        registry = ComponentRegistry.instance()
        if not registry.has(type_name) or registry.get_info(type_name)["is_abstract"]:
            raise ValueError(f"unknown or abstract component {type_name!r}; see termin inspect --components")
        if entity.has_component_type(type_name):
            raise ValueError(f"{entity.name} already has {type_name}")
        for required in registry.requirements_of(type_name):
            if not entity.has_component_type(required):
                raise ValueError(f"{entity.name}: add {required} before {type_name}")
        ref = entity.add_component_by_name(type_name)
        try:
            ref.source_id = str(uuid5(self._namespace, f"component/{entity.uuid}/{type_name}"))
            for field, value in fields.items():
                ref.set_field_checked(field, value)
        except Exception:
            entity.remove_component_ref(ref)
            raise
        return ref

    def asset(self, kind: str, selector: str):
        """Look up a runtime asset by UUID or unambiguous exact name, without loading it."""
        resources = self.project.resource_manager
        asset = resources.get_runtime_asset_by_uuid(kind, selector)
        if asset is not None:
            return asset
        matches = resources.find_runtime_assets_by_name(kind, selector)
        if len(matches) != 1:
            raise ValueError(f"{len(matches)} matches for {kind} {selector!r}; choose a UUID from termin inspect --assets {kind}")
        return matches[0]

    def mesh(
        self, key: str, mesh: str = "Cube", *, material: str = "CookTorrancePBR",
        color: tuple[float, float, float] | None = None, bake_static: bool = False,
        visible_in_camera: bool = True, lightmap_scale: float = 1.0, **transform,
    ) -> Entity:
        """Add a mesh and renderer. Optional sRGB color affects only this renderer."""
        if not math.isfinite(lightmap_scale) or lightmap_scale < 0:
            raise ValueError("lightmap_scale must be finite and non-negative")
        geometry = self.asset("mesh", mesh)
        surface = self.asset("material", material)
        if color is not None:
            if len(color) != 3 or not all(0 <= channel <= 1 for channel in color):
                raise ValueError("color must contain three sRGB values in [0, 1]")
            if not surface.ensure_loaded():
                raise RuntimeError(f"cannot load material {surface.name!r} for a color override")
        entity = self.entity(key, **transform)
        self.component(entity, "MeshComponent", mesh=geometry.declare_runtime_mesh())
        ref = self.component(
            entity, "MeshRenderer", material=surface.declare_runtime_material(),
            bake_static=bake_static, visible_in_camera=visible_in_camera, lightmap_scale=lightmap_scale,
        )
        if color is not None:
            renderer = ref.to_python()
            renderer.set_override_material(True)
            override = renderer.get_overridden_material()
            if not override.is_valid:
                raise RuntimeError(f"cannot override material {surface.name!r} on {key}")
            override.color = SrgbColor(*color, 1.0)
        return entity

    def camera(self, key: str, *, eye, target, up=(0, 0, 1), fov_y: float = 45) -> Entity:
        """Wire one full-screen Main viewport to a perspective camera for Play."""
        mount = scene_render_mount(self.scene)
        if mount.viewport_config_count() or mount.render_target_config_count():
            raise ValueError("scene already has a render setup; configure additional views via scene_render_mount")
        if not 0 < fov_y < 180:
            raise ValueError("fov_y must be between 0 and 180 degrees")
        rotation = _look(_vector(target, "target") - _vector(eye, "eye"), _vector(up, "up"))
        camera = self.entity(key, position=eye, rotation=rotation)
        self.component(camera, "CameraComponent", fov_mode="FixVertical", fov_y_degrees=fov_y)
        config = RenderTargetConfig()
        config.name = "MainTarget"
        config.dynamic_resolution = True
        config.camera_uuid = camera.uuid
        config.pipeline_name = "Default"
        config.clear_color = True
        config.clear_depth = True
        config.clear_depth_value = 1.0
        mount.add_render_target_config(config)
        viewport = ViewportConfig()
        viewport.name = "MainViewport"
        viewport.display_name = "Main"
        viewport.render_target_name = config.name
        mount.add_viewport_config(viewport)
        return camera

    def light_probe_volume(
        self, key: str, *, size, spacing: float = 0.25, blend_distance: float = 0.5, **transform,
    ) -> Entity:
        """Refine the world probe grid inside a box. Its transform scale is the full box size."""
        dimensions = _vector(size, "size")
        if dimensions.min_component() <= 0 or "scale" in transform:
            raise ValueError("use positive size for the probe volume dimensions and omit scale")
        if not all(math.isfinite(x) and x > 0 for x in (spacing, blend_distance)):
            raise ValueError("probe spacing and blend_distance must be positive finite distances")
        entity = self.entity(key, scale=size, **transform)
        self.component(entity, "LightProbeVolume", spacing=spacing, blend_distance=blend_distance)
        return entity

    def light(
        self, key: str, *, light_type: str = "point", bake_mode: str = "dynamic", color=(1, 1, 1),
        intensity: float = 1.0, direction=(0, 0, -1), range: float | None = None,
        attenuation=(1, 0, 0), inner_angle: float = math.pi / 12, outer_angle: float = math.pi / 6,
        shadows: bool = False, **transform,
    ) -> Entity:
        """Create a point, spot or directional light. Color is linear, cone half-angles are radians."""
        if light_type not in ("directional", "point", "spot"):
            raise ValueError("light_type must be directional, point or spot")
        if bake_mode not in ("dynamic", "mixed", "baked"):
            raise ValueError("bake_mode must be dynamic, mixed or baked")
        if not math.isfinite(intensity) or intensity < 0 or _vector(color, "color").min_component() < 0:
            raise ValueError("light intensity and color must be non-negative and finite")
        if range is not None and (not math.isfinite(range) or range <= 0):
            raise ValueError("light range must be a positive finite distance or None")
        _vector(attenuation, "attenuation")
        if min(attenuation) < 0 or max(attenuation) <= 0:
            raise ValueError("light attenuation needs non-negative coefficients, at least one positive")
        if not 0 <= inner_angle <= outer_angle <= math.pi:
            raise ValueError("spot half-angles must satisfy 0 <= inner_angle <= outer_angle <= pi")
        if light_type != "point":
            forward = _vector(direction, "direction")
            up = Vec3(0, 1, 0) if forward.x == forward.y == 0 else Vec3(0, 0, 1)
            if "rotation" in transform:
                raise ValueError("use direction to orient a directional light or spotlight")
            transform["rotation"] = _look(forward, up)
        light = self.entity(key, **transform)
        self.component(
            light, "LightComponent", light_type=light_type, bake_mode=bake_mode, color=list(color),
            intensity=intensity, range=0.0 if range is None else range, attenuation=list(attenuation),
            inner_angle=inner_angle, outer_angle=outer_angle, shadows_enabled=shadows,
        )
        return light

    def sun(
        self, key: str = "Sun", *, direction=(1, 2, -3), intensity: float = 1.0, shadows: bool = True,
        color=(1, 1, 1), bake_mode: str = "dynamic",
    ) -> Entity:
        """Add a directional light. Direction points from light toward the scene."""
        return self.light(key, light_type="directional", direction=direction, intensity=intensity,
                          shadows=shadows, color=color, bake_mode=bake_mode)

    def save(self, *, overwrite: bool = False) -> Path:
        """Write the graph through SceneManager. Replacing an existing file is opt-in."""
        if not self.scene.is_alive():
            raise RuntimeError(f"scene already closed: {self.key.identity}")
        if self.path is None:
            raise ValueError("in-memory graph has no output path; use PrefabPersistence.save for a prefab root")
        if not overwrite and (self.path.exists() or self.path.is_symlink()):
            raise FileExistsError(f"scene already exists: {self.path}")
        self.path.parent.mkdir(parents=True, exist_ok=True)
        if not self.project.scene_manager.save_scene(self.key, str(self.path)):
            raise OSError(f"could not save scene: {self.path}")
        return self.path
