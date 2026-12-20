"""Small editable document model for procedural CSG construction."""

from __future__ import annotations

from dataclasses import dataclass, field
from uuid import uuid4

from termin.base import log
from termin.geombase import Affine3d, Basis3d, Vec3

from termin.csg.operation_specs import (
    BOOLEAN_OPERATION_KINDS,
    OPERATION_KIND_WALL,
    PRIMITIVE_KINDS,
    PRIMITIVE_OPERATION_KIND,
    boolean_operation_label,
    extrude_default_params,
    operation_transform_defaults,
    primitive_default_params,
    primitive_label,
    wall_default_params,
)

Vec2Data = tuple[float, float]
Vec3Data = tuple[float, float, float]
CONTOUR_ROLE_OUTER = "outer"
CONTOUR_ROLE_HOLE = "hole"
CONTOUR_ROLES = {CONTOUR_ROLE_OUTER, CONTOUR_ROLE_HOLE}


def _new_id(prefix: str) -> str:
    return f"{prefix}_{uuid4().hex[:12]}"


def _plane_error(message: str) -> ValueError:
    log.error(f"[ProceduralMeshDocument] invalid sketch plane: {message}")
    return ValueError(message)


def _plane_vector(value, name: str) -> Vec3:
    try:
        vector = Vec3(value)
    except (TypeError, ValueError, RuntimeError, OverflowError) as exc:
        raise _plane_error(f"{name} requires three coordinates: {exc}") from exc
    if not vector.is_finite():
        raise _plane_error(f"{name} must be finite")
    return vector


def _as_vec2(value) -> Vec2Data:
    return (float(value[0]), float(value[1]))


def _validated_contour_role(role: str) -> str:
    contour_role = str(role)
    if contour_role not in CONTOUR_ROLES:
        log.error(f"[ProceduralMeshDocument] invalid contour role '{role}', using outer")
        return CONTOUR_ROLE_OUTER
    return contour_role


def _validated_primitive_kind(kind: str) -> str:
    primitive_kind = str(kind)
    if primitive_kind not in PRIMITIVE_KINDS:
        log.error(f"[ProceduralMeshDocument] invalid primitive kind '{kind}'")
        return ""
    return primitive_kind


class ProceduralPlane:
    """Checked right-handed frame with read-only public coordinate tuples."""

    __slots__ = ("_frame",)

    def __init__(
        self,
        origin: Vec3Data | Vec3 = (0.0, 0.0, 0.0),
        x_axis: Vec3Data | Vec3 = (1.0, 0.0, 0.0),
        y_axis: Vec3Data | Vec3 = (0.0, 1.0, 0.0),
    ):
        origin = _plane_vector(origin, "origin")
        x = _plane_vector(x_axis, "x_axis")
        y = _plane_vector(y_axis, "y_axis")
        # Preserve the authored axes exactly on a JSON round trip. Scaling or
        # orthogonalizing invalid input would move existing sketch points.
        tolerance = 1.0e-9
        if (abs(x.norm_squared() - 1.0) > tolerance
                or abs(y.norm_squared() - 1.0) > tolerance
                or abs(x.dot(y)) > tolerance):
            raise _plane_error("x_axis and y_axis must be orthonormal")
        self._frame = Affine3d(Basis3d(x, y, x.cross(y).normalized()), origin)

    def __eq__(self, other):
        if not isinstance(other, ProceduralPlane):
            return NotImplemented
        return self.to_dict() == other.to_dict()

    @property
    def frame(self) -> Affine3d:
        """Return a copy so callers can adapt the Z axis for oblique extrusion."""
        return Affine3d(self._frame.basis, self._frame.translation)

    @property
    def origin(self) -> Vec3Data:
        return tuple(self._frame.translation)

    @property
    def x_axis(self) -> Vec3Data:
        return tuple(self._frame.basis.x)

    @property
    def y_axis(self) -> Vec3Data:
        return tuple(self._frame.basis.y)

    @property
    def normal(self) -> Vec3Data:
        return tuple(self._frame.basis.z)

    @classmethod
    def from_points(cls, points: list[Vec3Data], *, allow_collinear: bool = False) -> "ProceduralPlane":
        if len(points) < 2:
            raise _plane_error("at least two points are required")
        vertices = [_plane_vector(point, "point") for point in points]
        origin = vertices[0]
        x_axis = (vertices[1] - origin).try_normalized(1.0e-9)
        if x_axis is None:
            raise _plane_error("the first edge is degenerate")
        for point in vertices[2:]:
            normal = x_axis.cross(point - origin).try_normalized(1.0e-6)
            if normal is not None:
                return cls(origin, x_axis, normal.cross(x_axis).normalized())
        if len(points) > 2 and not allow_collinear:
            raise _plane_error("collinear contour points")

        # A straight path only fixes one axis. Keep the transverse axis
        # horizontal unless the path itself is vertical.
        y_axis = Vec3.unit_z().cross(x_axis).try_normalized(1.0e-9)
        if y_axis is None:
            y_axis = x_axis.cross(Vec3.unit_x()).normalized()
        return cls(origin=origin, x_axis=x_axis, y_axis=y_axis)

    def project(self, point: Vec3Data) -> Vec2Data:
        rel = _plane_vector(point, "point") - self._frame.translation
        return (rel.dot(self._frame.basis.x), rel.dot(self._frame.basis.y))

    def unproject(self, point: Vec2Data) -> Vec3Data:
        return tuple(self._frame.transform_point(Vec3(point[0], point[1], 0.0)))

    def to_dict(self) -> dict:
        return {
            "origin": list(self.origin),
            "x_axis": list(self.x_axis),
            "y_axis": list(self.y_axis),
        }

    @classmethod
    def from_dict(cls, data: dict) -> "ProceduralPlane":
        if not isinstance(data, dict):
            raise _plane_error("plane must be an object")
        return cls(
            origin=data.get("origin", (0.0, 0.0, 0.0)),
            x_axis=data.get("x_axis", (1.0, 0.0, 0.0)),
            y_axis=data.get("y_axis", (0.0, 1.0, 0.0)),
        )


@dataclass
class ContourDocument:
    id: str = field(default_factory=lambda: _new_id("contour"))
    name: str = "Contour"
    points: list[Vec2Data] = field(default_factory=list)
    role: str = CONTOUR_ROLE_OUTER
    parent_contour_id: str | None = None

    def to_dict(self) -> dict:
        return {
            "id": self.id,
            "name": self.name,
            "points": [[p[0], p[1]] for p in self.points],
            "role": self.role,
            "parent_contour_id": self.parent_contour_id,
        }

    @classmethod
    def from_dict(cls, data: dict) -> "ContourDocument":
        role = str(data.get("role", CONTOUR_ROLE_OUTER))
        if role not in CONTOUR_ROLES:
            log.error(f"[ProceduralMeshDocument] invalid contour role '{role}', using outer")
            role = CONTOUR_ROLE_OUTER
        parent_value = data.get("parent_contour_id")
        parent_contour_id = None if parent_value is None else str(parent_value)
        return cls(
            id=str(data.get("id", _new_id("contour"))),
            name=str(data.get("name", "Contour")),
            points=[_as_vec2(p) for p in data.get("points", [])],
            role=role,
            parent_contour_id=parent_contour_id,
        )


@dataclass
class SketchPathDocument:
    id: str = field(default_factory=lambda: _new_id("path"))
    name: str = "Path"
    points: list[Vec2Data] = field(default_factory=list)
    closed: bool = False
    purpose: str = "wall"

    def to_dict(self) -> dict:
        return {
            "id": self.id,
            "name": self.name,
            "points": [[p[0], p[1]] for p in self.points],
            "closed": bool(self.closed),
            "purpose": self.purpose,
        }

    @classmethod
    def from_dict(cls, data: dict) -> "SketchPathDocument":
        return cls(
            id=str(data.get("id", _new_id("path"))),
            name=str(data.get("name", "Path")),
            points=[_as_vec2(p) for p in data.get("points", [])],
            closed=bool(data.get("closed", False)),
            purpose=str(data.get("purpose", "wall")),
        )


@dataclass
class SketchItemDocument:
    id: str = field(default_factory=lambda: _new_id("sketch"))
    name: str = "Sketch"
    plane: ProceduralPlane = field(default_factory=ProceduralPlane)
    contours: list[ContourDocument] = field(default_factory=list)
    paths: list[SketchPathDocument] = field(default_factory=list)

    def add_contour_from_points(
        self,
        points: list[Vec3Data],
        role: str = CONTOUR_ROLE_OUTER,
        parent_contour_id: str | None = None,
    ) -> ContourDocument | None:
        if len(points) < 3:
            log.error(f"[ProceduralMeshDocument] contour needs at least 3 points, got {len(points)}")
            return None
        contour_role = _validated_contour_role(role)
        if contour_role == CONTOUR_ROLE_OUTER:
            parent_id = None
        else:
            parent_id = str(parent_contour_id) if parent_contour_id else ""
            parent = self.find_contour(parent_id)
            if parent is None or parent.role != CONTOUR_ROLE_OUTER:
                log.error(
                    "[ProceduralMeshDocument] cannot create hole contour: "
                    f"outer parent not found '{parent_id}'"
                )
                return None
        try:
            projected = [self.plane.project(point) for point in points]
        except ValueError:
            return None
        contour = ContourDocument(
            name=f"Contour {len(self.contours) + 1}",
            points=projected,
            role=contour_role,
            parent_contour_id=parent_id if contour_role == CONTOUR_ROLE_HOLE else None,
        )
        self.contours.append(contour)
        return contour

    def contour_points(self, contour: ContourDocument) -> list[Vec3Data]:
        return [self.plane.unproject(point) for point in contour.points]

    def add_path_from_points(
        self,
        points: list[Vec3Data],
        purpose: str = "wall",
        closed: bool = False,
    ) -> SketchPathDocument | None:
        if len(points) < 2:
            log.error(f"[ProceduralMeshDocument] path needs at least 2 points, got {len(points)}")
            return None
        try:
            projected = [self.plane.project(point) for point in points]
        except ValueError:
            return None
        path = SketchPathDocument(
            name=f"Path {len(self.paths) + 1}",
            points=projected,
            closed=bool(closed),
            purpose=str(purpose),
        )
        self.paths.append(path)
        return path

    def path_points(self, path: SketchPathDocument) -> list[Vec3Data]:
        return [self.plane.unproject(point) for point in path.points]

    def find_contour(self, contour_id: str) -> ContourDocument | None:
        for contour in self.contours:
            if contour.id == contour_id:
                return contour
        return None

    def find_path(self, path_id: str) -> SketchPathDocument | None:
        for path in self.paths:
            if path.id == path_id:
                return path
        return None

    def outer_contours(self) -> list[ContourDocument]:
        return [contour for contour in self.contours if contour.role == CONTOUR_ROLE_OUTER]

    def hole_contours_for_outer(self, outer_contour_id: str) -> list[ContourDocument]:
        return [
            contour
            for contour in self.contours
            if contour.role == CONTOUR_ROLE_HOLE and contour.parent_contour_id == outer_contour_id
        ]

    def to_dict(self) -> dict:
        return {
            "id": self.id,
            "name": self.name,
            "kind": "sketch",
            "plane": self.plane.to_dict(),
            "contours": [contour.to_dict() for contour in self.contours],
            "paths": [path.to_dict() for path in self.paths],
        }

    @classmethod
    def from_dict(cls, data: dict) -> "SketchItemDocument":
        return cls(
            id=str(data.get("id", _new_id("sketch"))),
            name=str(data.get("name", "Sketch")),
            plane=ProceduralPlane.from_dict(data.get("plane", {})),
            contours=[ContourDocument.from_dict(c) for c in data.get("contours", [])],
            paths=[SketchPathDocument.from_dict(p) for p in data.get("paths", [])],
        )


@dataclass
class OperationDocument:
    id: str = field(default_factory=lambda: _new_id("operation"))
    name: str = "Operation"
    kind: str = "unknown"
    inputs: list[str] = field(default_factory=list)
    params: dict = field(default_factory=dict)
    enabled: bool = True

    def to_dict(self) -> dict:
        return {
            "id": self.id,
            "name": self.name,
            "kind": self.kind,
            "inputs": self.inputs[:],
            "params": dict(self.params),
            "enabled": bool(self.enabled),
        }

    @classmethod
    def from_dict(cls, data: dict) -> "OperationDocument":
        return cls(
            id=str(data.get("id", _new_id("operation"))),
            name=str(data.get("name", "Operation")),
            kind=str(data.get("kind", "unknown")),
            inputs=[str(item) for item in data.get("inputs", [])],
            params=dict(data.get("params", {})),
            enabled=bool(data.get("enabled", True)),
        )


@dataclass
class ProceduralMeshDocument:
    version: int = 1
    items: list[SketchItemDocument] = field(default_factory=list)
    operations: list[OperationDocument] = field(default_factory=list)

    def add_contour_from_points(self, points: list[Vec3Data]) -> ContourDocument | None:
        try:
            plane = ProceduralPlane.from_points(points)
        except ValueError:
            return None
        return self.add_contour_on_plane_from_points(points, plane)

    def add_contour_on_plane_from_points(
        self,
        points: list[Vec3Data],
        plane: ProceduralPlane,
        role: str = CONTOUR_ROLE_OUTER,
        parent_contour_id: str | None = None,
    ) -> ContourDocument | None:
        sketch = SketchItemDocument(
            name=f"Sketch {len(self.items) + 1}",
            plane=plane,
        )
        contour = sketch.add_contour_from_points(points, role=role, parent_contour_id=parent_contour_id)
        if contour is None:
            return None
        self.items.append(sketch)
        return contour

    def add_contour_to_sketch_from_points(
        self,
        sketch_id: str,
        points: list[Vec3Data],
        role: str = CONTOUR_ROLE_OUTER,
        parent_contour_id: str | None = None,
    ) -> ContourDocument | None:
        sketch = self.find_sketch(sketch_id)
        if sketch is None:
            log.error(f"[ProceduralMeshDocument] cannot add contour: sketch not found '{sketch_id}'")
            return None
        return sketch.add_contour_from_points(points, role=role, parent_contour_id=parent_contour_id)

    def add_path_on_plane_from_points(
        self,
        points: list[Vec3Data],
        plane: ProceduralPlane,
        purpose: str = "wall",
        closed: bool = False,
    ) -> SketchPathDocument | None:
        sketch = SketchItemDocument(
            name=f"Sketch {len(self.items) + 1}",
            plane=plane,
        )
        path = sketch.add_path_from_points(points, purpose=purpose, closed=closed)
        if path is None:
            return None
        self.items.append(sketch)
        return path

    def add_path_to_sketch_from_points(
        self,
        sketch_id: str,
        points: list[Vec3Data],
        purpose: str = "wall",
        closed: bool = False,
    ) -> SketchPathDocument | None:
        sketch = self.find_sketch(sketch_id)
        if sketch is None:
            log.error(f"[ProceduralMeshDocument] cannot add path: sketch not found '{sketch_id}'")
            return None
        return sketch.add_path_from_points(points, purpose=purpose, closed=closed)

    def find_sketch_id_for_contour(self, contour_id: str) -> str:
        for item in self.items:
            for contour in item.contours:
                if contour.id == contour_id:
                    return item.id
        return ""

    def find_contour_ref(self, contour_id: str) -> tuple[SketchItemDocument, ContourDocument] | None:
        for item in self.items:
            for contour in item.contours:
                if contour.id == contour_id:
                    return (item, contour)
        return None

    def find_sketch_id_for_path(self, path_id: str) -> str:
        for item in self.items:
            for path in item.paths:
                if path.id == path_id:
                    return item.id
        return ""

    def find_path_ref(self, path_id: str) -> tuple[SketchItemDocument, SketchPathDocument] | None:
        for item in self.items:
            for path in item.paths:
                if path.id == path_id:
                    return (item, path)
        return None

    def contour_count(self) -> int:
        return sum(len(item.contours) for item in self.items)

    def path_count(self) -> int:
        return sum(len(item.paths) for item in self.items)

    def contour_ids(self) -> list[str]:
        ids: list[str] = []
        for item in self.items:
            for contour in item.contours:
                ids.append(contour.id)
        return ids

    def find_sketch(self, sketch_id: str) -> SketchItemDocument | None:
        for item in self.items:
            if item.id == sketch_id:
                return item
        return None

    def find_operation(self, operation_id: str) -> OperationDocument | None:
        for operation in self.operations:
            if operation.id == operation_id:
                return operation
        return None

    def used_source_sketch_ids(self) -> set[str]:
        ids: set[str] = set()
        for operation in self.operations:
            source_id = operation.params.get("source_sketch_id", "")
            if operation.enabled and source_id:
                ids.add(str(source_id))
        return ids

    def used_input_operation_ids(self) -> set[str]:
        ids: set[str] = set()
        operation_ids = {operation.id for operation in self.operations}
        for operation in self.operations:
            if not operation.enabled or operation.kind not in BOOLEAN_OPERATION_KINDS:
                continue
            for input_id in operation.inputs:
                if input_id in operation_ids:
                    ids.add(input_id)
        return ids

    def add_extrude_operation(
        self,
        height: float = 1.0,
        contour_ids: list[str] | None = None,
        vector: Vec3Data | None = None,
    ) -> OperationDocument | None:
        """Extrude outer contours of one unambiguous sketch."""
        if contour_ids is None:
            candidates = [sketch for sketch in self.items if sketch.outer_contours()]
            if len(candidates) != 1:
                log.error(
                    "[ProceduralMeshDocument] cannot create extrude operation: "
                    f"expected one sketch with outer contours, found {len(candidates)}"
                )
                return None
            sketch = candidates[0]
        else:
            if not contour_ids or len(set(contour_ids)) != len(contour_ids):
                log.error("[ProceduralMeshDocument] extrude needs distinct outer contours")
                return None
            ref = self.find_contour_ref(contour_ids[0])
            if ref is None:
                log.error(f"[ProceduralMeshDocument] extrude contour not found '{contour_ids[0]}'")
                return None
            sketch, _ = ref
            outer_ids = {contour.id for contour in sketch.outer_contours()}
            if not outer_ids.issuperset(contour_ids):
                log.error("[ProceduralMeshDocument] extrude needs outer contours from a single sketch")
                return None
        return self._add_extrude(sketch, height, vector, contour_ids)

    def add_extrude_operation_for_sketch(
        self,
        sketch_id: str,
        height: float = 1.0,
        vector: Vec3Data | None = None,
    ) -> OperationDocument | None:
        sketch = self.find_sketch(sketch_id)
        if sketch is None:
            log.error(f"[ProceduralMeshDocument] cannot create extrude operation: sketch not found '{sketch_id}'")
            return None
        return self._add_extrude(sketch, height, vector)

    def _add_extrude(
        self,
        sketch: SketchItemDocument,
        height: float,
        vector: Vec3Data | None,
        contour_ids: list[str] | None = None,
    ) -> OperationDocument | None:
        if sketch.paths:
            log.error(
                "[ProceduralMeshDocument] cannot create extrude operation: "
                f"sketch has open paths sketch='{sketch.id}' paths={len(sketch.paths)}"
            )
            return None
        inputs = [c.id for c in sketch.outer_contours()] if contour_ids is None else list(contour_ids)
        if not inputs:
            log.error(f"[ProceduralMeshDocument] cannot create extrude operation: sketch has no outer contours '{sketch.id}'")
            return None
        extrusion_vector = sketch.plane.frame.basis.z * float(height) if vector is None else Vec3(vector)
        operation = OperationDocument(
            name=f"Extrude {len(self.operations) + 1}",
            kind="extrude",
            inputs=inputs,
            params={**extrude_default_params(tuple(extrusion_vector)), "source_sketch_id": sketch.id},
        )
        self.operations.append(operation)
        return operation

    def add_wall_operation_for_sketch(
        self,
        sketch_id: str,
        height: float = 3.0,
        thickness: float = 0.2,
        alignment: str = "center",
    ) -> OperationDocument | None:
        sketch = self.find_sketch(sketch_id)
        if sketch is None:
            log.error(f"[ProceduralMeshDocument] cannot create wall operation: sketch not found '{sketch_id}'")
            return None
        inputs: list[str] = []
        for path in sketch.paths:
            if len(path.points) >= 2:
                inputs.append(path.id)
        for contour in sketch.outer_contours():
            if not sketch.hole_contours_for_outer(contour.id):
                inputs.append(contour.id)
        if not inputs:
            log.error(
                "[ProceduralMeshDocument] cannot create wall operation: "
                f"sketch has no open paths or outer contours without holes sketch='{sketch_id}'"
            )
            return None
        operation = OperationDocument(
            name=f"Wall {len(self.operations) + 1}",
            kind=OPERATION_KIND_WALL,
            inputs=inputs,
            params={
                **wall_default_params(height=height, thickness=thickness, alignment=alignment),
                "source_sketch_id": sketch.id,
            },
        )
        self.operations.append(operation)
        return operation

    def add_primitive_operation(
        self,
        kind: str,
        params: dict | None = None,
    ) -> OperationDocument | None:
        primitive_kind = _validated_primitive_kind(kind)
        if not primitive_kind:
            return None
        operation_params = primitive_default_params(primitive_kind)
        if params:
            operation_params.update(dict(params))
            operation_params["primitive_kind"] = primitive_kind
        label = primitive_label(primitive_kind)
        operation = OperationDocument(
            name=f"{label} {len(self.operations) + 1}",
            kind=PRIMITIVE_OPERATION_KIND,
            inputs=[],
            params=operation_params,
        )
        self.operations.append(operation)
        return operation

    def add_boolean_operation(
        self,
        kind: str,
        input_operation_ids: list[str],
    ) -> OperationDocument | None:
        operation_kind = "subtract" if kind == "substract" else str(kind)
        if operation_kind not in BOOLEAN_OPERATION_KINDS:
            log.error(f"[ProceduralMeshDocument] cannot create boolean operation: invalid kind '{kind}'")
            return None
        if len(input_operation_ids) < 2:
            log.error(
                "[ProceduralMeshDocument] cannot create boolean operation: "
                f"need at least 2 operation inputs, got {len(input_operation_ids)}"
            )
            return None
        existing_ids = {operation.id for operation in self.operations}
        missing = [operation_id for operation_id in input_operation_ids if operation_id not in existing_ids]
        if missing:
            log.error(f"[ProceduralMeshDocument] cannot create boolean operation: missing inputs {missing}")
            return None
        label = boolean_operation_label(operation_kind)
        operation = OperationDocument(
            name=f"{label} {len(self.operations) + 1}",
            kind=operation_kind,
            inputs=input_operation_ids[:],
            params=operation_transform_defaults(),
        )
        self.operations.append(operation)
        return operation

    def to_dict(self) -> dict:
        return {
            "version": self.version,
            "items": [item.to_dict() for item in self.items],
            "operations": [operation.to_dict() for operation in self.operations],
        }

    @classmethod
    def from_dict(cls, data: dict) -> "ProceduralMeshDocument":
        items: list[SketchItemDocument] = []
        for item in data.get("items", []):
            if item.get("kind", "sketch") == "sketch":
                items.append(SketchItemDocument.from_dict(item))
        return cls(
            version=int(data.get("version", 1)),
            items=items,
            operations=[OperationDocument.from_dict(op) for op in data.get("operations", [])],
        )


__all__ = [
    "ContourDocument",
    "BOOLEAN_OPERATION_KINDS",
    "CONTOUR_ROLE_HOLE",
    "CONTOUR_ROLE_OUTER",
    "CONTOUR_ROLES",
    "OperationDocument",
    "OPERATION_KIND_WALL",
    "PRIMITIVE_KINDS",
    "PRIMITIVE_OPERATION_KIND",
    "ProceduralMeshDocument",
    "ProceduralPlane",
    "SketchItemDocument",
    "SketchPathDocument",
]
