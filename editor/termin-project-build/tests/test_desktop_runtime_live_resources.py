import json
import struct
from pathlib import Path

import numpy as np

from desktop_runtime_packager_test_support import full_runtime_package_exporter, mesh_scene, read_json, write_project


@full_runtime_package_exporter
def test_export_runtime_package_uses_live_mesh_material_shader(
    tmp_path: Path, export_project,
) -> None:
    import termin.graphics
    from termin.materials import TcMaterial
    from termin.geombase import SrgbColor
    from termin.mesh import TcAttribType, TcDrawMode, TcMesh, TcVertexLayout

    mesh_uuid = "live-mesh-uuid"
    material_uuid = "live-material-uuid"
    program_uuid = "live-shader-program-uuid"
    shader_uuid = termin.graphics.TcShaderProgram.make_phase_uuid(program_uuid, "opaque")

    layout = TcVertexLayout()
    layout.add("position", 3, TcAttribType.FLOAT32, 0)
    layout.add("color", 3, TcAttribType.FLOAT32, 1)
    vertices = np.array(
        [
            0.0, 0.5, 0.0, 1.0, 0.0, 0.0,
            -0.5, -0.5, 0.0, 0.0, 1.0, 0.0,
            0.5, -0.5, 0.0, 0.0, 0.0, 1.0,
        ],
        dtype=np.float32,
    )
    indices = np.array([0, 1, 2], dtype=np.uint32)
    mesh = TcMesh.from_interleaved(
        vertices,
        3,
        indices,
        layout,
        "Live Triangle",
        mesh_uuid,
        TcDrawMode.TRIANGLES,
    )
    assert mesh.is_valid

    material = TcMaterial.create("Live Material", material_uuid)
    phase = material.add_phase_from_sources(
        "#version 450\nlayout(location=0) in vec3 in_position;\nvoid main(){gl_Position=vec4(in_position,1.0);}\n",
        "#version 450\nlayout(location=0) out vec4 out_color;\nvoid main(){out_color=vec4(1.0);}\n",
        "",
        "LiveShader",
        "opaque",
        7,
        shader_uuid=shader_uuid,
        language=termin.graphics.ShaderLanguage.GLSL.value,
    )
    assert phase is not None
    shader = termin.graphics.TcShader.from_uuid(shader_uuid)
    assert shader.is_valid
    shader.set_feature(termin.graphics.ShaderFeature.LIGHTING_UBO)

    # A program retains the exact phase versions available at publication.
    program = termin.graphics.TcShaderProgram.declare(program_uuid, "LiveShaderProgram")
    program.set_payload(
        name="LiveShaderProgram",
        source_path="Assets/Live.shader",
        language="glsl",
        features=1,
        properties=[
            {
                "name": "u_color",
                "property_type": "SrgbColor",
                "label": "Color",
                "default": SrgbColor(1.0, 1.0, 1.0, 1.0),
            },
            {
                "name": "u_roughness",
                "property_type": "Float",
                "label": "Roughness",
                "default": 0.5,
                "range_min": 0.0,
                "range_max": 1.0,
            },
        ],
        phases=[
            {
                "phase_mark": "opaque",
                "priority": 7,
                "state": {
                    "polygon_mode": 0,
                    "cull": True,
                    "depth_test": True,
                    "depth_write": True,
                    "blend": False,
                    "blend_src": 2,
                    "blend_dst": 3,
                    "depth_func": 0,
                },
            }
        ],
    )
    material.set_shader_program_dependency(program_uuid, program.version)
    material.set_uniform_srgb_color("u_color", SrgbColor(0.25, 0.5, 0.75, 1.0))
    material.set_uniform_float("u_roughness", 0.625)

    scene = mesh_scene(
        mesh={"uuid": mesh_uuid, "name": "Live Triangle", "type": "uuid", "kind": "tc_mesh"},
        material={"uuid": material_uuid, "name": "Live Material", "type": "uuid", "kind": "tc_material"},
    )
    result = export_project(write_project(tmp_path, scene))
    assert result.diagnostics == []

    [mesh_file] = (result.package_dir / "meshes").iterdir()
    assert mesh_file.name == f"{mesh_uuid}.tmesh"
    payload = mesh_file.read_bytes()
    magic, size = struct.unpack_from("<4sI", payload)
    assert magic == b"TMS1"
    mesh_data = json.loads(payload[8:8 + size])
    assert "vertices" not in mesh_data and "indices" not in mesh_data
    assert payload[8 + size:] == vertices.astype("<f4").tobytes() + indices.astype("<u4").tobytes()
    material_data = read_json(result.package_dir / "materials" / f"{material_uuid}.tmat.json")
    shaders = result.package_dir / "shaders"
    shader_data = read_json(shaders / f"{shader_uuid}.shader.json")
    program_data = read_json(shaders / f"{program_uuid}.shader-program.json")

    assert mesh_data["vertex_count"] == 3 and mesh_data["index_count"] == 3
    assert mesh_data["submeshes"] == [
        {
            "first_index": 0,
            "index_count": 3,
            "vertex_offset": 0,
            "material_slot": 0,
            "draw_mode": "triangles",
            "name": "Live Triangle",
        }
    ]
    assert mesh_data["layout"] == [
        {"name": "position", "location": 0, "components": 3, "type": "float32"},
        {"name": "color", "location": 1, "components": 3, "type": "float32"},
    ]
    assert material_data["phases"] == [
        {"mark": "opaque", "shader": shader_uuid, "priority": 7},
    ]
    assert material_data["shader_program"] == program_uuid
    assert material_data["uniforms"] == {
        "u_color": [0.25, 0.5, 0.75, 1.0],
        "u_roughness": 0.625,
    }
    assert shader_data["uuid"] == shader_uuid
    assert shader_data["language"] == "glsl"
    assert shader_data["features"] == 1
    assert program_data["schema_version"] == 1
    assert program_data["uuid"] == program_uuid
    assert program_data["phases"][0]["shader"] == shader_uuid
    assert program_data["properties"][1]["range_max"] == 1.0
    assert {path.relative_to(result.package_dir) for path in result.package_dir.rglob("*.shader")} == {
        Path("builtin_shaders/termin-engine-skybox.shader"),
    }
    artifacts = shader_data["artifacts"]
    assert artifacts == {"vulkan": {
        "vertex": f"shaders/vulkan/{shader_uuid}.vert.spv",
        "fragment": f"shaders/vulkan/{shader_uuid}.frag.spv",
    }}
    for stage, path in artifacts["vulkan"].items():
        assert (result.package_dir / path).read_bytes() == f"ARTIFACT-vulkan-{stage}".encode("ascii")
