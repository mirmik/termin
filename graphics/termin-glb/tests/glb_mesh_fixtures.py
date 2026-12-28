"""GLB fixtures for mesh attribute and rendered colour tests."""

import json
from pathlib import Path
import struct

import numpy as np


def write_glb(path: Path, document: dict, binary: bytes, *, ensure_ascii: bool = True) -> Path:
    document["buffers"] = [{"byteLength": len(binary)}]
    json_data = json.dumps(document, separators=(",", ":"), ensure_ascii=ensure_ascii).encode("utf-8")
    json_data += b" " * (-len(json_data) % 4)
    binary_data = binary + b"\0" * (-len(binary) % 4)
    total_size = 12 + 8 + len(json_data) + 8 + len(binary_data)
    path.write_bytes(
        struct.pack("<4sII", b"glTF", 2, total_size)
        + struct.pack("<II", len(json_data), 0x4E4F534A)
        + json_data
        + struct.pack("<II", len(binary_data), 0x004E4942)
        + binary_data
    )
    return path


def write_indexed_triangle_glb(path: Path, component_type: int | None, indices=(0, 1, 2)) -> Path:
    positions = b"".join(
        struct.pack("<4f", *position, 99.0)
        for position in ((1.0, 2.0, 3.0), (4.0, 5.0, 6.0), (7.0, 8.0, 9.0))
    )
    buffer_views = [{"buffer": 0, "byteOffset": 0, "byteLength": len(positions), "byteStride": 16}]
    accessors = [
        {
            "bufferView": 0,
            "componentType": 5126,
            "count": 3,
            "type": "VEC3",
        }
    ]
    primitive = {"attributes": {"POSITION": 0}, "mode": 4}
    binary = positions
    if component_type is not None:
        formats = {5121: "B", 5123: "H", 5125: "I"}
        index_data = struct.pack("<3" + formats[component_type], *indices)
        index_offset = len(binary)
        binary += index_data
        buffer_views.append(
            {"buffer": 0, "byteOffset": index_offset, "byteLength": len(index_data)}
        )
        accessors.append(
            {
                "bufferView": 1,
                "componentType": component_type,
                "count": 3,
                "type": "SCALAR",
            }
        )
        primitive["indices"] = 1
    return write_glb(
        path,
        {
            "asset": {"version": "2.0"},
            "bufferViews": buffer_views,
            "accessors": accessors,
            "meshes": [{"name": "StridedTriangle", "primitives": [primitive]}],
        },
        binary,
    )


def write_sparse_triangle_glb(path: Path) -> Path:
    sparse_indices = struct.pack("<3B", 0, 1, 2)
    sparse_values = struct.pack(
        "<9f", 1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, 9.0
    )
    binary = sparse_indices + b"\0" + sparse_values
    return write_glb(
        path,
        {
            "asset": {"version": "2.0"},
            "bufferViews": [
                {"buffer": 0, "byteOffset": 0, "byteLength": 3},
                {"buffer": 0, "byteOffset": 4, "byteLength": len(sparse_values)},
            ],
            "accessors": [
                {
                    "componentType": 5126,
                    "count": 3,
                    "type": "VEC3",
                    "sparse": {
                        "count": 3,
                        "indices": {"bufferView": 0, "componentType": 5121},
                        "values": {"bufferView": 1},
                    },
                }
            ],
            "meshes": [
                {
                    "name": "SparseTriangle",
                    "primitives": [{"attributes": {"POSITION": 0}, "mode": 4}],
                }
            ],
        },
        binary,
    )


def write_normalized_tangent_glb(
    path: Path, *, include_tangent: bool = True, mirrored_uv: bool = False
) -> Path:
    positions = struct.pack("<9f", 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0, 0.0)
    normals = struct.pack("<9b", 127, 0, -128, 127, 0, -128, 127, 0, -128)
    uv_values = (0, 65535, 65535, 65535, 0, 0) if mirrored_uv else (0, 0, 65535, 0, 0, 65535)
    uvs = struct.pack("<6H", *uv_values)
    tangents = struct.pack("<12b", 127, 0, 0, 127, 127, 0, 0, 127, 127, 0, 0, -128)
    binary = positions + normals + b"\0" * 3 + uvs + tangents
    attributes = {
        "POSITION": 0,
        "NORMAL": 1,
        "TEXCOORD_0": 2,
    }
    if include_tangent:
        attributes["TANGENT"] = 3
    return write_glb(
        path,
        {
            "asset": {"version": "2.0"},
            "bufferViews": [
                {"buffer": 0, "byteOffset": 0, "byteLength": len(positions)},
                {"buffer": 0, "byteOffset": 36, "byteLength": len(normals)},
                {"buffer": 0, "byteOffset": 48, "byteLength": len(uvs)},
                {"buffer": 0, "byteOffset": 60, "byteLength": len(tangents)},
            ],
            "accessors": [
                {"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3"},
                {
                    "bufferView": 1,
                    "componentType": 5120,
                    "normalized": True,
                    "count": 3,
                    "type": "VEC3",
                },
                {
                    "bufferView": 2,
                    "componentType": 5123,
                    "normalized": True,
                    "count": 3,
                    "type": "VEC2",
                },
                {
                    "bufferView": 3,
                    "componentType": 5120,
                    "normalized": True,
                    "count": 3,
                    "type": "VEC4",
                },
            ],
            "meshes": [
                {
                    "name": "NormalizedTangent",
                    "primitives": [
                        {
                            "attributes": attributes,
                            "mode": 4,
                        }
                    ],
                }
            ],
        },
        binary,
    )


def write_morph_glb(path, *, defaults=None, invalid=False):
    # Sparse values are packed even though the base vector stride is 16 bytes.
    binary = (
        struct.pack("<9f", 0, 0, 0, 1, 0, 0, 0, 1, 0)
        + struct.pack("<9f", *([0, 0, 1] * 3))
        + struct.pack("<12f", *([1, 2, 3, 99] * 3))
        + struct.pack("<2B2x", 0, 2)
        + struct.pack("<6f", 4, 5, 6, 7, 8, float("nan") if invalid else 9)
    )
    base = {"POSITION": 0, "NORMAL": 1}
    mesh = {"primitives": [
        {"attributes": base, "targets": [{"POSITION": 2}, {"NORMAL": 2}]},
        {"attributes": base, "targets": [{"NORMAL": 2}, {"POSITION": 2}]},
    ]}
    if defaults is not None:
        mesh["weights"] = defaults
    vec3 = {"componentType": 5126, "count": 3, "type": "VEC3"}
    return write_glb(path, {
        "asset": {"version": "2.0"}, "scene": 0, "scenes": [{"nodes": [0, 1]}],
        "nodes": [{"mesh": 0}, {"mesh": 0, "weights": [0.75, -0.5]}],
        "meshes": [mesh],
        "bufferViews": [
            {"buffer": 0, "byteOffset": 0, "byteLength": 36},
            {"buffer": 0, "byteOffset": 36, "byteLength": 36},
            {"buffer": 0, "byteOffset": 72, "byteLength": 48, "byteStride": 16},
            {"buffer": 0, "byteOffset": 120, "byteLength": 2},
            {"buffer": 0, "byteOffset": 124, "byteLength": 24},
        ],
        "accessors": [
            {**vec3, "bufferView": 0}, {**vec3, "bufferView": 1},
            {**vec3, "bufferView": 2, "sparse": {
                "count": 2, "indices": {"bufferView": 3, "componentType": 5121},
                "values": {"bufferView": 4},
            }},
        ],
    }, binary)


def make_panels(path, *, pixels=None):
    data = bytearray()
    views, accessors = [], []

    def store(rows, indices=False):
        values = np.asarray(rows, dtype="<u2" if indices else "<f4")
        views.append({"buffer": 0, "byteOffset": len(data), "byteLength": values.nbytes})
        data.extend(values.tobytes())
        accessors.append({"bufferView": len(views) - 1, "componentType": 5123 if indices else 5126,
                          "count": len(rows), "type": "SCALAR" if indices else f"VEC{values.shape[1]}"})
        return len(accessors) - 1

    def panel(x, z, material):
        # glTF XY becomes Termin XZ. The right column faces away from the first camera.
        points = [(x + dx, z + dz, 0) for dx, dz in ((-.4, -.4), (.4, -.4), (.4, .4), (-.4, .4))]
        attrs = {"POSITION": store(points), "NORMAL": store([(0, 0, 1 if x < 0 else -1)] * 4)}
        if x > 0:
            attrs["TEXCOORD_0"] = store([(0, 0), (1, 0), (1, 1), (0, 1)])
        indices = [0, 1, 2, 0, 2, 3] if x < 0 else [0, 2, 1, 0, 3, 2]
        return {"attributes": attrs, "indices": store(indices, True), "material": material}

    # SolidPBR overrides on the left, two CookTorrancePBR slots on the right.
    groups = [[panel(-.5, .5, 0)], [panel(-.5, -.5, 1)], [panel(.5, .5, 0), panel(.5, -.5, 2)]]
    pbr = {"metallicFactor": 0., "roughnessFactor": 1.}
    document = {
        "asset": {"version": "2.0"}, "scene": 0, "scenes": [{"nodes": [0, 1, 2]}],
        "nodes": [{"mesh": i, "name": f"Node{i}"} for i in range(len(groups))],
        "meshes": [{"name": f"Mesh{i}", "primitives": group} for i, group in enumerate(groups)],
        "materials": [{"name": "Sheet", "doubleSided": True, "pbrMetallicRoughness": pbr},
                      {"name": "Front", "doubleSided": False, "pbrMetallicRoughness": pbr},
                      {"name": "Default", "pbrMetallicRoughness": pbr}],
        "bufferViews": views, "accessors": accessors,
    }
    if pixels is not None:
        from termin.image import encode_png_rgba8

        image = encode_png_rgba8(pixels)
        document["images"] = [{"name": "Stripe", "mimeType": "image/png", "bufferView": len(views)}]
        views.append({"buffer": 0, "byteOffset": len(data), "byteLength": len(image)})
        data.extend(image)
        document["textures"] = [{"source": 0}]
        document["materials"][2]["pbrMetallicRoughness"] = {
            "baseColorTexture": {"index": 0}, "metallicRoughnessTexture": {"index": 0},
            "metallicFactor": .5, "roughnessFactor": .25,
        }
    write_glb(path, document, data)


def write_directional_triangle_glb(
    path: Path,
    *,
    positions=((0.0, 0.0, 0.0), (1.0, 0.0, 0.0), (0.0, 1.0, 0.0)),
    normals=((0.0, 0.0, 1.0),) * 3,
    uvs=((0.0, 0.0), (1.0, 0.0), (0.0, 1.0)),
    tangents=None,
    indices=(0, 1, 2),
    skinned=False,
    secondary_primitive_uvs=None,
    colors=None,
    color_type=5126,
    normal_map=False,
    image_uri=None,
) -> Path:
    binary = bytearray()
    views = []
    accessors = []
    attributes = {}

    def append_accessor(rows, component_type=5126, format_code="f"):
        components = len(rows[0])
        values = [value for row in rows for value in row]
        payload = struct.pack("<" + str(len(values)) + format_code, *values)
        binary.extend(b"\0" * (-len(binary) % 4))
        views.append({"buffer": 0, "byteOffset": len(binary), "byteLength": len(payload)})
        binary.extend(payload)
        accessors.append(
            {
                "bufferView": len(views) - 1,
                "componentType": component_type,
                "count": len(rows),
                "type": "SCALAR" if components == 1 else f"VEC{components}",
            }
        )
        return len(accessors) - 1

    for semantic, rows in (
        ("POSITION", positions), ("NORMAL", normals),
        ("TEXCOORD_0", uvs), ("TANGENT", tangents),
    ):
        if rows is not None:
            attributes[semantic] = append_accessor(rows)
    if skinned:
        attributes["JOINTS_0"] = append_accessor(((0, 0, 0, 0),) * len(positions), 5123, "H")
        attributes["WEIGHTS_0"] = append_accessor(((1.0, 0.0, 0.0, 0.0),) * len(positions))
    index_accessor = append_accessor(tuple((index,) for index in indices), 5123, "H")
    primitives = [{"attributes": attributes, "indices": index_accessor, "mode": 4}]
    if secondary_primitive_uvs is not None:
        secondary_attributes = {**attributes, "TEXCOORD_0": append_accessor(secondary_primitive_uvs)}
        primitives.append({"attributes": secondary_attributes, "indices": index_accessor, "mode": 4})
    if colors is not None:
        index = append_accessor(colors, color_type, {5126: "f", 5121: "B", 5123: "H"}[color_type])
        accessors[index]["normalized"] = color_type != 5126
        attributes["COLOR_0"] = index
    document = {
        "asset": {"version": "2.0"},
        "bufferViews": views,
        "accessors": accessors,
        "meshes": [{"name": "Directions", "primitives": primitives}],
    }
    if normal_map:
        document["images"] = [{
            "uri": "data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGNoaPj/HwAGggL/s75RMwAAAABJRU5ErkJggg==",
        }]
        document["textures"] = [{"source": 0}]
        document["materials"] = [{"normalTexture": {"index": 0}}]
        for primitive in primitives:
            primitive["material"] = 0
    if skinned:
        document["nodes"] = [{"mesh": 0, "skin": 0}, {"name": "Joint"}]
        document["skins"] = [{"joints": [1]}]
    if image_uri is not None:
        document["images"] = [{"uri": image_uri}]
        document["textures"] = [{"source": 0}]
        document["materials"] = [{"pbrMetallicRoughness": {"baseColorTexture": {"index": 0}}}]
        document["nodes"] = [{"name": "Triangle", "mesh": 0}]
        document["scenes"] = [{"nodes": [0]}]
        document["scene"] = 0
        primitives[0]["material"] = 0
    return write_glb(path, document, bytes(binary))


def write_animated_color_glb(path, *, morphs=False):
    binary = bytearray()
    views = []
    accessors = []

    def store(rows, shape, dtype="<f4"):
        data = np.asarray(rows, dtype=dtype).tobytes()
        binary.extend(b"\0" * (-len(binary) % 4))
        views.append({"buffer": 0, "byteOffset": len(binary), "byteLength": len(data)})
        binary.extend(data)
        accessors.append({"bufferView": len(views) - 1, "count": len(rows),
                          "componentType": 5126 if dtype == "<f4" else 5123, "type": shape})
        return len(accessors) - 1

    common = {
        "NORMAL": store([(0, 0, 1)] * 3, "VEC3"),
        "TEXCOORD_0": store([(0, 0), (1, 0), (0.5, 1)], "VEC2"),
        "JOINTS_0": store([(0, 0, 0, 0)] * 3, "VEC4", "<u2"),
        "WEIGHTS_0": store([(1, 0, 0, 0)] * 3, "VEC4"),
    }
    primitives = []
    # Left and centre share a material. On the right, a second material
    # supplies the expected product as a reference through the same PBR path.
    for index, x in enumerate((-1., 0., 1.)):
        positions = [(x - .4, -.65, 0), (x + .4, -.65, 0), (x, .35, 0)]
        attrs = {**common, "POSITION": store(positions, "VEC3")}
        if index == 0:
            attrs["COLOR_0"] = store([(.8, .25, 0)] * 3, "VEC3")
        primitives.append({"attributes": attrs, "material": int(index == 2), "mode": 4})

    document = {
        "asset": {"version": "2.0"}, "scene": 0, "scenes": [{"nodes": [0]}],
        "nodes": [{"name": "Root", "children": [1, 2]},
                  {"name": "Body", "mesh": 0, "skin": 0}, {"name": "Joint"}],
        "skins": [{"joints": [2], "skeleton": 0}],
        "meshes": [{"name": "Body", "primitives": primitives}],
        "materials": [{"name": name, "doubleSided": True, "pbrMetallicRoughness": {
            "baseColorFactor": color, "metallicFactor": 0.0, "roughnessFactor": 1.0,
        }} for name, color in [("Base", [.25, .8, .6, 1]), ("Product", [.2, .2, 0, 1])]],
        "animations": [{"name": "Move", "samplers": [{
            "input": store([0, 1], "SCALAR"), "output": store([(0, 0, 0), (0, .8, 0)], "VEC3"),
            "interpolation": "LINEAR",
        }], "channels": [{"sampler": 0, "target": {"node": 2, "path": "translation"}}]}],
        "bufferViews": views, "accessors": accessors,
    }
    if morphs:
        # Two instances of one skinned triangle. Only the left instance
        # changes shape. Both follow the same joint vertically.
        triangle = primitives[0]
        triangle["attributes"]["POSITION"] = store([(-1.5, -.6, 0), (-.9, -.6, 0), (-1.2, .4, 0)], "VEC3")
        triangle["targets"] = [{"POSITION": store([(2.4, 0, 0)] * 3, "VEC3")},
                               {"NORMAL": store([(1, 0, -1)] * 3, "VEC3")}]
        document["meshes"][0].update(primitives=[triangle], weights=[.1, 0])
        document["nodes"][0]["children"].append(3)
        document["nodes"].append({"name": "Other", "mesh": 0, "skin": 0, "weights": [.9, 0]})
        move = document["animations"][0]
        document["animations"].append({"name": "Expression", "samplers": [
            move["samplers"][0],
            {"input": move["samplers"][0]["input"], "output": store([.1, 0, .4, .8], "SCALAR")},
        ], "channels": [move["channels"][0], {"sampler": 1, "target": {"node": 1, "path": "weights"}}]})
    return write_glb(path, document, binary)
