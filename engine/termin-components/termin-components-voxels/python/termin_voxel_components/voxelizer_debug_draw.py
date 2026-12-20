"""Debug draw table for VoxelizerComponent."""

from __future__ import annotations

from collections.abc import Callable
from dataclasses import dataclass
from typing import Any

from termin.render.drawable import RenderItem
from termin.voxels.voxel_shader import voxel_display_params


@dataclass(frozen=True)
class VoxelizerDebugLayer:
    enabled: Callable[[Any], bool]
    mesh: Callable[[Any], Any]
    material: Callable[[Any], Any]
    geometry_id: Callable[[Any], int]
    configure_phases: Callable[[Any, Any, int], list[Any]] | None = None


def _configure_vertex_color_voxel_phases(component, material, phase: int) -> list[Any]:
    params = voxel_display_params(component._debug_bounds_min, component._debug_bounds_max)
    return material.set_params(params, phase=phase)


def _configure_inner_contour_phases(component, material, phase: int) -> list[Any]:
    color = (1.0, 0.5, 0.0, 0.5)
    params = voxel_display_params(
        component._debug_bounds_min, component._debug_bounds_max,
        color_below=color, color_above=color, color_surface=(1.0, 1.0, 1.0, color[3]),
    )
    return material.set_params(params, phase=phase)


VOXELIZER_DEBUG_LAYERS = (
    VoxelizerDebugLayer(
        enabled=lambda component: component.show_region_voxels,
        mesh=lambda component: component._debug_region_voxels_mesh,
        material=lambda component: component._get_or_create_debug_material(),
        geometry_id=lambda component: component.GEOMETRY_REGIONS,
        configure_phases=_configure_vertex_color_voxel_phases,
    ),
    VoxelizerDebugLayer(
        enabled=lambda component: component.show_sparse_boundary,
        mesh=lambda component: component._debug_sparse_boundary_mesh,
        material=lambda component: component._get_or_create_debug_material(),
        geometry_id=lambda component: component.GEOMETRY_SPARSE_BOUNDARY,
        configure_phases=_configure_vertex_color_voxel_phases,
    ),
    VoxelizerDebugLayer(
        enabled=lambda component: component.show_sparse_boundary,
        mesh=lambda component: component._debug_inner_contour_mesh,
        material=lambda component: component._get_or_create_transparent_material(),
        geometry_id=lambda component: component.GEOMETRY_INNER_CONTOUR,
        configure_phases=_configure_inner_contour_phases,
    ),
    VoxelizerDebugLayer(
        enabled=lambda component: component.show_simplified_contours,
        mesh=lambda component: component._debug_simplified_contours_mesh,
        material=lambda component: component._get_or_create_line_material(),
        geometry_id=lambda component: component.GEOMETRY_SIMPLIFIED_CONTOURS,
    ),
    VoxelizerDebugLayer(
        enabled=lambda component: component.show_bridged_contours,
        mesh=lambda component: component._debug_bridged_contours_mesh,
        material=lambda component: component._get_or_create_line_material(),
        geometry_id=lambda component: component.GEOMETRY_BRIDGED_CONTOURS,
    ),
    VoxelizerDebugLayer(
        enabled=lambda component: component.show_triangulated,
        mesh=lambda component: component._debug_triangulated_mesh,
        material=lambda component: component._get_or_create_line_material(),
        geometry_id=lambda component: component.GEOMETRY_TRIANGULATED,
    ),
)


class VoxelizerDebugDrawService:
    def phase_mask(self, component) -> int:
        mask = 0
        for layer in VOXELIZER_DEBUG_LAYERS:
            if layer.enabled(component):
                mat = layer.material(component)
                for phase in mat.read_phases():
                    mask |= phase.phase
        return mask

    def _selected_layers(self, component, phase: int):
        for layer in VOXELIZER_DEBUG_LAYERS:
            if not layer.enabled(component):
                continue
            mesh = layer.mesh(component)
            if mesh is None or not mesh.is_valid:
                continue
            material = layer.material(component)
            phases = material.read_phases(phase)
            if phases:
                yield layer, mesh, material, phases

    def collect_materials(self, component, phase: int):
        return [material for _, _, material, _ in self._selected_layers(component, phase)]

    def collect_render_items(
        self,
        component,
        phase: int,
    ) -> list[RenderItem]:
        result: list[RenderItem] = []
        for layer, mesh, material, phases in self._selected_layers(component, phase):
            if layer.configure_phases is not None:
                phases = layer.configure_phases(component, material, phase)

            phases.sort(key=lambda p: p.priority)
            geometry_id = layer.geometry_id(component)
            result.extend(
                RenderItem.mesh(mesh=mesh, phase=p, geometry_id=geometry_id)
                for p in phases
            )

        return result
