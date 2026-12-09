"""Constructive solid geometry helpers built on Manifold."""

from importlib import import_module

from termin.csg.procedural_document import (
    CONTOUR_ROLE_HOLE,
    CONTOUR_ROLE_OUTER,
    CONTOUR_ROLES,
    ContourDocument,
    OperationDocument,
    OPERATION_KIND_WALL,
    PRIMITIVE_KINDS,
    PRIMITIVE_OPERATION_KIND,
    ProceduralMeshDocument,
    ProceduralPlane,
    SketchItemDocument,
    SketchPathDocument,
)
from termin.csg.operation_specs import (
    OPERATION_SPECS_BY_KIND,
    OperationParamSpec,
    OperationSpec,
    PRIMITIVE_SPECS_BY_KIND,
    PrimitiveSpec,
    operation_spec,
    ordered_boolean_operation_specs,
    ordered_primitive_specs,
    primitive_spec,
)

_NATIVE_EXPORTS = (
    "Point2", "Solid", "intersect", "make_box", "make_cone", "make_cylinder", "make_sphere",
    "subtract", "from_mesh3", "to_mesh3", "to_tc_mesh", "unite", "_extrude_pairs", "_extrude_points",
)
_MODULE_EXPORTS = {
    "EvaluatedSolid": "document_eval",
    "evaluate_document": "document_eval",
    "document_to_mesh3": "document_mesh",
    "document_to_tc_mesh": "document_mesh",
    "CsgEditorCommandResult": "editor_controller",
    "CsgEditorController": "editor_controller",
}


def __getattr__(name: str):
    if name in _NATIVE_EXPORTS:
        from termin_nanobind.runtime import preload_sdk_libs

        preload_sdk_libs("nanobind", "termin_csg")
        bindings = vars(import_module("._csg_native", __name__))
        globals().update({key: bindings[key] for key in _NATIVE_EXPORTS})
        return bindings[name]
    module = _MODULE_EXPORTS.get(name)
    if module is None:
        raise AttributeError(f"module {__name__!r} has no attribute {name!r}")
    value = vars(import_module("." + module, __name__))[name]
    globals()[name] = value
    return value


def __dir__():
    return sorted(set(globals()).union(__all__))


def extrude(outer, height, holes=None):
    """Extrude a 2D contour along +Z.

    ``outer`` and ``holes`` may contain either ``Point2`` objects or plain
    ``(x, y)`` pairs. The contours are interpreted in local XY coordinates.
    """
    from termin.csg import Point2, _extrude_pairs, _extrude_points

    def point2(value):
        if type(value) is Point2:
            return value
        x, y = value
        return Point2(float(x), float(y))

    outer_items = list(outer)
    hole_items = [] if holes is None else holes

    use_point_objects = False
    for p in outer_items:
        use_point_objects = type(p) is Point2
        break

    if use_point_objects:
        converted_outer = [point2(p) for p in outer_items]
        converted_holes = [[point2(p) for p in h] for h in hole_items]
        return _extrude_points(converted_outer, float(height), converted_holes)

    converted_outer = [(float(x), float(y)) for x, y in outer_items]
    converted_holes = [[(float(x), float(y)) for x, y in h] for h in hole_items]
    return _extrude_pairs(converted_outer, float(height), converted_holes)


__all__ = [
    "Point2",
    "ContourDocument",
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
    "EvaluatedSolid",
    "CsgEditorCommandResult",
    "CsgEditorController",
    "OPERATION_SPECS_BY_KIND",
    "OperationParamSpec",
    "OperationSpec",
    "PRIMITIVE_SPECS_BY_KIND",
    "PrimitiveSpec",
    "Solid",
    "document_to_mesh3",
    "document_to_tc_mesh",
    "evaluate_document",
    "extrude",
    "from_mesh3",
    "intersect",
    "make_box",
    "make_cone",
    "make_cylinder",
    "make_sphere",
    "subtract",
    "to_mesh3",
    "to_tc_mesh",
    "unite",
    "operation_spec",
    "ordered_boolean_operation_specs",
    "ordered_primitive_specs",
    "primitive_spec",
]
