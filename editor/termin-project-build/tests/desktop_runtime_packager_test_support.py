import json
import struct
from pathlib import Path

import pytest


full_runtime_package_exporter = pytest.mark.full(
    reason="runtime package export/build scenarios spawn shader compiler subprocesses"
)


def write_json(path: Path, data: dict) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(data, indent=2), encoding="utf-8")


def write_rig(project: Path, skeleton_uuid: str = "rig") -> None:
    binary = struct.pack("<8f", 0, 1, 0, 2, 0, 4, 2, 0)
    document = {
        "asset": {"version": "2.0"}, "scene": 0, "scenes": [{"nodes": [0]}],
        "nodes": [{"name": "Joint", "translation": [0, 2, 0]}],
        "buffers": [{"byteLength": len(binary)}],
        "bufferViews": [
            {"buffer": 0, "byteOffset": 0, "byteLength": 8},
            {"buffer": 0, "byteOffset": 8, "byteLength": 24},
        ],
        "accessors": [
            {"bufferView": 0, "componentType": 5126, "count": 2, "type": "SCALAR"},
            {"bufferView": 1, "componentType": 5126, "count": 2, "type": "VEC3"},
        ],
        "skins": [{"name": "Rig", "joints": [0]}],
        "animations": [{
            "name": name, "samplers": [{"input": 0, "output": 1}],
            "channels": [{"sampler": 0, "target": {"node": 0, "path": "translation"}}],
        } for name in ("Unused", "Walk")],
    }
    header = json.dumps(document).encode()
    header += b" " * (-len(header) % 4)
    (project / "Actor.glb").write_bytes(
        struct.pack("<4sIIII", b"glTF", 2, 28 + len(header) + len(binary), len(header), 0x4E4F534A)
        + header + struct.pack("<II", len(binary), 0x004E4942) + binary
    )
    (project / "Actor.glb.meta").write_text(json.dumps({
        "uuid": "model", "convert_to_z_up": True,
        "resources": {"animations": {"Walk": "walk", "Unused": "unused"}, "skeletons": {"skeleton": skeleton_uuid}},
    }))


def write_target_marking_shader_compiler(tmp_path: Path) -> Path:
    compiler = tmp_path / "fake_target_termin_shaderc.py"
    calls_path = tmp_path / "target_shaderc_calls.jsonl"
    compiler.write_text(
        "#!/usr/bin/env python3\n"
        "import json, pathlib, sys\n"
        f"calls = pathlib.Path({str(calls_path)!r})\n"
        "out = pathlib.Path(sys.argv[sys.argv.index('--output') + 1])\n"
        "target = sys.argv[sys.argv.index('--target') + 1]\n"
        "out.parent.mkdir(parents=True, exist_ok=True)\n"
        "out.write_bytes(('ARTIFACT-' + target).encode('ascii'))\n"
        "pathlib.Path(str(out) + '.layout.json').write_text(json.dumps({'version': 1, 'resources': []}), encoding='utf-8')\n"
        "with calls.open('a', encoding='utf-8') as f:\n"
        "    f.write(json.dumps(sys.argv[1:]) + '\\n')\n",
        encoding="utf-8",
    )
    compiler.chmod(0o755)
    return compiler


def write_fake_distribution(
    site_packages: Path,
    distribution: str,
    files: dict[str, str],
    requires: list[str] | None = None,
    version: str = "1.0",
) -> None:
    normalized = distribution.replace("-", "_")
    dist_info = site_packages / f"{normalized}-{version}.dist-info"
    dist_info.mkdir(parents=True)
    metadata_lines = [
        "Metadata-Version: 2.1",
        f"Name: {distribution}",
        f"Version: {version}",
    ]
    for requirement in requires or []:
        metadata_lines.append(f"Requires-Dist: {requirement}")
    (dist_info / "METADATA").write_text("\n".join(metadata_lines) + "\n", encoding="utf-8")

    record_paths: list[str] = []
    for rel_path, text in files.items():
        path = site_packages / rel_path
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")
        record_paths.append(rel_path)
    record_paths.append(f"{dist_info.name}/METADATA")
    record_paths.append(f"{dist_info.name}/RECORD")
    (dist_info / "RECORD").write_text(
        "".join(f"{path},,\n" for path in record_paths),
        encoding="utf-8",
    )


def write_fake_player_runtime_distributions(site_packages: Path) -> None:
    distributions: dict[str, tuple[dict[str, str], list[str]]] = {
        "termin-player": ({"termin/player/__init__.py": "VALUE = 'player seed'\n"}, ["termin-mcp"]),
        "termin-mcp": ({"termin/mcp/__init__.py": "VALUE = 'mcp seed'\n"}, []),
        "termin-nanobind": ({"termin_nanobind/__init__.py": "VALUE = 'nanobind seed'\n"}, []),
        "termin-base": ({"termin/base/__init__.py": "VALUE = 'runtime seed'\n"}, []),
        "termin-assets": ({"termin_assets_seed/__init__.py": "VALUE = 'assets seed'\n"}, []),
        "termin-default-assets": ({"termin/default_assets/__init__.py": "VALUE = 'default assets seed'\n"}, []),
        "termin-stdlib": (
            {
                "termin/stdlib/__init__.py": "VALUE = 'stdlib seed'\n",
                "termin/stdlib/resources/materials/BlinnPhong.material": "{}\n",
            },
            [],
        ),
        "termin-prefab": ({"termin/prefab_seed/__init__.py": "VALUE = 'prefab seed'\n"}, []),
        "termin-glb": ({"termin/glb/__init__.py": "VALUE = 'glb seed'\n"}, ["termin-skeleton", "termin-animation"]),
        "termin-tween": ({"termin/tween/__init__.py": "VALUE = 'tween seed'\n"}, []),
        "termin-components-tween": ({"termin/tween_components/__init__.py": "VALUE = 'tween components seed'\n"}, []),
        "termin-components-kinematic": (
            {
                "termin/kinematic/__init__.py": "VALUE = 'kinematic seed'\n",
                "termin/kinematic/kinematic_components.py": "VALUE = 'kinematic components seed'\n",
                "termin_kinematic_component_specs/__init__.py": "COMPONENT_SPECS = ()\n",
            },
            ["termin-scene", "termin-inspect", "termin-robotics"],
        ),
        "termin-audio": ({"termin/audio/__init__.py": "VALUE = 'audio seed'\n"}, []),
        "termin-voxels": ({"termin/voxels/__init__.py": "VALUE = 'voxels seed'\n"}, []),
        "termin-components-voxels": ({"termin/voxel_components/__init__.py": "VALUE = 'voxel components seed'\n"}, []),
        "termin-components-physics": ({"termin/physics_components/__init__.py": "VALUE = 'physics components seed'\n"}, []),
        "termin-components-ui": (
            {"termin/ui_components/__init__.py": "VALUE = 'ui components seed'\n"},
            ["termin-gui-native"],
        ),
        "termin-gui-native": (
            {"termin/gui_native/__init__.py": "VALUE = 'native ui dependency'\n"},
            [],
        ),
        "termin-materials": ({"termin/materials/__init__.py": "VALUE = 'materials seed'\n"}, []),
        "termin-shader-runtime": (
            {
                "termin/shader_tools.py": "VALUE = 'shader tools seed'\n",
                "termin/shader_runtime.py": "VALUE = 'shader runtime seed'\n",
            },
            [],
        ),
        "termin-render-passes": ({"termin/render_passes/__init__.py": "VALUE = 'render passes seed'\n"}, []),
        "termin-modules": ({"termin_modules/__init__.py": "VALUE = 'modules seed'\n"}, []),
        "termin-project": ({"termin/project/__init__.py": "VALUE = 'project seed'\n"}, []),
        "termin-project-modules": (
            {"termin/project_modules/__init__.py": "VALUE = 'project modules seed'\n"},
            ["termin-engine", "termin-project", "termin-modules"],
        ),
        "termin-scene": ({"termin/scene/__init__.py": "VALUE = 'scene seed'\n"}, []),
        "termin-display": (
            {
                "termin/display/__init__.py": "VALUE = 'display seed'\n",
                "termin/viewport/__init__.py": "VALUE = 'viewport seed'\n",
            },
            ["termin-image", "optional-extra; extra == 'debug'"],
        ),
        "termin-engine": ({"termin/engine/__init__.py": "VALUE = 'engine seed'\n"}, []),
        "termin-render": ({"termin/render/__init__.py": "VALUE = 'render seed'\n"}, []),
        "termin-components-render": ({"termin/render_components/__init__.py": "VALUE = 'render components seed'\n"}, []),
        "termin-input": ({"termin/input/__init__.py": "VALUE = 'input seed'\n"}, []),
        "termin-inspect": ({"termin/inspect/__init__.py": "VALUE = 'inspect seed'\n"}, []),
        "termin-collision": ({"termin/collision/__init__.py": "VALUE = 'collision seed'\n"}, []),
        "termin-physics": ({"termin/physics/__init__.py": "VALUE = 'physics seed'\n"}, []),
        "termin-robotics": ({"termin/robotics/__init__.py": "VALUE = 'robotics seed'\n"}, []),
        "termin-physics-fem": ({"termin/physics_fem/__init__.py": "VALUE = 'physics fem seed'\n"}, ["termin-qopt"]),
        "termin-navmesh": ({"termin/navmesh/__init__.py": "VALUE = 'navmesh seed'\n"}, []),
        "termin-lighting": ({"termin/lighting/__init__.py": "VALUE = 'lighting seed'\n"}, []),
        "termin-mesh": ({"termin/mesh/__init__.py": "VALUE = 'mesh seed'\n"}, []),
        "termin-graphics-core": (
            {"termin/graphics/__init__.py": "VALUE = 'graphics seed'\n"},
            [],
        ),
        "numpy": ({"numpy/__init__.py": "VALUE = 'numpy seed'\n"}, []),
        "termin-image": ({"termin/image/__init__.py": "VALUE = 'image seed'\n"}, []),
        "scipy": ({"scipy/__init__.py": "VALUE = 'scipy dependency'\n"}, []),
        "termin-qopt": ({"termin/fem/__init__.py": "VALUE = 'qopt fem seed'\n"}, ["scipy"]),
        "termin-skeleton": ({"termin/skeleton/__init__.py": "VALUE = 'skeleton seed'\n"}, []),
        "termin-animation": ({"termin/animation/__init__.py": "VALUE = 'animation seed'\n"}, []),
        "optional-extra": ({"optional_extra/__init__.py": "VALUE = 'optional extra'\n"}, []),
        "termin-build-tools": ({"termin_build/__init__.py": "VALUE = 'build tools'\n"}, ["setuptools"]),
    }
    for distribution, (files, requires) in distributions.items():
        write_fake_distribution(site_packages, distribution, files, requires=requires)
