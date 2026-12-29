"""GLB fixtures for loader, mesh and rendering tests."""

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


class GlbBuffer:
    """Pack test accessors into one buffer, keeping references independent of insertion order."""

    def __init__(self):
        self.data = bytearray()
        self.views = []
        self.accessors = []

    def view(self, payload: bytes) -> int:
        self.data.extend(b"\0" * (-len(self.data) % 4))
        self.views.append({"buffer": 0, "byteOffset": len(self.data), "byteLength": len(payload)})
        self.data.extend(payload)
        return len(self.views) - 1

    def add(self, rows, component_type=5126, *, normalized=False) -> int:
        dtype = {5120: "i1", 5121: "u1", 5123: "<u2", 5125: "<u4", 5126: "<f4"}[component_type]
        values = np.asarray(rows, dtype=dtype)
        width = 1 if values.ndim == 1 else values.shape[1]
        accessor = {
            "bufferView": self.view(values.tobytes()), "componentType": component_type,
            "count": len(values), "type": {1: "SCALAR", 16: "MAT4"}.get(width, f"VEC{width}"),
        }
        if normalized:
            accessor["normalized"] = True
        self.accessors.append(accessor)
        return len(self.accessors) - 1

    def add_strided_vec3(self, rows) -> int:
        # A packed reader will consume the padding as a coordinate.
        index = self.add([(*row, 99) for row in rows])
        accessor = self.accessors[index]
        accessor["type"] = "VEC3"
        self.views[accessor["bufferView"]]["byteStride"] = 16
        return index

    def write(self, path: Path, document: dict, *, ensure_ascii=True) -> Path:
        doc = {"asset": {"version": "2.0"}, **document, "bufferViews": self.views}
        if self.accessors:
            doc["accessors"] = self.accessors
        return write_glb(path, doc, self.data, ensure_ascii=ensure_ascii)


def write_gltf(tmp_path, buffer: GlbBuffer | None = None, **document):
    document["asset"] = {"version": "2.0"}
    if buffer is not None:
        (tmp_path / "model.bin").write_bytes(buffer.data)
        document["buffers"] = [{"uri": "model.bin", "byteLength": len(buffer.data)}]
        document["bufferViews"] = buffer.views
        if buffer.accessors:
            document["accessors"] = buffer.accessors
    path = tmp_path / "model.gltf"
    path.write_text(json.dumps(document), encoding="utf-8")
    return path


def write_indexed_triangle_glb(path: Path, component_type: int | None, indices=(0, 1, 2)) -> Path:
    buf = GlbBuffer()
    positions = buf.add_strided_vec3([(1, 2, 3), (4, 5, 6), (7, 8, 9)])
    primitive = {"attributes": {"POSITION": positions}}
    if component_type is not None:
        primitive["indices"] = buf.add(indices, component_type)
    return buf.write(path, {"meshes": [{"name": "StridedTriangle", "primitives": [primitive]}]})


def write_sparse_triangle_glb(path: Path) -> Path:
    buf = GlbBuffer()
    buf.accessors.append({
        "componentType": 5126, "count": 3, "type": "VEC3",
        "sparse": {
            "count": 3,
            "indices": {"bufferView": buf.view(bytes([0, 1, 2])), "componentType": 5121},
            "values": {"bufferView": buf.view(struct.pack("<9f", 1, 2, 3, 4, 5, 6, 7, 8, 9))},
        },
    })
    primitive = {"attributes": {"POSITION": 0}}
    return buf.write(path, {"meshes": [{"name": "SparseTriangle", "primitives": [primitive]}]})


def write_normalized_tangent_glb(
    path: Path, *, include_tangent: bool = True, mirrored_uv: bool = False
) -> Path:
    buf = GlbBuffer()
    uvs = [(0, 65535), (65535, 65535), (0, 0)] if mirrored_uv else [(0, 0), (65535, 0), (0, 65535)]
    attributes = {
        "POSITION": buf.add([(0, 0, 0), (1, 0, 0), (0, 1, 0)]),
        "NORMAL": buf.add([(127, 0, -128)] * 3, 5120, normalized=True),
        "TEXCOORD_0": buf.add(uvs, 5123, normalized=True),
    }
    if include_tangent:
        attributes["TANGENT"] = buf.add([(127, 0, 0, 127)] * 2 + [(127, 0, 0, -128)], 5120, normalized=True)
    return buf.write(path, {"meshes": [{"name": "NormalizedTangent", "primitives": [{"attributes": attributes}]}]})


def write_morph_glb(path, *, defaults=None, invalid=False):
    buf = GlbBuffer()
    base = {
        "POSITION": buf.add([(0, 0, 0), (1, 0, 0), (0, 1, 0)]),
        "NORMAL": buf.add([(0, 0, 1)] * 3),
    }
    # Sparse values are packed even though the base vector stride is 16 bytes.
    delta = buf.add_strided_vec3([(1, 2, 3)] * 3)
    values = struct.pack("<6f", 4, 5, 6, 7, 8, float("nan") if invalid else 9)
    buf.accessors[delta]["sparse"] = {
        "count": 2,
        "indices": {"bufferView": buf.view(bytes([0, 2])), "componentType": 5121},
        "values": {"bufferView": buf.view(values)},
    }
    mesh = {"primitives": [
        {"attributes": base, "targets": [{"POSITION": delta}, {"NORMAL": delta}]},
        {"attributes": base, "targets": [{"NORMAL": delta}, {"POSITION": delta}]},
    ]}
    if defaults is not None:
        mesh["weights"] = defaults
    return buf.write(path, {
        "scene": 0, "scenes": [{"nodes": [0, 1]}],
        "nodes": [{"mesh": 0}, {"mesh": 0, "weights": [0.75, -0.5]}],
        "meshes": [mesh],
    })


def make_panels(path, *, pixels=None):
    buf = GlbBuffer()

    def panel(x, z, material):
        # glTF XY becomes Termin XZ. The right column faces away from the first camera.
        points = [(x + dx, z + dz, 0) for dx, dz in ((-.4, -.4), (.4, -.4), (.4, .4), (-.4, .4))]
        attrs = {"POSITION": buf.add(points), "NORMAL": buf.add([(0, 0, 1 if x < 0 else -1)] * 4)}
        if x > 0:
            attrs["TEXCOORD_0"] = buf.add([(0, 0), (1, 0), (1, 1), (0, 1)])
        indices = [0, 1, 2, 0, 2, 3] if x < 0 else [0, 2, 1, 0, 3, 2]
        return {"attributes": attrs, "indices": buf.add(indices, 5123), "material": material}

    # SolidPBR overrides on the left, two CookTorrancePBR slots on the right.
    groups = [[panel(-.5, .5, 0)], [panel(-.5, -.5, 1)], [panel(.5, .5, 0), panel(.5, -.5, 2)]]
    pbr = {"metallicFactor": 0., "roughnessFactor": 1.}
    document = {
        "scene": 0, "scenes": [{"nodes": [0, 1, 2]}],
        "nodes": [{"mesh": i, "name": f"Node{i}"} for i in range(len(groups))],
        "meshes": [{"name": f"Mesh{i}", "primitives": group} for i, group in enumerate(groups)],
        "materials": [{"name": "Sheet", "doubleSided": True, "pbrMetallicRoughness": pbr},
                      {"name": "Front", "doubleSided": False, "pbrMetallicRoughness": pbr},
                      {"name": "Default", "pbrMetallicRoughness": pbr}],
    }
    if pixels is not None:
        from termin.image import encode_png_rgba8

        view = buf.view(encode_png_rgba8(pixels))
        document["images"] = [{"name": "Stripe", "mimeType": "image/png", "bufferView": view}]
        document["textures"] = [{"source": 0}]
        document["materials"][2]["pbrMetallicRoughness"] = {
            "baseColorTexture": {"index": 0}, "metallicRoughnessTexture": {"index": 0},
            "metallicFactor": .5, "roughnessFactor": .25,
        }
    buf.write(path, document)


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
    buf = GlbBuffer()
    rows = {"POSITION": positions, "NORMAL": normals, "TEXCOORD_0": uvs, "TANGENT": tangents}
    attributes = {key: buf.add(values) for key, values in rows.items() if values is not None}
    if skinned:
        attributes["JOINTS_0"] = buf.add(((0, 0, 0, 0),) * len(positions), 5123)
        attributes["WEIGHTS_0"] = buf.add(((1.0, 0.0, 0.0, 0.0),) * len(positions))
    index_accessor = buf.add(indices, 5123)
    primitives = [{"attributes": attributes, "indices": index_accessor, "mode": 4}]
    if secondary_primitive_uvs is not None:
        secondary_attributes = {**attributes, "TEXCOORD_0": buf.add(secondary_primitive_uvs)}
        primitives.append({"attributes": secondary_attributes, "indices": index_accessor, "mode": 4})
    if colors is not None:
        attributes["COLOR_0"] = buf.add(colors, color_type, normalized=color_type != 5126)
    document = {"meshes": [{"name": "Directions", "primitives": primitives}]}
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
    return buf.write(path, document)


def write_animated_color_glb(path, *, morphs=False):
    buf = GlbBuffer()
    common = {
        "NORMAL": buf.add([(0, 0, 1)] * 3),
        "TEXCOORD_0": buf.add([(0, 0), (1, 0), (0.5, 1)]),
        "JOINTS_0": buf.add([(0, 0, 0, 0)] * 3, 5123),
        "WEIGHTS_0": buf.add([(1, 0, 0, 0)] * 3),
    }
    if morphs:
        triangles = [[(-1.5, -.6, 0), (-.9, -.6, 0), (-1.2, .4, 0)]]
    else:
        # Left and centre share a material. The right material supplies
        # the expected product as a reference through the same PBR path.
        triangles = [[(x - .4, -.65, 0), (x + .4, -.65, 0), (x, .35, 0)] for x in (-1., 0., 1.)]
    primitives = []
    for index, positions in enumerate(triangles):
        attrs = {**common, "POSITION": buf.add(positions)}
        if index == 0:
            attrs["COLOR_0"] = buf.add([(.8, .25, 0)] * 3)
        primitives.append({"attributes": attrs, "material": int(index == 2)})

    document = {
        "scene": 0, "scenes": [{"nodes": [0]}],
        "nodes": [{"name": "Root", "children": [1, 2]},
                  {"name": "Body", "mesh": 0, "skin": 0}, {"name": "Joint"}],
        "skins": [{"joints": [2], "skeleton": 0}],
        "meshes": [{"name": "Body", "primitives": primitives}],
        "materials": [{"name": name, "doubleSided": True, "pbrMetallicRoughness": {
            "baseColorFactor": color, "metallicFactor": 0.0, "roughnessFactor": 1.0,
        }} for name, color in [("Base", [.25, .8, .6, 1]), ("Product", [.2, .2, 0, 1])]],
        "animations": [{"name": "Move", "samplers": [{
            "input": buf.add([0, 1]), "output": buf.add([(0, 0, 0), (0, .8, 0)]),
            "interpolation": "LINEAR",
        }], "channels": [{"sampler": 0, "target": {"node": 2, "path": "translation"}}]}],
    }
    if morphs:
        # Two instances of one skinned triangle. Only the left instance
        # changes shape. Both follow the same joint vertically.
        triangle = primitives[0]
        triangle["targets"] = [{"POSITION": buf.add([(2.4, 0, 0)] * 3)},
                               {"NORMAL": buf.add([(1, 0, -1)] * 3)}]
        document["meshes"][0]["weights"] = [.1, 0]
        document["nodes"][0]["children"].append(3)
        document["nodes"].append({"name": "Other", "mesh": 0, "skin": 0, "weights": [.9, 0]})
        move = document["animations"][0]
        document["animations"].append({"name": "Expression", "samplers": [
            move["samplers"][0],
            {"input": move["samplers"][0]["input"], "output": buf.add([.1, 0, .4, .8])},
        ], "channels": [move["channels"][0], {"sampler": 1, "target": {"node": 1, "path": "weights"}}]})
    return buf.write(path, document)
