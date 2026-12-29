import json
import struct
from pathlib import Path

import pytest

from termin.project_build.runtime_package.models import RuntimePackageExportDiagnostic as Diagnostic
from termin.project_build.runtime_package_resource_validator import (
    SceneComponentFactoryPolicy,
    _decode_pipeline_template,
)
from termin.project_build.runtime_package_validator import validate_runtime_package

from desktop_runtime_packager_test_support import write_json


SCENE_IDENTITY = "Scenes/Main.scene"
SCENE_PATH = "scenes/Scenes/Main.scene.json"
MESH = {"type": "mesh", "uuid": "mesh-uuid", "path": "meshes/mesh-uuid.tmesh"}
UI_DOCUMENT = {"type": "ui_document", "uuid": "native-hud", "path": "ui/native-hud.ui-document.json"}
SHADER = {"type": "shader", "uuid": "shader-uuid", "path": "shaders/shader-uuid.shader.json"}
SHADER_PROGRAM = {
    "type": "shader_program",
    "uuid": "program-uuid",
    "path": "shaders/program-uuid.shader-program.json",
}
MATERIAL = {"type": "material", "uuid": "material-uuid", "path": "materials/material-uuid.tmat.json"}
TEXTURE = {"type": "texture", "uuid": "texture-uuid", "path": "textures/texture-uuid.texture.json"}
PIPELINE = {"type": "pipeline", "uuid": "pipeline-uuid", "path": "pipelines/pipeline-uuid.pipeline-template"}


def _write_package(tmp_path: Path, *, scene: dict | None = None, **manifest_fields) -> Path:
    root = tmp_path / "package"
    write_json(root / SCENE_PATH, {"uuid": "scene", **(scene or {})})
    write_json(root / "manifest.json", {
        "version": 4,
        "entry_scene": SCENE_IDENTITY,
        "world_controller": None,
        "entity_classification": {"layer_names": [""] * 64, "flag_names": [""] * 64},
        "scenes": [{"identity": SCENE_IDENTITY, "path": SCENE_PATH}],
        "resources": [],
        **manifest_fields,
    })
    return root


def _missing_file(path: str) -> Diagnostic:
    return Diagnostic("error", path, f"Runtime package path does not exist: {path}")


@pytest.mark.parametrize(("value", "path", "message"), [
    (False, "world_controller", "must be null or an object"),
    ({}, "world_controller", "requires exactly module and type"),
    ({"module": "game", "type": "Director", "extra": True}, "world_controller", "unexpected extra"),
    ({"module": " game ", "type": "Director"}, "world_controller.module", "must be a non-empty trimmed string"),
    ({"module": "game", "type": ""}, "world_controller.type", "must be a non-empty trimmed string"),
])
def test_validate_runtime_package_rejects_invalid_world_controller(
    tmp_path: Path, value: object, path: str, message: str,
) -> None:
    root = _write_package(tmp_path, world_controller=value)
    [error] = validate_runtime_package(root)
    assert error.level == "error" and error.path == path and message in error.message


def test_validate_runtime_package_requires_explicit_world_controller_and_v4(tmp_path: Path) -> None:
    root = _write_package(tmp_path, version=2)
    manifest_path = root / "manifest.json"
    manifest = json.loads(manifest_path.read_bytes())
    del manifest["world_controller"]
    write_json(manifest_path, manifest)

    errors = {item.path: item.message for item in validate_runtime_package(root) if item.level == "error"}
    assert "supported version is 4" in errors["manifest.json"]
    assert "explicitly define" in errors["world_controller"]


def test_validate_runtime_package_accepts_bundled_android_smoke_assets() -> None:
    package_dir = Path(__file__).parents[3] / "platform" / "termin-android" / "assets"
    assert validate_runtime_package(package_dir) == []


def test_validate_runtime_package_rejects_path_escape(tmp_path: Path) -> None:
    root = _write_package(tmp_path, scenes=[{"identity": SCENE_IDENTITY, "path": "../scene.json"}])
    assert validate_runtime_package(root) == [
        Diagnostic("error", "scenes[0].path", "Runtime package path escapes package root: ../scene.json")
    ]


def test_validate_runtime_package_rejects_missing_entry_and_duplicate_scene_identity(tmp_path: Path) -> None:
    menu = "scenes/Scenes/Menu.scene.json"
    root = _write_package(tmp_path, entry_scene="Scenes/Missing.scene", scenes=[
        {"identity": SCENE_IDENTITY, "path": SCENE_PATH},
        {"identity": SCENE_IDENTITY, "path": menu},
    ])
    write_json(root / menu, {"uuid": "menu"})
    assert validate_runtime_package(root) == [
        Diagnostic("error", "scenes[1].identity", f"Duplicate runtime scene identity '{SCENE_IDENTITY}'"),
        Diagnostic(
            "error", "entry_scene", "Runtime package entry scene 'Scenes/Missing.scene' is absent from the scene table",
        ),
    ]


@pytest.mark.parametrize("identity", ["../Main.scene", "Scenes\\Main.scene", "C:/Scenes/Main.scene"])
def test_validate_runtime_package_rejects_non_portable_scene_identity(tmp_path: Path, identity: str) -> None:
    root = _write_package(tmp_path, entry_scene=identity, scenes=[{"identity": identity, "path": SCENE_PATH}])
    assert Diagnostic(
        "error", "scenes[0].identity",
        f"Runtime package scene identity must be a normalized project-relative .scene path: {identity}",
    ) in validate_runtime_package(root)


def test_validate_runtime_package_rejects_duplicate_resource_uuid(tmp_path: Path) -> None:
    # UUIDs must be unique across resource types even when both files are valid.
    material = {**MATERIAL, "uuid": SHADER["uuid"]}
    root = _write_package(tmp_path, resources=[SHADER, material])
    write_json(root / SHADER["path"], _write_shader_files(root))
    _write_material(root, uuid=material["uuid"])
    assert validate_runtime_package(root) == [
        Diagnostic(
            "error", "resources[1]",
            "Duplicate runtime package resource uuid 'shader-uuid' also declared at resources[0]",
        )
    ]


def test_validate_runtime_mesh_checks_version_uuid_layout_and_exact_size(tmp_path: Path) -> None:
    from termin.project_build.runtime_package.mesh_binary import write_mesh
    from termin.project_build.runtime_package.meshes import fallback_mesh_spec

    root = _write_package(tmp_path, resources=[MESH])
    path = root / MESH["path"]
    assert validate_runtime_package(root) == [_missing_file(MESH["path"])]
    path.parent.mkdir()
    write_mesh(path, fallback_mesh_spec(MESH["uuid"], "Triangle"))
    assert validate_runtime_package(root) == []
    data = path.read_bytes()
    magic, length = struct.unpack_from("<4sI", data)
    header = json.loads(data[8:8 + length])

    def with_header(**fields) -> bytes:
        metadata = json.dumps({**header, **fields}).encode()
        return struct.pack("<4sI", magic, len(metadata)) + metadata + data[8 + length:]

    for broken, reason in (
        (data[:5], "truncated mesh header"),
        (b"TMS2" + data[4:], "version"),
        (data[:4] + struct.pack("<I", 0xFFFFFFFF) + data[8:], "truncated mesh metadata"),
        (with_header(uuid="else-uuid"), "UUID"),
        (with_header(stride=header["stride"] + 4), "stride"),
        (with_header(submeshes=[{**header["submeshes"][0], "index_count": header["index_count"] + 1}]), "submesh"),
        (data[:-1], "payload size"),
        (data + b"!", "payload size"),
    ):
        path.write_bytes(broken)
        [error] = validate_runtime_package(root)
        assert error.level == "error" and error.path == MESH["path"] and reason in error.message


def _ui_package(tmp_path: Path, dependencies: list[str], widget: dict) -> Path:
    root = _write_package(tmp_path, resources=[UI_DOCUMENT])
    write_json(root / UI_DOCUMENT["path"], {
        "ui_document_asset": 1,
        "uuid": UI_DOCUMENT["uuid"],
        "name": "Native HUD",
        "source_identity": "UI/native-hud.uiscript",
        "revision": 1,
        "type_dependencies": dependencies,
        "recipe": {"uiscript": 2, "root": widget},
    })
    return root


def test_validate_runtime_package_accepts_native_ui_factory_contract(tmp_path: Path) -> None:
    panel = {"type": "termin.gui.Panel", "row": 0, "column": 0, "children": []}
    grid = {
        "type": "termin.gui.GridLayout",
        "columns": [{"policy": "stretch"}],
        "rows": [{"policy": "stretch"}],
        "children": [panel],
    }
    scroll = {"type": "termin.gui.ScrollArea", "name": "root", "children": [grid]}
    root = _ui_package(tmp_path, ["termin.gui.ScrollArea", "termin.gui.GridLayout", "termin.gui.Panel"], scroll)
    assert validate_runtime_package(root) == []


@pytest.mark.parametrize(("type_name", "message"), [
    ("termin.gui.MissingWidget", "factory is not registered"),
    ("project.PythonWidget", "requires a C++ widget factory"),
])
def test_packaged_ui_rejects_unavailable_native_factory(
    tmp_path: Path, monkeypatch, type_name: str, message: str,
) -> None:
    if type_name == "project.PythonWidget":
        import termin.gui_native

        def python_factory(name: str):
            assert name == type_name
            return {"registered": True, "language": "python", "uiscript": True}

        monkeypatch.setattr(termin.gui_native, "widget_type_info", python_factory)

    root = _ui_package(tmp_path, [type_name], {"type": type_name, "name": "root", "children": []})
    [error] = validate_runtime_package(root)
    assert error.path == f"{UI_DOCUMENT['path']}:type_dependencies[{type_name}]"
    assert error.level == "error" and message in error.message and type_name in error.message


def _write_component_package(tmp_path: Path, component_type: str, **data) -> Path:
    component = {"type": component_type, "data": data}
    entity = {"uuid": "entity", "components": [component], "children": []}
    return _write_package(tmp_path, scene={"entities": [entity]})


def test_validate_runtime_package_rejects_missing_component_factory(tmp_path: Path) -> None:
    root = _write_component_package(tmp_path, "MissingPackagedComponent")
    [error] = validate_runtime_package(root)
    assert error.level == "error" and "factory is not registered" in error.message
    assert "MissingPackagedComponent" in error.message


def test_validate_runtime_package_applies_python_factory_owner_policy(
    tmp_path: Path,
) -> None:
    from termin.bootstrap import bootstrap_player
    from termin.scene import ComponentRegistry, PythonComponent, publish_python_component
    from termin.scene.python_component import unregister_python_component_owner

    bootstrap_player()
    owner = "packaged-gameplay"

    class PackagedPythonProbe(PythonComponent):
        pass

    package_dir = _write_component_package(tmp_path, "PackagedPythonProbe")
    registry = ComponentRegistry.instance()
    publish_python_component(PackagedPythonProbe, owner=owner)

    def validate_with_owner(allowed_owner: str) -> list[Diagnostic]:
        policy = SceneComponentFactoryPolicy(
            allowed_kinds=frozenset({"cxx", "python"}),
            allowed_python_owners=frozenset({allowed_owner}),
        )
        return validate_runtime_package(package_dir, component_factory_policy=policy)

    try:
        [native_only] = validate_runtime_package(package_dir)
        assert native_only.level == "error" and "does not support python component factory" in native_only.message
        [wrong_owner] = validate_with_owner("another-module")
        assert wrong_owner.level == "error" and "owned by unpackaged module" in wrong_owner.message
        assert owner in wrong_owner.message
        assert validate_with_owner(owner) == []
    finally:
        registry.unregister_python("PackagedPythonProbe")
        unregister_python_component_owner(owner)


def _write_shader_files(
    root: Path, shader_uuid: str = SHADER["uuid"], backends: tuple[str, ...] = ("vulkan", "opengl"),
) -> dict:
    suffixes = {"vulkan": "spv", "opengl": "glsl", "webgpu": "wgsl"}
    spec = {"uuid": shader_uuid, "language": "slang", "artifacts": {target: {} for target in backends}}
    (root / "shaders/vulkan").mkdir(parents=True, exist_ok=True)
    for stage, short in (("fragment", "frag"), ("vertex", "vert")):
        source = f"shaders/vulkan/{shader_uuid}.{short}.slang"
        (root / source).write_text("void main() {}", encoding="utf-8")
        spec[f"{stage}_source_path"] = source
        for target in backends:
            path = f"shaders/{target}/{shader_uuid}.{short}.{suffixes[target]}"
            (root / path).parent.mkdir(exist_ok=True)
            (root / path).write_bytes(stage.encode())
            spec["artifacts"][target][stage] = path
    return spec


@pytest.mark.parametrize(("source", "artifact", "message"), [
    (True, True, None),
    (False, False, None),
    (True, False, "Runtime shader artifact target must contain 'vertex' stage"),
    (False, True, "Runtime shader artifact stage 'vertex' has no corresponding 'vertex_source_path'"),
], ids=["complete", "fragment-only", "missing-artifact", "missing-source"])
def test_shader_stage_sources_and_artifacts_must_agree(
    tmp_path: Path, source: bool, artifact: bool, message: str | None,
) -> None:
    root = _write_package(tmp_path, resources=[SHADER])
    spec = _write_shader_files(root)
    if not source:
        del spec["vertex_source_path"]
    if not artifact:
        for stages in spec["artifacts"].values():
            del stages["vertex"]
    write_json(root / SHADER["path"], spec)

    diagnostics = validate_runtime_package(root)
    if message is None:
        assert diagnostics == []
    else:
        suffix = ".vertex" if artifact else ""
        assert {item.path for item in diagnostics} == {
            f"{SHADER['path']}:artifacts.{backend}{suffix}" for backend in ("vulkan", "opengl")
        }
        assert all(item.level == "error" and item.message == message for item in diagnostics)


def test_validate_runtime_package_rejects_shader_without_explicit_language(tmp_path: Path) -> None:
    root = _write_package(tmp_path, resources=[SHADER])
    spec = _write_shader_files(root)
    del spec["language"]
    write_json(root / SHADER["path"], spec)
    assert validate_runtime_package(root) == [
        Diagnostic("error", SHADER["path"], "Runtime shader spec must declare supported language: glsl, hlsl, or slang")
    ]


def test_validate_runtime_package_reports_missing_shader_artifact(tmp_path: Path) -> None:
    root = _write_package(tmp_path, resources=[SHADER])
    spec = _write_shader_files(root)
    write_json(root / SHADER["path"], spec)
    missing = list(spec["artifacts"]["vulkan"].values())
    for path in missing:
        (root / path).unlink()
    assert validate_runtime_package(root) == [_missing_file(path) for path in missing]


def test_validate_runtime_package_reports_required_shader_target_missing(tmp_path: Path) -> None:
    root = _write_package(tmp_path, resources=[SHADER], target_requirements={"backends": ["vulkan", "opengl"]})
    write_json(root / SHADER["path"], _write_shader_files(root, backends=("vulkan",)))
    assert validate_runtime_package(root) == [
        Diagnostic(
            "error", SHADER["path"],
            "Runtime shader 'shader-uuid' artifact backends ['vulkan'] do not match "
            "runtime backend order ['vulkan', 'opengl']",
        )
    ]


def test_validate_runtime_package_requires_webgpu_layout_sidecars(tmp_path: Path) -> None:
    root = _write_package(tmp_path, resources=[SHADER])
    spec = _write_shader_files(root, backends=("webgpu",))
    write_json(root / SHADER["path"], spec)
    artifacts = spec["artifacts"]["webgpu"]
    for stage, path in artifacts.items():
        write_json(root / f"{path}.layout.json", {"version": 3, "target": "webgpu", "stage": stage, "resources": []})
    assert validate_runtime_package(root) == []

    missing = f"{artifacts['fragment']}.layout.json"
    (root / missing).unlink()
    [error] = validate_runtime_package(root)
    assert error.level == "error" and error.path == missing and "cannot be read" in error.message


@pytest.fixture
def builtin_package(tmp_path: Path) -> Path:
    catalog = "builtin_shaders/engine-shader-catalog.json"
    source = "termin-engine-test.frag.slang"
    artifact = "shaders/vulkan/termin-engine-test.frag.spv"
    root = _write_package(
        tmp_path,
        target_requirements={"backends": ["vulkan"]},
        builtin_shader_contract={
            "version": 1,
            "catalog": catalog,
            "shaders": [{"uuid": "termin-engine-test", "artifacts": {"vulkan": {"fragment": artifact}}}],
        },
    )
    entry = {
        "uuid": "termin-engine-test",
        "name": "TestFS",
        "language": "slang",
        "runtime_sources": [source],
        "stages": {"fragment": {"path": source, "entry": "fs_main"}},
    }
    write_json(root / catalog, {"version": 1, "shaders": [entry]})
    (root / artifact).parent.mkdir(parents=True)
    (root / artifact).write_bytes(b"SPIR-V")
    (root / "builtin_shaders" / source).write_text("// runtime source\n", encoding="utf-8")
    return root


def test_validate_runtime_package_accepts_builtin_shader_contract(builtin_package: Path) -> None:
    assert validate_runtime_package(builtin_package) == []


@pytest.mark.parametrize("missing", [
    "shaders/vulkan/termin-engine-test.frag.spv",
    "builtin_shaders/engine-shader-catalog.json",
    "builtin_shaders/termin-engine-test.frag.slang",
])
def test_validate_runtime_package_reports_missing_builtin_shader_file(builtin_package: Path, missing: str) -> None:
    (builtin_package / missing).unlink()
    assert _missing_file(missing) in validate_runtime_package(builtin_package)


def _write_shader_program(root: Path, *, schema_version: int = 1, properties: list[dict] | None = None) -> None:
    write_json(root / SHADER_PROGRAM["path"], {
        "schema_version": schema_version,
        "uuid": SHADER_PROGRAM["uuid"],
        "name": "Program",
        "language": "slang",
        "features": 0,
        "properties": properties or [],
        "phases": [{"phase_mark": "opaque", "priority": 0, "shader": SHADER["uuid"], "state": {}}],
    })


@pytest.fixture
def program_package(tmp_path: Path) -> Path:
    root = _write_package(tmp_path, resources=[SHADER, SHADER_PROGRAM])
    write_json(root / SHADER["path"], _write_shader_files(root))
    return root


def test_validate_runtime_package_checks_shader_program_version(program_package: Path) -> None:
    _write_shader_program(program_package)
    assert validate_runtime_package(program_package) == []

    _write_shader_program(program_package, schema_version=99)
    assert validate_runtime_package(program_package) == [
        Diagnostic("error", SHADER_PROGRAM["path"], "Runtime shader program spec requires schema_version 1")
    ]


@pytest.mark.parametrize(("fields", "message"), [
    ({"default": "white"}, None),
    ({"expected_encoding": "display-p3"}, "texture property expected_encoding must be 'srgb' or 'linear'"),
    ({"property_type": "Float", "expected_encoding": "linear"}, "non-texture property must not have expected_encoding"),
    ({"expected_encoding": "srgb", "default": "checker"}, "texture property default must be 'white' or 'normal'"),
    (
        {"expected_encoding": "srgb", "default": "normal"},
        "texture property normal default requires linear expected_encoding",
    ),
], ids=["unconstrained", "unsupported-encoding", "not-texture", "unsupported-default", "normal-srgb"])
def test_validate_runtime_package_checks_shader_property_encoding_contract(
    program_package: Path, fields: dict, message: str | None,
) -> None:
    prop = {"name": "u_input", "property_type": "Texture", **fields}
    _write_shader_program(program_package, properties=[prop])
    expected = [] if message is None else [
        Diagnostic("error", f"{SHADER_PROGRAM['path']}:properties[0]", f"Shader program {message}")
    ]
    assert validate_runtime_package(program_package) == expected


@pytest.mark.parametrize(
    ("fields", "message"),
    [
        ({"kind": "tc_material"}, "Runtime package references missing material resource uuid 'missing-material'"),
        (
            {},
            "Runtime package rejected legacy material resource ref from legacy field name; "
            "add kind='tc_material' or role='material' to the uuid ref",
        ),
    ],
    ids=["missing-resource", "legacy-ref"],
)
def test_validate_runtime_package_rejects_invalid_material_ref(
    tmp_path: Path, fields: dict[str, str], message: str
) -> None:
    material = {"type": "uuid", "uuid": "missing-material", "name": "Missing Material", **fields}
    root = _write_component_package(tmp_path, "MeshRenderer", material=material)
    assert validate_runtime_package(root) == [
        Diagnostic("error", f"scenes[{SCENE_IDENTITY}].entities[0].components[0].data.material", message)
    ]


def _write_material(root: Path, *, shader: str = SHADER["uuid"], **fields) -> None:
    write_json(root / MATERIAL["path"], {
        "uuid": MATERIAL["uuid"],
        "phases": [{"mark": "opaque", "shader": shader, "priority": 0}],
        **fields,
    })


def test_validate_runtime_package_reports_material_phase_missing_shader(tmp_path: Path) -> None:
    root = _write_package(tmp_path, resources=[MATERIAL])
    _write_material(root, shader="missing-shader")
    assert validate_runtime_package(root) == [
        Diagnostic(
            "error", f"{MATERIAL['path']}:phases[0].shader",
            "Runtime package references missing shader resource uuid 'missing-shader'",
        )
    ]


@pytest.mark.parametrize(
    ("target", "channel", "invalid_field"),
    [
        ("Monitor", "color", None),
        ("Monitor", "depth", None),
        ("", "color", "target"),
        (42, "depth", "target"),
        ("Monitor", "stencil", "channel"),
        ("Monitor", None, "channel"),
    ],
)
def test_validate_runtime_material_target_reference(
    tmp_path: Path, target: object, channel: object, invalid_field: str | None,
) -> None:
    root = _write_package(tmp_path, resources=[SHADER, MATERIAL])
    write_json(root / SHADER["path"], _write_shader_files(root))
    _write_material(root, textures={"u_image": {"kind": "render_target", "target": target, "channel": channel}})

    diagnostics = validate_runtime_package(root)
    if invalid_field is None:
        assert diagnostics == []
    else:
        [error] = diagnostics
        assert error.level == "error" and error.path == f"{MATERIAL['path']}:textures.u_image"
        assert invalid_field in error.message


def _write_albedo(root: Path, *, settings: dict, **material_fields) -> str:
    write_json(root / SHADER["path"], _write_shader_files(root))
    texture = {"kind": "asset", "uuid": TEXTURE["uuid"], "name": "Albedo"}
    _write_material(root, textures={"u_albedo": texture}, **material_fields)
    source = "textures/texture-uuid.png"
    write_json(root / TEXTURE["path"], {
        "uuid": TEXTURE["uuid"],
        "name": "Albedo",
        "source_path": source,
        "import_settings": {"flip_x": False, "flip_y": True, "transpose": False, **settings},
    })
    (root / source).write_bytes(b"PNG")
    return source


def test_validate_runtime_package_checks_texture_resource_and_material_reference(tmp_path: Path) -> None:
    root = _write_package(tmp_path, resources=[SHADER, MATERIAL, TEXTURE])
    source = _write_albedo(root, settings={})
    assert validate_runtime_package(root) == []

    (root / source).unlink()
    assert validate_runtime_package(root) == [_missing_file(source)]


def test_validate_runtime_package_warns_about_material_texture_encoding_mismatch(tmp_path: Path) -> None:
    root = _write_package(tmp_path, resources=[SHADER, SHADER_PROGRAM, MATERIAL, TEXTURE])
    _write_shader_program(root, properties=[
        {"name": "u_albedo", "property_type": "Texture", "expected_encoding": "srgb", "default": "white"},
    ])
    _write_albedo(root, settings={"encoding": "linear"}, shader_program=SHADER_PROGRAM["uuid"])
    assert validate_runtime_package(root) == [
        Diagnostic(
            "warning", f"{MATERIAL['path']}:textures.u_albedo",
            "Runtime material texture slot expects srgb, but texture "
            "'texture-uuid' is linear; the binding remains renderable",
        )
    ]


def _pipeline_template_payload(
    *,
    binary_version: int = 5,
    descriptor_version: int = 5,
    dependency_pass_index: int = 0,
    target_color_content: int = 1,
    clear: tuple[float, ...] = (0.0, 0.0, 0.0, 0.0, 0.0),
    initialization_flags: int = 0,
    views: tuple[tuple[str, str, int], ...] = (),
    compositions: tuple[tuple[str, str, str], ...] = (),
) -> bytes:
    # A hand-written v5 fixture keeps the wire format independent of the exporter.
    payload = bytearray(struct.pack("<4sIII", b"TPLT", binary_version, descriptor_version, 1))

    def text(*fields: str) -> None:
        for field in fields:
            encoded = field.encode("utf-8")
            payload.extend(struct.pack("<I", len(encoded)))
            payload.extend(encoded)

    text("Compiled Pipeline")
    # One pass, resource, dependency and target, plus optional attachments.
    payload.extend(struct.pack("<6I", 1, 1, 1, 1, len(views), len(compositions)))
    text("ColorPass", "color", '{"phase_mark":"opaque"}', "main")
    text("OUTPUT", "external_color", "", "main")
    payload.extend(struct.pack("<iifIII", 0, 0, 1.0, 1, 1, 0))  # size, scale, samples, layers, flags
    payload.extend(struct.pack("<5fI", *clear, initialization_flags))
    payload.extend(struct.pack("<I", dependency_pass_index))
    text("OUTPUT")
    payload.extend(struct.pack("<I", 2))
    text("main", "final-color")
    payload.extend(struct.pack("<Iii", target_color_content, 0, 0))
    for name, parent, kind in views:
        text(name, parent)
        payload.extend(struct.pack("<I", kind))
    for name, color, depth in compositions:
        text(name, color, depth)
    return bytes(payload)


@pytest.mark.parametrize(("component", "value"), [
    (0, float("nan")), (1, float("inf")), (2, -float("inf")), (3, float("nan")),
    (4, float("nan")), (4, float("inf")), (4, -float("inf")),
], ids=["red", "green", "blue", "alpha", "depth-nan", "depth-pos-inf", "depth-neg-inf"])
def test_pipeline_checks_only_declared_clear_values(component: int, value: float) -> None:
    clear = [0.0, 0.25, 0.5, 1.0, 1.0]
    clear[component] = value
    color = component < 4
    field = "color" if color else "depth"
    payload = _pipeline_template_payload(clear=tuple(clear), initialization_flags=3)
    with pytest.raises(ValueError, match=f"resource 'OUTPUT' has non-finite clear {field}"):
        _decode_pipeline_template(payload)

    unused = _pipeline_template_payload(clear=tuple(clear), initialization_flags=2 if color else 1)
    decoded = _decode_pipeline_template(unused)
    resource = decoded["resources"][0]
    assert resource["clear_color"] == (None if color else tuple(clear[:4]))
    assert resource["clear_depth"] == (clear[4] if color else None)


def test_pipeline_template_decoder_accepts_v5_target_and_forward_attachment_references() -> None:
    payload = _pipeline_template_payload(
        target_color_content=2,
        views=(("scene.color", "scene", 1),),
        compositions=(("final", "scene.color", "scene"), ("scene", "OUTPUT", "OUTPUT")),
    )
    decoded = _decode_pipeline_template(payload)
    assert decoded["resource_views"][0]["parent"] == "scene"
    assert decoded["fbo_compositions"][0]["depth"] == "scene"
    assert decoded["binary_version"] == 5
    assert decoded["descriptor_version"] == 5
    assert decoded["targets"] == [
        {
            "viewport_name": "main",
            "export_name": "final-color",
            "color_content": 2,
            "width": 0,
            "height": 0,
        }
    ]


@pytest.mark.parametrize(
    ("parent", "kind", "message"),
    [("absent", 1, "missing parent"), ("final", 1, "cyclic FBO"), ("OUTPUT", 2, "wrong attachment kind")],
)
def test_pipeline_template_decoder_rejects_invalid_attachment_graph(
    parent: str, kind: int, message: str
) -> None:
    payload = _pipeline_template_payload(
        views=(("scene.view", parent, kind),),
        compositions=(("final", "scene.view", ""),),
    )
    with pytest.raises(ValueError, match=message):
        _decode_pipeline_template(payload)


@pytest.mark.parametrize(
    ("payload", "message"),
    [
        (_pipeline_template_payload(binary_version=6), "unsupported binary version 6"),
        (
            _pipeline_template_payload(descriptor_version=6),
            "unsupported descriptor version 6",
        ),
        (
            _pipeline_template_payload(target_color_content=3),
            "target 0 has invalid color content 3",
        ),
        (_pipeline_template_payload()[:-1], "descriptor is truncated"),
        (_pipeline_template_payload() + b"\x00", "descriptor contains trailing data"),
    ],
    ids=["binary-version", "descriptor-version", "color-content", "truncated", "trailing-data"],
)
def test_pipeline_template_decoder_strictly_rejects_invalid_v5_payloads(
    payload: bytes,
    message: str,
) -> None:
    with pytest.raises(ValueError, match=message):
        _decode_pipeline_template(payload)


@pytest.mark.parametrize(("payload", "message"), [
    (_pipeline_template_payload(), None),
    (b'{"passes": [], "nodes": []}', "descriptor magic must be TPLT"),
    (_pipeline_template_payload(dependency_pass_index=7), "dependency 0 references missing pass 7"),
    (
        _pipeline_template_payload(clear=(0.0, 0.0, 0.0, 1.0, float("inf")), initialization_flags=2),
        "resource 'OUTPUT' has non-finite clear depth",
    ),
], ids=["compiled", "authored-json", "missing-pass", "invalid-depth"])
def test_validate_runtime_package_pipeline_template(tmp_path: Path, payload: bytes, message: str | None) -> None:
    root = _write_package(tmp_path, resources=[PIPELINE])
    path = root / PIPELINE["path"]
    path.parent.mkdir()
    path.write_bytes(payload)
    expected = [] if message is None else [
        Diagnostic("error", PIPELINE["path"], f"Runtime pipeline template descriptor is invalid: {message}")
    ]
    assert validate_runtime_package(root) == expected


def test_validate_runtime_package_checks_canonical_scene_pipeline_template_ref(tmp_path: Path) -> None:
    mount = {"pipeline_templates": [{"uuid": "missing-pipeline"}]}
    root = _write_package(tmp_path, scene={"extensions": {"render_mount": mount}})
    [error] = validate_runtime_package(root)
    assert error.level == "error" and error.path.endswith("pipeline_templates[0].uuid")
    assert "missing pipeline resource uuid 'missing-pipeline'" in error.message


def test_validate_runtime_package_checks_pipeline_pass_variant_contract(tmp_path: Path) -> None:
    variant = {
        "uuid": "shv_surface_forward",
        "name": "Surface_GBuffer",
        "path": "shaders/shv_surface_forward.shader.json",
        "source_identity": "sha256:composed-v1",
    }
    context = "pipeline_shader_requirements[0].variants[0]"
    root = _write_package(
        tmp_path,
        target_requirements={"backends": ["vulkan", "opengl"]},
        pipeline_shader_requirements=[{"scene": SCENE_PATH, "pipeline": "DeferredPrototype", "variants": [variant]}],
    )
    assert Diagnostic(
        "error", context, "Pipeline 'DeferredPrototype' requires missing executable pass variant 'shv_surface_forward'",
    ) in validate_runtime_package(root)

    spec = _write_shader_files(root, shader_uuid=variant["uuid"])
    spec.update(artifact_role="pipeline_variant", source_identity=variant["source_identity"])
    write_json(root / variant["path"], spec)
    assert validate_runtime_package(root) == []

    spec["source_identity"] = "sha256:composed-v2"
    write_json(root / variant["path"], spec)
    [error] = validate_runtime_package(root)
    assert error.level == "error" and error.path == context and "stale composed-source identity" in error.message
