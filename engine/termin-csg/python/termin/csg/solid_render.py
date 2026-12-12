"""Debug rendering helpers for termin.csg.Solid objects."""

from __future__ import annotations

from dataclasses import dataclass
from typing import Callable

import numpy as np

from termin.base._geom_native import Vec3
from termin.geombase import SrgbColor

from termin.csg import Solid, to_mesh3
from termin.csg.document_eval import EvaluatedSolid

Vec3Data = tuple[float, float, float]
PointTransform = Callable[[Vec3Data], Vec3Data]


@dataclass
class SolidRenderStyle:
    fill_color: SrgbColor
    edge_color: SrgbColor
    depth_test: bool = True


def draw_solid(
    renderer,
    solid: Solid | EvaluatedSolid,
    style: SolidRenderStyle,
    point_transform: PointTransform | None = None,
) -> None:
    """Draw a CSG solid as filled triangles plus triangle wireframe.

    For evaluated solids the optional local-to-world transform is applied
    after the sketch has been mapped into document space.
    """

    if isinstance(solid, EvaluatedSolid):
        mesh_vertices, triangles = solid.document_geometry("csg-debug-solid")
    else:
        mesh = to_mesh3(solid, "csg-debug-solid", "", True)
        mesh_vertices = np.asarray(mesh.vertices, dtype=np.float32).reshape(-1, 3)
        triangles = np.asarray(mesh.triangles, dtype=np.uint32).reshape(-1, 3)
    vertices = [_transform_vertex(vertex, point_transform) for vertex in mesh_vertices]
    for a, b, c in triangles:
        renderer.triangle(
            _vec3(vertices[a]),
            _vec3(vertices[b]),
            _vec3(vertices[c]),
            style.fill_color,
            style.depth_test,
        )
        renderer.line(_vec3(vertices[a]), _vec3(vertices[b]), style.edge_color, style.depth_test)
        renderer.line(_vec3(vertices[b]), _vec3(vertices[c]), style.edge_color, style.depth_test)
        renderer.line(_vec3(vertices[c]), _vec3(vertices[a]), style.edge_color, style.depth_test)


def _transform_vertex(vertex, point_transform: PointTransform | None) -> Vec3Data:
    point = (float(vertex[0]), float(vertex[1]), float(vertex[2]))
    if point_transform is None:
        return point
    return point_transform(point)


def _vec3(point: Vec3Data) -> Vec3:
    return Vec3(point[0], point[1], point[2])
