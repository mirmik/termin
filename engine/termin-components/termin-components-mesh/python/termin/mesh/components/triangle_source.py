"""Triangle geometry for CPU consumers of scene meshes."""

from __future__ import annotations

import numpy as np

from termin.mesh import Mesh3
from termin.mesh.components.mesh_component import MeshComponent
from termin.scene import Entity


def entity_triangles(
    entity: Entity, frame: np.ndarray | None = None,
) -> tuple[np.ndarray, np.ndarray] | None:
    """Return positions and indices in the given entity-to-output frame (default world)."""
    component = entity.get_component(MeshComponent)
    if component is None:
        return None
    # Resolve lazy geometry once, so indices and positions share a version.
    mesh = component.mesh.mesh
    if mesh is None:
        return None

    positions = mesh.vertices
    indices = mesh.triangles
    if positions is None or not len(positions) or indices is None or not len(indices):
        return None

    if frame is None:
        frame = np.asarray(entity.model_matrix())
    matrix = frame @ component.get_mesh_offset_matrix().to_rows()
    basis = matrix[:3, :3]
    if np.linalg.det(basis) < 0:
        # Keep outward face normals when a reflection reverses winding.
        indices = indices[:, [0, 2, 1]]
    return positions @ basis.T + matrix[:3, 3], indices


def subtree_mesh(root: Entity, *, include_children: bool) -> Mesh3 | None:
    """Combine triangle meshes in the root's local coordinates, without render state."""
    vertices = []
    triangles = []
    offset = 0
    # Compose local transforms directly. The root pose cancels, even when
    # a parent has zero scale. A mesh offset never moves an entity's children.
    stack = [(root, np.eye(4))]
    while stack:
        entity, frame = stack.pop()
        geometry = entity_triangles(entity, frame)
        if geometry is not None:
            points, faces = geometry
            vertices.append(points)
            triangles.append(faces + offset)
            offset += len(points)
        if include_children:
            for child in reversed(entity.transform.children):
                local = child.local_pose().as_mat44().to_rows()
                stack.append((child.entity, frame @ local))

    if not triangles:
        return None
    return Mesh3(
        vertices=np.vstack(vertices).astype(np.float32),
        triangles=np.vstack(triangles).astype(np.uint32),
    )
