import ast
import json
from collections.abc import Iterator
from pathlib import Path

from termin_build.repository_control import load_modules


REPO_ROOT = Path(__file__).resolve().parents[3]
APP = REPO_ROOT / "editor/termin-app/termin"


def _imports(path: Path, source: str) -> Iterator[str]:
    """Include from-imports, even inside functions, without matching comments."""
    for node in ast.walk(ast.parse(source, filename=str(path))):
        if isinstance(node, ast.Import):
            for alias in node.names:
                yield alias.name
        elif isinstance(node, ast.ImportFrom):
            module = node.module or ""
            if node.level:
                parent = path.parents[node.level - 1].relative_to(REPO_ROOT).parts
                if "termin" not in parent:
                    continue
                package = ".".join(parent[parent.index("termin"):])
                module = f"{package}.{module}" if module else package
            for alias in node.names:
                yield f"{module}.{alias.name}" if module else alias.name


def test_packages_and_their_tests_do_not_depend_on_editor_internals() -> None:
    private = ("editor_core", "editor_native", "launcher")
    prefixes = tuple(f"termin.{name}." for name in private)
    offenders = []
    for package in load_modules(REPO_ROOT):
        if package.id == "termin-app":
            continue
        root = REPO_ROOT / package.path
        for path in root.rglob("*"):
            if {"build", "sdk", "docs", ".venv", "__pycache__"}.intersection(path.relative_to(root).parts):
                continue
            if path.name == "CMakeLists.txt" or path.suffix == ".cmake":
                for line in path.read_text(encoding="utf-8").splitlines():
                    code = line.partition("#")[0]
                    if "termin-app/" in code or "../termin-app" in code:
                        offenders.append(f"{path.relative_to(REPO_ROOT)}: {line.strip()}")
            elif path.suffix == ".py":
                source = path.read_text(encoding="utf-8-sig")
                if not any(name in source for name in private):
                    continue
                for name in _imports(path, source):
                    if (name + ".").startswith(prefixes):
                        offenders.append(f"{path.relative_to(REPO_ROOT)}: {name}")
    assert not offenders


def test_editor_core_and_launcher_controller_are_toolkit_neutral() -> None:
    sources = [*(APP / "editor_core").rglob("*.py"), APP / "launcher/controller.py"]
    forbidden = ("tcgui.", "termin.editor_native.", "termin.gui_native.")
    for path in sources:
        for name in _imports(path, path.read_text(encoding="utf-8")):
            # The registry viewer reads UI document metadata without creating widgets.
            if name == "termin.gui_native.tc_ui_document_registry_get_all_info":
                continue
            assert not (name + ".").startswith(forbidden), (path, name)
            if path.stem in {"editor_camera", "editor_camera_ui_controller"}:
                assert name.rsplit(".", 1)[-1] not in {"UIComponent", "EditorInteractionSystem"}, (path, name)


def test_android_runtime_uses_rendering_manager_topology() -> None:
    android = REPO_ROOT / "platform/termin-android"
    bootstrap = (android / "src/bootstrap.cpp").read_text(encoding="utf-8")
    activity = (android / "platform/app/src/main/java/org/termin/android/TerminActivity.java").read_text(
        encoding="utf-8"
    )
    for call in (
        "create_offscreen_display(",
        "attach_scene_full(",
        "tick_and_render(",
        "validate_output(",
        "compose_and_present(",
    ):
        assert call in bootstrap
    assert "nativeRenderFrame(frameTimeNanos)" in activity

    scene = json.loads((android / "assets/scene.json").read_text(encoding="utf-8"))
    mount = scene["extensions"]["render_mount"]
    viewports = {v["display_name"]: v for v in mount["viewport_configs"]}
    targets = {target["name"]: target for target in mount["render_target_configs"]}
    target = targets[viewports["Main"]["render_target"]["name"]]
    cameras = {
        entity["uuid"] for entity in scene["entities"]
        if any(c["type"] == "CameraComponent" for c in entity["components"])
    }
    assert target["camera_uuid"] in cameras
    assert target["pipeline_name"] == "Default"
    assert target["dynamic_resolution"] is True
