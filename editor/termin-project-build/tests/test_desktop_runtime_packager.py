import json
import os
import subprocess
import venv
from pathlib import Path

import pytest

from termin.project_build import build_desktop_project
from termin.project_build.diagnostics import build_error
from termin.project_build.desktop_runtime_packager import package_desktop_runtime
from termin.project_build.pipeline import ProjectBuildPipelineError
import termin.project_build.desktop_build as desktop_build

from desktop_runtime_packager_test_support import (
    full_runtime_package_exporter,
    write_fake_distribution as _write_fake_distribution,
    write_fake_player_runtime_distributions as _write_fake_player_runtime_distributions,
    write_json as _write_json,
)


def _create_module_project(project: Path) -> None:
    project.mkdir()
    # Module discovery needs an isolated environment. The test SDK supplies
    # every requirement, so these projects need no pip bootstrap.
    venv.create(project / ".venv", with_pip=False, symlinks=os.name != "nt")


def _write_fake_desktop_sdk(tmp_path: Path) -> Path:
    sdk = tmp_path / "fake-sdk"
    bin_dir = sdk / "bin"
    lib_dir = sdk / "lib"
    python_home = lib_dir / "python3.10"
    site_packages = python_home / "site-packages"
    python_overlay = lib_dir / "python"
    share_dir = sdk / "share" / "termin" / "builtin_shaders"

    bin_dir.mkdir(parents=True)
    lib_dir.mkdir(parents=True)
    site_packages.mkdir(parents=True)
    share_dir.mkdir(parents=True)

    player = bin_dir / "termin_player"
    player.write_text("#!/bin/sh\n", encoding="utf-8")
    player.chmod(0o755)
    (lib_dir / "libpython3.10.so").write_bytes(b"python")
    (lib_dir / "libtermin_base.so").write_bytes(b"termin")
    (python_home / "os.py").write_text("", encoding="utf-8")
    (site_packages / "termin").mkdir()
    (site_packages / "termin" / "__init__.py").write_text("", encoding="utf-8")
    _write_fake_player_runtime_distributions(site_packages)
    (python_overlay / "termin" / "player").mkdir(parents=True)
    (python_overlay / "termin" / "__init__.py").write_text("", encoding="utf-8")
    (python_overlay / "termin" / "player" / "__main__.py").write_text(
        "# fresh player overlay\n",
        encoding="utf-8",
    )
    (share_dir / "termin_prelude.slang").write_text("// prelude\n", encoding="utf-8")
    _write_json(
        sdk / "termin-sdk-capabilities.json",
        {
            "version": 1,
            "sdk_version": "test",
            "platforms": {
                "desktop": {
                    "os": "linux",
                    "arch": "x86_64",
                    "player": True,
                    "native_libraries": True,
                    "python_runtime": True,
                    "builtin_shaders": True,
                },
                "android": {"abis": []},
                "quest_openxr": {"abis": []},
            },
            "tools": {
                "termin_player": "bin/termin_player",
            },
        },
    )
    return sdk


def test_legacy_app_build_entrypoints_do_not_shadow_sdk_manifest() -> None:
    repo_root = Path(__file__).resolve().parents[3]
    app_root = repo_root / "editor" / "termin-app"
    cpp_cmake = (app_root / "cpp" / "CMakeLists.txt").read_text(encoding="utf-8")

    assert not (app_root / "CMakeLists.txt").exists()
    assert not (app_root / "build.sh").exists()
    assert not (app_root / "build.ps1").exists()
    assert "termin-physics-fem" not in cpp_cmake
    assert "TERMIN_SDK_PYTHON_PACKAGE_DIRS" not in cpp_cmake
    assert "../termin-assets/termin_assets" not in cpp_cmake
    assert "../termin-nodegraph/python/termin.nodegraph" not in cpp_cmake


def test_linux_player_launcher_declares_relocatable_sdk_and_bundle_runpath() -> None:
    repo_root = Path(__file__).resolve().parents[3]
    player_cmake = (repo_root / "editor/termin-player/CMakeLists.txt").read_text(
        encoding="utf-8"
    )
    rpath_cmake = (repo_root / "cmake" / "TerminRpath.cmake").read_text(
        encoding="utf-8"
    )

    assert "termin_set_rpath_relocatable_tool(termin_player)" in player_cmake
    helper = rpath_cmake.split(
        "function(termin_set_rpath_relocatable_tool target)", 1
    )[1].split("endfunction()", 1)[0]
    assert 'INSTALL_RPATH "$ORIGIN;$ORIGIN/lib;$ORIGIN/../lib"' in helper
    assert "CMAKE_INSTALL_PREFIX" not in helper


def _write_fake_windows_desktop_sdk(tmp_path: Path) -> Path:
    sdk = tmp_path / "fake-windows-sdk"
    bin_dir = sdk / "bin"
    lib_dir = sdk / "lib"
    python_lib = sdk / "python" / "Lib"
    python_dlls = sdk / "python" / "DLLs"
    site_packages = python_lib / "site-packages"
    python_overlay = lib_dir / "python"
    share_dir = sdk / "share" / "termin" / "builtin_shaders"

    bin_dir.mkdir(parents=True)
    lib_dir.mkdir(parents=True)
    site_packages.mkdir(parents=True)
    python_dlls.mkdir(parents=True)
    share_dir.mkdir(parents=True)

    (bin_dir / "termin_player.exe").write_bytes(b"player")
    (bin_dir / "termin_base.dll").write_bytes(b"termin")
    (bin_dir / "python312.dll").write_bytes(b"python")
    (sdk / "python" / "python.exe").write_bytes(b"python cli")
    (sdk / "python" / "python312.dll").write_bytes(b"python")
    (python_lib / "os.py").write_text("", encoding="utf-8")
    (python_dlls / "_ctypes.pyd").write_bytes(b"ctypes extension")
    (python_dlls / "libffi-8.dll").write_bytes(b"libffi")
    (site_packages / "termin").mkdir()
    (site_packages / "termin" / "__init__.py").write_text("", encoding="utf-8")
    _write_fake_player_runtime_distributions(site_packages)
    (python_overlay / "termin" / "player").mkdir(parents=True)
    (python_overlay / "termin" / "__init__.py").write_text("", encoding="utf-8")
    (python_overlay / "termin" / "player" / "__main__.py").write_text(
        "# fresh player overlay\n",
        encoding="utf-8",
    )
    (share_dir / "termin_prelude.slang").write_text("// prelude\n", encoding="utf-8")
    return sdk


@full_runtime_package_exporter
@pytest.mark.parametrize("vsync", [True, False])
def test_build_desktop_project_writes_bundle_contract(
    tmp_path: Path,
    vsync: bool,
    fake_shader_compiler: Path,
) -> None:
    project = tmp_path / "DesktopGame"
    _create_module_project(project)
    project_render_phase_names = ["gameplay_overlay", *([""] * 47)]
    _write_json(
        project / "project_settings" / "project.json",
        {
            "application": {"id": "org.example.desktop"},
            "player_window": {
                "width": 1366,
                "height": 768,
                "fullscreen": False,
                "vsync": vsync,
                "target_fps": 120,
                "software_cursor": True,
            },
            "render_phase_names": project_render_phase_names,
        },
    )
    _write_json(project / "DesktopGame.terminproj", {"version": 1, "name": "DesktopGame"})
    _write_json(project / "Main.scene", {"uuid": "desktop-scene", "entities": []})
    _write_json(project / "Menu.scene", {"uuid": "desktop-menu-scene", "entities": []})
    _write_json(
        project / "game.pymodule",
        {
            "name": "game",
            "root": ".",
            "packages": [
                "Scripts",
            ],
            "requirements": [
                "colorama",
            ],
        },
    )
    scripts_dir = project / "Scripts"
    scripts_dir.mkdir()
    (scripts_dir / "__init__.py").write_text("", encoding="utf-8")
    (scripts_dir / "Controller.py").write_text("class Controller:\n    pass\n", encoding="utf-8")
    pycache_dir = scripts_dir / "__pycache__"
    pycache_dir.mkdir()
    (pycache_dir / "Controller.pyc").write_bytes(b"cached")

    legacy_output = project / "dist" / "DesktopGame"
    _write_json(legacy_output / "build.json", {"legacy": True})
    _write_json(legacy_output / "assets" / "manifest.json", {"legacy": True})

    sdk_root = _write_fake_desktop_sdk(tmp_path)
    _write_fake_distribution(
        sdk_root / "lib" / "python3.10" / "site-packages",
        "colorama",
        {"colorama/__init__.py": "VALUE = 'sdk colorama seed'\n"},
    )

    result = build_desktop_project(
        project_root=project,
        entry_scene="Main.scene",
        scenes=("Main.scene", "Menu.scene"),
        output_dir=legacy_output,
        shader_compiler=fake_shader_compiler,
        sdk_root=sdk_root,
        target_os="linux",
        target_arch="x86_64",
        modules=("game",),
    )

    assert result.dist_dir == legacy_output.resolve()
    assert result.app_manifest_path == result.dist_dir / "app.json"
    assert result.package_result.manifest_path == result.dist_dir / "package" / "manifest.json"
    assert result.package_result.scene_path == result.dist_dir / "package" / "scenes/Main.scene.json"
    assert result.module_result.manifest_path == result.dist_dir / "package" / "modules" / "modules.json"
    assert result.runtime_result.python_home == result.dist_dir / "lib" / "python3.10"
    assert result.runtime_result.python_package_policy == "minimal_strict"
    assert result.runtime_result.python_runtime_manifest_path == result.dist_dir / "python-runtime.json"
    assert result.app_manifest_path.exists()
    app_manifest = json.loads(result.app_manifest_path.read_text(encoding="utf-8"))
    assert app_manifest["target"] == {
        "kind": "desktop",
        "os": "linux",
        "arch": "x86_64",
    }
    assert app_manifest["runtime"]["backends"] == ["vulkan", "opengl"]
    package_manifest = json.loads(
        result.package_result.manifest_path.read_text(encoding="utf-8")
    )
    assert package_manifest["target_requirements"] == {
        "platform": {"os": "linux", "arch": "x86_64"},
        "backends": ["vulkan", "opengl"],
    }
    assert app_manifest["runtime"]["window"] == {
        "width": 1366,
        "height": 768,
        "fullscreen": False,
        "vsync": vsync,
        "target_fps": 120,
        "software_cursor": True,
    }
    assert result.package_result.manifest_path.exists()
    assert result.module_result.manifest_path.exists()
    assert result.runtime_result.python_runtime_manifest_path.exists()
    assert not (result.dist_dir / "build.json").exists()
    assert not (result.dist_dir / "assets").exists()
    assert (result.dist_dir / "package" / "modules" / "descriptors" / "game.pymodule").exists()
    assert (result.dist_dir / "package" / "modules" / "python" / "Scripts" / "__init__.py").exists()
    assert (result.dist_dir / "package" / "modules" / "python" / "Scripts" / "Controller.py").exists()
    assert not (result.dist_dir / "package" / "modules" / "python" / "Scripts" / "__pycache__").exists()
    assert result.runtime_result.launcher_path == result.dist_dir / "DesktopGame"
    assert (result.dist_dir / "DesktopGame").exists()
    assert not (result.dist_dir / "bin" / "termin_player").exists()
    assert (result.dist_dir / "lib" / "libpython3.10.so").exists()
    assert (result.dist_dir / "lib" / "libtermin_base.so").exists()
    assert (result.dist_dir / "lib" / "python3.10" / "os.py").exists()
    assert (result.dist_dir / "lib" / "python3.10" / "site-packages" / "termin" / "__init__.py").exists()
    assert (result.dist_dir / "lib" / "python3.10" / "site-packages" / "termin" / "display" / "__init__.py").exists()
    assert (result.dist_dir / "lib" / "python3.10" / "site-packages" / "termin" / "viewport" / "__init__.py").exists()
    assert (result.dist_dir / "lib" / "python3.10" / "site-packages" / "termin" / "skeleton" / "__init__.py").exists()
    assert (result.dist_dir / "lib" / "python3.10" / "site-packages" / "termin" / "kinematic" / "__init__.py").exists()
    assert (result.dist_dir / "lib" / "python3.10" / "site-packages" / "termin" / "robotics" / "__init__.py").exists()
    assert (
        result.dist_dir
        / "lib"
        / "python3.10"
        / "site-packages"
        / "termin_kinematic_component_specs"
        / "__init__.py"
    ).exists()
    assert (result.dist_dir / "lib" / "python3.10" / "site-packages" / "termin" / "base" / "__init__.py").exists()
    assert (result.dist_dir / "lib" / "python3.10" / "site-packages" / "termin" / "image" / "__init__.py").exists()
    assert not (result.dist_dir / "lib" / "python3.10" / "site-packages" / "termin_build").exists()
    assert not (result.dist_dir / "lib" / "python3.10" / "site-packages" / "optional_extra").exists()
    assert not (result.dist_dir / "lib" / "python3.10" / "site-packages" / "termin" / "physics_fem").exists()
    assert not (result.dist_dir / "lib" / "python3.10" / "site-packages" / "termin" / "fem").exists()
    assert not (result.dist_dir / "lib" / "python3.10" / "site-packages" / "scipy").exists()
    assert (
        result.dist_dir
        / "lib"
        / "python3.10"
        / "site-packages"
        / "termin"
        / "player"
        / "__main__.py"
    ).exists()
    assert (result.dist_dir / "share" / "termin" / "builtin_shaders" / "termin_prelude.slang").exists()

    app_manifest_text = result.app_manifest_path.read_text(encoding="utf-8")
    assert str(project.resolve()) not in app_manifest_text
    app_manifest = json.loads(app_manifest_text)
    assert app_manifest == {
        "version": 2,
        "format": "termin.desktop_bundle",
            "target": {
                "kind": "desktop",
                "os": "linux",
                "arch": "x86_64",
            },
        "project_name": "DesktopGame",
        "application_id": "org.example.desktop",
        "package": {
            "root": "package",
            "manifest": "package/manifest.json",
            "entry_scene": "Main.scene",
            "scenes": [
                {
                    "identity": "Main.scene",
                    "path": "package/scenes/Main.scene.json",
                },
                {
                    "identity": "Menu.scene",
                    "path": "package/scenes/Menu.scene.json",
                },
            ],
        },
            "runtime": {
                "backends": ["vulkan", "opengl"],
                "launcher": "DesktopGame",
            "modules": {
                "enabled": True,
                "root": "package/modules",
                "manifest": "package/modules/modules.json",
                "roots": ["game"],
                "closure": ["game"],
                "descriptors": ["package/modules/descriptors/game.pymodule"],
            },
            "python": {
                "enabled": True,
                "home": "lib/python3.10",
                "package_policy": "minimal_strict",
                "runtime_manifest": "python-runtime.json",
            },
            "native_library_dirs": [
                "lib",
            ],
            "window": {
                "width": 1366,
                "height": 768,
                "fullscreen": False,
                "vsync": vsync,
                "target_fps": 120,
                "software_cursor": True,
            },
            "background_scene_loading": False,
            "render_phase_names": project_render_phase_names,
            "world_controller": None,
            "mcp": {
                "enabled": False,
                "host": "127.0.0.1",
                "port": 8766,
                "session_file": "/tmp/termin-player-mcp.json",
            },
        },
        "entry": {
            "scene_identity": "Main.scene",
        },
    }

    package_manifest = json.loads(result.package_result.manifest_path.read_text(encoding="utf-8"))
    assert package_manifest["entry_scene"] == "Main.scene"
    assert package_manifest["world_controller"] is None
    assert package_manifest["scenes"] == [
        {"identity": "Main.scene", "path": "scenes/Main.scene.json"},
        {"identity": "Menu.scene", "path": "scenes/Menu.scene.json"},
    ]
    assert "shader_artifact_root" not in package_manifest
    module_manifest = json.loads(result.module_result.manifest_path.read_text(encoding="utf-8"))
    assert module_manifest == {
        "version": 2,
        "format": "termin.project_modules",
        "roots": ["game"],
        "closure": ["game"],
        "modules": [
            {
                "name": "game",
                "kind": "python",
                "dependencies": [],
                "descriptor": "descriptors/game.pymodule",
                "packages": [
                    "Scripts",
                ],
                "requirements": [
                    "colorama",
                ],
                "files": [
                    "descriptors/game.pymodule",
                    "python/Scripts/Controller.py",
                    "python/Scripts/__init__.py",
                ],
                "native_artifact": None,
            },
        ],
        "diagnostics": [],
    }

    runtime_manifest = json.loads(
        result.runtime_result.python_runtime_manifest_path.read_text(encoding="utf-8")
    )
    assert runtime_manifest["package_policy"] == "minimal_strict"
    assert {
        "name": "termin-base",
        "version": "1.0",
        "source": "termin-runtime",
    } in runtime_manifest["distributions"]
    assert {
        "name": "termin-image",
        "version": "1.0",
        "source": "termin-runtime",
    } in runtime_manifest["distributions"]
    assert {
        "name": "termin-display",
        "version": "1.0",
        "source": "termin-runtime",
    } in runtime_manifest["distributions"]
    assert {
        "name": "termin-skeleton",
        "version": "1.0",
        "source": "termin-runtime",
    } in runtime_manifest["distributions"]


@full_runtime_package_exporter
def test_desktop_build_auto_packages_and_validates_selected_world_controller(
    tmp_path: Path,
    fake_shader_compiler: Path,
) -> None:
    project = tmp_path / "ControllerGame"
    _create_module_project(project)
    selection = {"module": "game", "type": "ProjectDirector"}
    _write_json(
        project / "project_settings" / "project.json",
        {"world_controller": selection, "background_scene_loading": True},
    )
    _write_json(
        project / "ControllerGame.terminproj",
        {"version": 1, "name": "ControllerGame"},
    )
    _write_json(project / "Main.scene", {"uuid": "controller-scene", "entities": []})
    _write_json(
        project / "game.pymodule",
        {"name": "game", "root": ".", "packages": ["Game"]},
    )
    game_package = project / "Game"
    game_package.mkdir()
    (game_package / "__init__.py").write_text(
        "from termin.engine import WorldController\n"
        "class ProjectDirector(WorldController):\n"
        "    def start(self, context):\n"
        "        pass\n"
        "    def stop(self, context):\n"
        "        pass\n",
        encoding="utf-8",
    )

    result = build_desktop_project(
        project_root=project,
        entry_scene="Main.scene",
        output_dir=tmp_path / "bundle",
        shader_compiler=fake_shader_compiler,
        sdk_root=_write_fake_desktop_sdk(tmp_path),
        target_os="linux",
        target_arch="x86_64",
    )

    package_manifest = json.loads(
        result.package_result.manifest_path.read_text(encoding="utf-8")
    )
    app_manifest = json.loads(result.app_manifest_path.read_text(encoding="utf-8"))
    assert package_manifest["world_controller"] == selection
    assert app_manifest["runtime"]["world_controller"] == selection
    assert app_manifest["runtime"]["background_scene_loading"] is True
    assert result.module_result.roots == ("game",)
    assert [module.name for module in result.module_result.modules] == ["game"]

    _write_json(
        project / "project_settings" / "project.json",
        {
            "world_controller": {
                "module": "game",
                "type": "MissingProjectDirector",
            }
        },
    )
    with pytest.raises(ProjectBuildPipelineError, match="was not published"):
        build_desktop_project(
            project_root=project,
            entry_scene="Main.scene",
            output_dir=tmp_path / "broken-bundle",
            shader_compiler=fake_shader_compiler,
            sdk_root=_write_fake_desktop_sdk(tmp_path / "broken-sdk"),
            target_os="linux",
            target_arch="x86_64",
        )


@full_runtime_package_exporter
def test_build_desktop_project_accepts_selected_python_component_factory(
    tmp_path: Path, fake_shader_compiler: Path,
) -> None:
    project = _write_python_component_project(tmp_path)

    result = build_desktop_project(
        project_root=project,
        entry_scene="Main.scene",
        output_dir=project / "dist" / "linux-dev",
        shader_compiler=fake_shader_compiler,
        sdk_root=_write_fake_desktop_sdk(tmp_path),
        target_os="linux",
        target_arch="x86_64",
        modules=("gameplay",),
    )

    assert not [diagnostic for diagnostic in result.diagnostics if diagnostic.level == "error"]
    assert [module.name for module in result.module_result.modules] == ["gameplay"]
    assert (
        result.dist_dir / "package" / "modules" / "python" / "gameplay" / "__init__.py"
    ).is_file()


@full_runtime_package_exporter
def test_desktop_export_publishes_dependencies_before_the_selected_module(
    tmp_path: Path, fake_shader_compiler: Path,
) -> None:
    project = _write_python_component_project(tmp_path)
    from termin.scene import ComponentRegistry
    from termin.scene.scene_document import new_derived_document, read_scene_document, write_scene_document
    from termin.scene.scene_overrides import FieldAddress, SceneOverrides

    base = read_scene_document(project / "Main.scene")
    layer = new_derived_document(project, "Fast.scene", base)
    edits = SceneOverrides("Fast").set(
        FieldAddress("controller", "PackagedPythonController", "speed"), 8.5,
        kind="float", source_id="controller-script",
    )
    write_scene_document(layer.with_overrides(edits.local))
    descriptor = project / "gameplay.pymodule"
    data = json.loads(descriptor.read_text(encoding="utf-8"))
    data["dependencies"] = ["signals"]
    _write_json(descriptor, data)
    _write_json(project / "signals.pymodule", {
        "name": "signals", "root": ".", "packages": ["coast_signals"],
    })
    (project / "coast_signals.py").write_text("LIGHT = 5\n", encoding="utf-8")
    _write_json(project / "unused.pymodule", {
        "name": "unused", "root": ".", "packages": ["unused_coast"],
    })
    (project / "unused_coast.py").write_text(
        "raise RuntimeError('unselected module was imported')\n", encoding="utf-8",
    )

    result = build_desktop_project(
        project_root=project,
        entry_scene="Fast.scene",
        output_dir=project / "dist" / "linux-dev",
        shader_compiler=fake_shader_compiler,
        sdk_root=_write_fake_desktop_sdk(tmp_path),
        target_os="linux",
        target_arch="x86_64",
        modules=("gameplay",),
    )

    scene = json.loads(result.package_result.scene_path.read_text(encoding="utf-8"))
    assert scene["uuid"] == layer.uuid
    assert scene["entities"][0]["components"][0]["data"]["speed"] == 8.5
    assert not ComponentRegistry.instance().has("PackagedPythonController")
    assert result.module_result.roots == ("gameplay",)
    assert [module.name for module in result.module_result.modules] == ["signals", "gameplay"]


@full_runtime_package_exporter
def test_build_desktop_project_rejects_unselected_python_component_factory(
    tmp_path: Path,
    fake_shader_compiler: Path,
) -> None:
    project = _write_python_component_project(tmp_path)

    with pytest.raises(
        ProjectBuildPipelineError,
        match="Runtime component factory is not registered for 'PackagedPythonController'",
    ):
        build_desktop_project(
            project_root=project,
            entry_scene="Main.scene",
            output_dir=project / "dist" / "linux-dev",
            shader_compiler=fake_shader_compiler,
            sdk_root=_write_fake_desktop_sdk(tmp_path),
            target_os="linux",
            target_arch="x86_64",
            modules=(),
        )


def _write_python_component_project(tmp_path: Path) -> Path:
    project = tmp_path / "PythonComponentGame"
    _create_module_project(project)
    _write_json(
        project / "PythonComponentGame.terminproj",
        {"version": 1, "name": "PythonComponentGame"},
    )
    _write_json(
        project / "Main.scene",
        {
            "uuid": "python-component-scene",
            "entities": [
                {
                    "uuid": "controller",
                    "components": [
                        {"type": "PackagedPythonController", "source_id": "controller-script", "data": {"speed": 1.0}},
                    ],
                    "children": [],
                }
            ],
        },
    )
    _write_json(
        project / "gameplay.pymodule",
        {
            "name": "gameplay",
            "type": "python",
            "root": ".",
            "packages": ["gameplay"],
        },
    )
    gameplay = project / "gameplay"
    gameplay.mkdir()
    (gameplay / "__init__.py").write_text(
        "from termin.scene import PythonComponent\n"
        "from termin.inspect import InspectField\n"
        "class PackagedPythonController(PythonComponent):\n"
        "    inspect_fields = {'speed': InspectField(path='speed', label='Speed', kind='float')}\n",
        encoding="utf-8",
    )
    return project


@full_runtime_package_exporter
def test_build_desktop_project_rejects_target_package_error_diagnostics(
    tmp_path: Path,
    monkeypatch: pytest.MonkeyPatch,
    fake_shader_compiler: Path,
) -> None:
    project = tmp_path / "BrokenDesktopGame"
    project.mkdir()
    _write_json(project / "BrokenDesktopGame.terminproj", {"version": 1, "name": "BrokenDesktopGame"})
    _write_json(project / "Main.scene", {"uuid": "broken-desktop-scene", "entities": []})
    output = project / "dist" / "BrokenDesktopGame"
    _write_json(output / "app.json", {"previous": True})

    package_runtime = desktop_build.package_desktop_runtime

    def package_runtime_with_error(*args, **kwargs):
        result = package_runtime(*args, **kwargs)
        result.diagnostics.append(build_error("runtime", "forced target package failure"))
        return result

    monkeypatch.setattr(
        desktop_build,
        "package_desktop_runtime",
        package_runtime_with_error,
    )

    with pytest.raises(ProjectBuildPipelineError, match="forced target package failure"):
        build_desktop_project(
            project_root=project,
            entry_scene="Main.scene",
            output_dir=output,
            shader_compiler=fake_shader_compiler,
            sdk_root=_write_fake_desktop_sdk(tmp_path),
        )
    assert not (output / "app.json").exists()


@pytest.mark.parametrize("windows", [False, True])
def test_packages_validator_for_native_modules(tmp_path: Path, windows: bool) -> None:
    sdk = _write_fake_windows_desktop_sdk(tmp_path) if windows else _write_fake_desktop_sdk(tmp_path)
    name = "termin_module_native_validator.exe" if windows else "termin_module_native_validator"
    validator = sdk / "bin" / name
    validator.write_bytes(b"native-validator")
    validator.chmod(0o755)
    dist_dir = tmp_path / "dist"

    result = package_desktop_runtime(dist_dir, [], sdk_root=sdk, include_native_module_validator=True)

    assert result.diagnostics == []
    target = (dist_dir if windows else dist_dir / "bin") / name
    assert target.read_bytes() == b"native-validator"


@full_runtime_package_exporter
def test_desktop_requires_native_modules_built_with_the_packaged_sdk(
    tmp_path: Path, fake_shader_compiler: Path, monkeypatch: pytest.MonkeyPatch,
) -> None:
    from termin_modules import CppModuleBackend, ModuleEnvironment, ModuleRuntime
    from termin_nanobind.runtime import find_sdk

    installed = find_sdk()
    assert installed is not None
    sdk = _write_fake_desktop_sdk(tmp_path)
    (sdk / "bin" / "termin_module_native_validator").write_bytes(b"validator")
    include = sdk / "include"
    include.mkdir()
    install_id = Path(__file__).resolve().parents[3] / "cmake" / "InstallModuleSdkId.cmake"

    def install_headers(fields: str) -> None:
        (include / "layout.hpp").write_text(f"struct Base {{ {fields} }};\n")
        subprocess.run(["cmake", f"-DCMAKE_INSTALL_PREFIX={sdk}", "-P", str(install_id)], check=True)

    project = tmp_path / "Game"
    _write_json(project / "Game.terminproj", {"name": "Game", "version": 1})
    _write_json(project / "Main.scene", {"uuid": "main-scene", "entities": []})
    _write_json(project / "game.pymodule", {
        "root": ".", "packages": ["game"], "dependencies": ["probe"],
    })
    (project / "game.py").write_text("")
    _write_json(project / "probe.module", {"build": {
        "command": "cmake -S . -B build && cmake --build build --config Release",
        "clean_command": "cmake --build build --config Release --target clean",
        "output": "build/probe.bin",
    }})
    (project / "CMakeLists.txt").write_text(
        'cmake_minimum_required(VERSION 3.16)\nproject(probe LANGUAGES CXX)\n'
        'add_library(probe SHARED probe.cpp)\n'
        f'target_include_directories(probe PRIVATE "{include.as_posix()}" "{installed.as_posix()}/include")\n'
        'set_target_properties(probe PROPERTIES PREFIX "" SUFFIX ".bin" '
        'LIBRARY_OUTPUT_DIRECTORY_RELEASE "." RUNTIME_OUTPUT_DIRECTORY_RELEASE ".")\n'
    )
    (project / "probe.cpp").write_text(
        '#include <termin_modules/native_module_abi.h>\n#include <layout.hpp>\n'
        'static int32_t init(const termin_native_module_host_v1*, termin_native_module_error*) { return 0; }\n'
        'TERMIN_NATIVE_MODULE_DESCRIPTOR_V1("probe", "1", "test", 0, init, init);\n'
    )
    environment = ModuleEnvironment()
    environment.sdk_prefix = str(sdk)
    runtime = ModuleRuntime()
    runtime.set_environment(environment)
    runtime.register_cpp_backend(CppModuleBackend())
    assert runtime.discover(str(project)), runtime.last_error

    # The editor can have a previously loaded generation. Packaging must
    # check the selected closure on disk even when no module is reloaded.
    bundle = project / "dist" / "desktop"

    def package():
        return build_desktop_project(
            project, "Main.scene", output_dir=bundle, shader_compiler=fake_shader_compiler,
            sdk_root=sdk, modules=("game",), use_editor_resources=True,
        )

    app = bundle / "app.json"
    try:
        install_headers("int a;")
        assert runtime.build_module("probe"), runtime.last_error
        install_headers("int a, b;")
        with pytest.raises(ProjectBuildPipelineError, match="SDK header mismatch") as exc:
            package()
        assert "modules[probe]" in str(exc.value)
        assert "termin modules warmup" in str(exc.value)
        assert not app.exists()
        assert runtime.build_module("probe"), runtime.last_error
        assert package().app_manifest_path.is_file()
        assert (bundle / "package" / "modules" / "native" / "probe.bin").is_file()

        def copy_during_update(**kwargs):
            result = package_desktop_runtime(**kwargs)
            install_headers("int a, b, c;")
            return result

        monkeypatch.setattr(desktop_build, "package_desktop_runtime", copy_during_update)
        with pytest.raises(ProjectBuildPipelineError, match="SDK header mismatch"):
            package()
        assert not app.exists()
    finally:
        runtime.shutdown()


def test_packaging_rejects_an_incomplete_sdk_install(tmp_path: Path) -> None:
    from termin_modules import CppModuleBackend

    artifact = tmp_path / "probe.bin"
    sdk = tmp_path / "sdk"
    identity = sdk / "include" / "termin_modules" / "sdk_header_id.h"
    installing = sdk / ".termin-module-sdk-installing"
    install = Path(__file__).resolve().parents[3] / "cmake" / "InstallModuleSdkId.cmake"

    def finish_install():
        subprocess.run(["cmake", "-DCMAKE_INSTALL_PREFIX=/sdk", "-P", str(install)],
                       env=dict(os.environ, DESTDIR=tmp_path.as_posix()), check=True)
        assert not installing.exists()

    with pytest.raises(RuntimeError, match="Missing SDK header identity"):
        CppModuleBackend.validate_artifact_sdk(sdk, artifact)
    sdk.mkdir()
    installing.touch()
    finish_install()
    sdk_id = identity.read_bytes().split(b'"')[1]
    artifact.write_bytes(b"termin_module_descriptor_v1\0termin-module-sdk-v1:" + sdk_id + b"\0")
    CppModuleBackend.validate_artifact_sdk(sdk, artifact)

    installing.touch()
    with pytest.raises(RuntimeError, match="SDK installation in progress or incomplete"):
        CppModuleBackend.validate_artifact_sdk(sdk, artifact)
    os.utime(identity, (1000000000, 1000000000))
    finish_install()
    assert identity.stat().st_mtime == 1000000000
    CppModuleBackend.validate_artifact_sdk(sdk, artifact)


def test_desktop_runtime_packager_accepts_windows_sdk_layout(tmp_path: Path) -> None:
    dist_dir = tmp_path / "dist" / "WindowsGame"

    result = package_desktop_runtime(
        dist_dir=dist_dir,
        requirements=[],
        sdk_root=_write_fake_windows_desktop_sdk(tmp_path),
    )

    assert result.diagnostics == []
    assert result.python_home == dist_dir.resolve() / "python"
    assert result.python_site_packages == dist_dir.resolve() / "python" / "Lib" / "site-packages"
    assert result.python_package_policy == "minimal_strict"
    assert result.python_runtime_manifest_path == dist_dir.resolve() / "python-runtime.json"
    assert result.launcher_path == dist_dir.resolve() / "WindowsGame.exe"
    assert (dist_dir / "WindowsGame.exe").exists()
    assert (dist_dir / "termin_base.dll").exists()
    assert (dist_dir / "python312.dll").exists()
    assert not (dist_dir / "bin" / "termin_player.exe").exists()
    assert (dist_dir / "python" / "python.exe").exists()
    assert (dist_dir / "python" / "python312.dll").exists()
    assert (dist_dir / "python" / "Lib" / "os.py").exists()
    assert (dist_dir / "python" / "DLLs" / "_ctypes.pyd").exists()
    assert (dist_dir / "python" / "DLLs" / "libffi-8.dll").exists()
    assert (dist_dir / "python" / "Lib" / "site-packages" / "termin" / "__init__.py").exists()
    assert (dist_dir / "python" / "Lib" / "site-packages" / "termin" / "display" / "__init__.py").exists()
    assert (dist_dir / "python" / "Lib" / "site-packages" / "termin" / "viewport" / "__init__.py").exists()
    assert (dist_dir / "python" / "Lib" / "site-packages" / "termin" / "skeleton" / "__init__.py").exists()
    assert (dist_dir / "python" / "Lib" / "site-packages" / "termin" / "kinematic" / "__init__.py").exists()
    assert (dist_dir / "python" / "Lib" / "site-packages" / "termin" / "robotics" / "__init__.py").exists()
    assert (
        dist_dir
        / "python"
        / "Lib"
        / "site-packages"
        / "termin_kinematic_component_specs"
        / "__init__.py"
    ).exists()
    assert (dist_dir / "python" / "Lib" / "site-packages" / "termin" / "base" / "__init__.py").exists()
    assert (dist_dir / "python" / "Lib" / "site-packages" / "termin" / "image" / "__init__.py").exists()
    assert (
        dist_dir
        / "python"
        / "Lib"
        / "site-packages"
        / "termin"
        / "gui_native"
        / "__init__.py"
    ).exists()
    assert not (dist_dir / "python" / "Lib" / "site-packages" / "termin_build").exists()
    assert not (dist_dir / "python" / "Lib" / "site-packages" / "optional_extra").exists()
    assert not (dist_dir / "python" / "Lib" / "site-packages" / "termin" / "physics_fem").exists()
    assert not (dist_dir / "python" / "Lib" / "site-packages" / "termin" / "fem").exists()
    assert not (dist_dir / "python" / "Lib" / "site-packages" / "scipy").exists()
    assert (
        dist_dir
        / "python"
        / "Lib"
        / "site-packages"
        / "termin"
        / "player"
        / "__main__.py"
    ).exists()
    assert (dist_dir / "share" / "termin" / "builtin_shaders" / "termin_prelude.slang").exists()


def test_desktop_runtime_packager_refreshes_existing_windows_root_dlls(tmp_path: Path) -> None:
    sdk = _write_fake_windows_desktop_sdk(tmp_path)
    runtime_dll = sdk / "bin" / "termin_render_passes.dll"
    runtime_dll.write_bytes(b"old runtime")
    dist_dir = tmp_path / "dist" / "WindowsGame"

    first_result = package_desktop_runtime(
        dist_dir=dist_dir,
        requirements=[],
        sdk_root=sdk,
    )
    assert first_result.diagnostics == []
    assert (dist_dir / "termin_render_passes.dll").read_bytes() == b"old runtime"

    (dist_dir / "removed_runtime.dll").write_bytes(b"stale runtime")
    runtime_dll.write_bytes(b"new runtime")

    second_result = package_desktop_runtime(
        dist_dir=dist_dir,
        requirements=[],
        sdk_root=sdk,
    )

    assert second_result.diagnostics == []
    assert (dist_dir / "termin_render_passes.dll").read_bytes() == b"new runtime"
    assert not (dist_dir / "removed_runtime.dll").exists()


def test_desktop_runtime_packager_removes_stale_linux_root_libraries(tmp_path: Path) -> None:
    sdk = _write_fake_desktop_sdk(tmp_path)
    runtime_so = sdk / "lib" / "libtermin_render_passes.so"
    runtime_so.write_bytes(b"old runtime")
    dist_dir = tmp_path / "dist" / "LinuxGame"

    first_result = package_desktop_runtime(
        dist_dir=dist_dir,
        requirements=[],
        sdk_root=sdk,
    )
    assert first_result.diagnostics == []
    assert (dist_dir / "lib" / "libtermin_render_passes.so").read_bytes() == b"old runtime"

    (dist_dir / "libremoved_runtime.so").write_bytes(b"stale root runtime")
    (dist_dir / "libremoved_runtime.so.1").write_bytes(b"stale root runtime")
    (dist_dir / "bin" / "removed_runtime.dll").write_bytes(b"stale bin runtime")
    (dist_dir / "lib" / "removed_runtime.so").write_bytes(b"stale lib runtime")
    runtime_so.write_bytes(b"new runtime")

    second_result = package_desktop_runtime(
        dist_dir=dist_dir,
        requirements=[],
        sdk_root=sdk,
    )

    assert second_result.diagnostics == []
    assert (dist_dir / "lib" / "libtermin_render_passes.so").read_bytes() == b"new runtime"
    assert not (dist_dir / "libremoved_runtime.so").exists()
    assert not (dist_dir / "libremoved_runtime.so.1").exists()
    assert not (dist_dir / "bin" / "removed_runtime.dll").exists()
    assert not (dist_dir / "lib" / "removed_runtime.so").exists()


def test_desktop_runtime_packager_legacy_policy_copies_sdk_site_packages(tmp_path: Path) -> None:
    dist_dir = tmp_path / "dist" / "LegacyGame"

    result = package_desktop_runtime(
        dist_dir=dist_dir,
        requirements=[],
        sdk_root=_write_fake_desktop_sdk(tmp_path),
        python_package_policy="sdk_broad_copy",
    )

    assert result.diagnostics == []
    assert result.python_package_policy == "sdk_broad_copy"
    assert (dist_dir / "lib" / "python3.10" / "site-packages" / "scipy" / "__init__.py").exists()
    runtime_manifest = json.loads(
        result.python_runtime_manifest_path.read_text(encoding="utf-8")
    )
    assert runtime_manifest["package_policy"] == "sdk_broad_copy"


def test_desktop_runtime_packager_copies_requirements_from_project_venv(
    tmp_path: Path,
) -> None:
    source_site_packages = tmp_path / "project" / ".venv" / "Lib" / "site-packages"
    source_site_packages.mkdir(parents=True)
    _write_fake_distribution(
        source_site_packages,
        "python-chess",
        {},
        requires=["chess"],
    )
    _write_fake_distribution(
        source_site_packages,
        "chess",
        {
            "chess/__init__.py": "VALUE = 'copied from project venv'\n",
        },
    )
    dist_dir = tmp_path / "dist" / "RequirementGame"

    result = package_desktop_runtime(
        dist_dir=dist_dir,
        requirements=["python-chess"],
        sdk_root=_write_fake_windows_desktop_sdk(tmp_path),
        requirement_search_paths=[source_site_packages],
    )

    target_site_packages = dist_dir.resolve() / "python" / "Lib" / "site-packages"
    assert result.diagnostics == []
    assert (target_site_packages / "python_chess-1.0.dist-info" / "METADATA").exists()
    assert (target_site_packages / "chess" / "__init__.py").read_text(encoding="utf-8") == (
        "VALUE = 'copied from project venv'\n"
    )


@pytest.mark.parametrize("missing", [
    "lamphelper/__init__.py", "lamphelper/native.so", "lamphelper/map.dat", "lamphelper/bin/transform",
])
@pytest.mark.parametrize("transitive", [False, True])
def test_strict_runtime_requires_each_distribution_payload(tmp_path, missing, transitive):
    packages = tmp_path / "source"
    sdk = _write_fake_desktop_sdk(tmp_path)
    _write_fake_distribution(packages, "lamphelper", {
        "lamphelper/__init__.py": "",
        "lamphelper/native.so": "library",
        "lamphelper/map.dat": "data",
        "lamphelper/bin/transform": "runtime tool",
        "lamphelper/__pycache__/__init__.cpython-314.pyc": "cache",
    })
    (packages / "lamphelper/__pycache__/__init__.cpython-314.pyc").unlink()
    with (packages / "lamphelper-1.0.dist-info/RECORD").open("a", encoding="utf-8") as record:
        record.write("../../bin/lamp-config,,\n../../../Scripts/lamp-config.exe,,\n")
    _write_fake_distribution(packages, "lighting", {}, requires=["lamphelper"])
    _write_fake_distribution(packages, "fixtures", {}, requires=["lamphelper"])
    dist = tmp_path / "out"

    def package():
        return package_desktop_runtime(
            dist_dir=dist, sdk_root=sdk, python_package_policy="minimal_strict",
            requirements=["lighting", "fixtures"] if transitive else ["lamphelper"],
            requirement_search_paths=[packages],
        )

    assert package().diagnostics == []
    assert (dist / "python-runtime.json").is_file()
    (packages / missing).unlink()
    failed = package()
    errors = [d for d in failed.diagnostics if d.level == "error"]
    assert len(errors) == 1, failed.diagnostics
    assert "lamphelper" in errors[0].message and missing in errors[0].message
    assert "lamphelper" not in {d.name for d in failed.bundled_distributions}
    assert not (failed.python_site_packages / "lamphelper").exists()
    assert failed.python_runtime_manifest_path is None
    assert not (dist / "python-runtime.json").exists()


def test_strict_runtime_copies_installed_packaging(tmp_path):
    result = package_desktop_runtime(
        dist_dir=tmp_path / "out", sdk_root=_write_fake_desktop_sdk(tmp_path),
        python_package_policy="minimal_strict", requirements=["packaging"],
    )
    assert result.diagnostics == []
    assert (result.python_site_packages / "packaging" / "__init__.py").is_file()
    assert "packaging" in {d.name for d in result.bundled_distributions}


def test_desktop_runtime_packager_rejects_requirement_version_mismatch(
    tmp_path: Path,
) -> None:
    source_site_packages = tmp_path / "project" / ".venv" / "Lib" / "site-packages"
    source_site_packages.mkdir(parents=True)
    _write_fake_distribution(
        source_site_packages,
        "python-chess",
        {
            "chess/__init__.py": "VALUE = 'too old'\n",
        },
        version="1.0",
    )
    dist_dir = tmp_path / "dist" / "RequirementVersionGame"

    result = package_desktop_runtime(
        dist_dir=dist_dir,
        requirements=["python-chess>=2"],
        sdk_root=_write_fake_desktop_sdk(tmp_path),
        requirement_search_paths=[source_site_packages],
    )

    target_site_packages = dist_dir.resolve() / "lib" / "python3.10" / "site-packages"
    diagnostic_messages = [diagnostic.message for diagnostic in result.diagnostics]
    assert any(
        message.startswith(
            "Installed Python requirement version does not satisfy python-chess>=2:"
        )
        and "python-chess 1.0" in message
        for message in diagnostic_messages
    )
    assert not (target_site_packages / "python_chess-1.0.dist-info" / "METADATA").exists()
    assert not (target_site_packages / "chess" / "__init__.py").exists()


def test_desktop_runtime_packager_uses_later_compatible_requirement_distribution(
    tmp_path: Path,
) -> None:
    sdk_root = _write_fake_desktop_sdk(tmp_path)
    sdk_site_packages = sdk_root / "lib" / "python3.10" / "site-packages"
    source_site_packages = tmp_path / "project" / ".venv" / "Lib" / "site-packages"
    source_site_packages.mkdir(parents=True)
    _write_fake_distribution(
        sdk_site_packages,
        "python-chess",
        {
            "chess/__init__.py": "VALUE = 'sdk old'\n",
        },
        version="1.0",
    )
    _write_fake_distribution(
        source_site_packages,
        "python-chess",
        {
            "chess/__init__.py": "VALUE = 'project compatible'\n",
        },
        version="2.0",
    )
    dist_dir = tmp_path / "dist" / "CompatibleRequirementGame"

    result = package_desktop_runtime(
        dist_dir=dist_dir,
        requirements=["python-chess>=2"],
        sdk_root=sdk_root,
        requirement_search_paths=[source_site_packages],
    )

    target_site_packages = dist_dir.resolve() / "lib" / "python3.10" / "site-packages"
    assert result.diagnostics == []
    assert (target_site_packages / "python_chess-2.0.dist-info" / "METADATA").exists()
    assert not (target_site_packages / "python_chess-1.0.dist-info" / "METADATA").exists()
    assert (target_site_packages / "chess" / "__init__.py").read_text(encoding="utf-8") == (
        "VALUE = 'project compatible'\n"
    )


def test_desktop_runtime_packager_includes_requested_extra_dependencies(
    tmp_path: Path,
) -> None:
    dist_dir = tmp_path / "dist" / "ExtraRequirementGame"

    result = package_desktop_runtime(
        dist_dir=dist_dir,
        requirements=["termin-display[debug]"],
        sdk_root=_write_fake_desktop_sdk(tmp_path),
    )

    target_site_packages = dist_dir.resolve() / "lib" / "python3.10" / "site-packages"
    assert result.diagnostics == []
    assert (target_site_packages / "optional_extra" / "__init__.py").exists()


def test_desktop_runtime_packager_skips_unrequested_extra_dependencies(
    tmp_path: Path,
) -> None:
    dist_dir = tmp_path / "dist" / "NoExtraRequirementGame"

    result = package_desktop_runtime(
        dist_dir=dist_dir,
        requirements=["termin-display"],
        sdk_root=_write_fake_desktop_sdk(tmp_path),
    )

    target_site_packages = dist_dir.resolve() / "lib" / "python3.10" / "site-packages"
    assert result.diagnostics == []
    assert not (target_site_packages / "optional_extra" / "__init__.py").exists()


def test_desktop_runtime_packager_processes_extras_for_already_copied_distribution(
    tmp_path: Path,
) -> None:
    source_site_packages = tmp_path / "project" / ".venv" / "Lib" / "site-packages"
    source_site_packages.mkdir(parents=True)
    _write_fake_distribution(
        source_site_packages,
        "toolkit",
        {
            "toolkit/__init__.py": "VALUE = 'toolkit'\n",
        },
        requires=["render-dep; extra == 'render'"],
    )
    _write_fake_distribution(
        source_site_packages,
        "render-dep",
        {
            "render_dep/__init__.py": "VALUE = 'render dep'\n",
        },
    )
    dist_dir = tmp_path / "dist" / "RepeatedExtraRequirementGame"

    result = package_desktop_runtime(
        dist_dir=dist_dir,
        requirements=["toolkit", "toolkit[render]"],
        sdk_root=_write_fake_desktop_sdk(tmp_path),
        requirement_search_paths=[source_site_packages],
    )

    target_site_packages = dist_dir.resolve() / "lib" / "python3.10" / "site-packages"
    assert result.diagnostics == []
    assert (target_site_packages / "toolkit" / "__init__.py").exists()
    assert (target_site_packages / "render_dep" / "__init__.py").exists()


def test_desktop_runtime_packager_prefers_newest_duplicate_distribution_metadata(
    tmp_path: Path,
) -> None:
    sdk_root = _write_fake_desktop_sdk(tmp_path)
    sdk_site_packages = sdk_root / "lib" / "python3.10" / "site-packages"
    _write_fake_distribution(
        sdk_site_packages,
        "numpy",
        {
            "numpy/__init__.py": "from ._expired_attrs_2_0 import VALUE\n",
        },
        version="1.26.4",
    )
    _write_fake_distribution(
        sdk_site_packages,
        "numpy",
        {
            "numpy/__init__.py": "from ._expired_attrs_2_0 import VALUE\n",
            "numpy/_expired_attrs_2_0.py": "VALUE = 2\n",
        },
        version="2.2.6",
    )
    dist_dir = tmp_path / "dist" / "DuplicateMetadataGame"

    result = package_desktop_runtime(
        dist_dir=dist_dir,
        requirements=[],
        sdk_root=sdk_root,
    )

    target_site_packages = dist_dir.resolve() / "lib" / "python3.10" / "site-packages"
    assert result.diagnostics == []
    assert (target_site_packages / "numpy-2.2.6.dist-info" / "METADATA").exists()
    assert (target_site_packages / "numpy" / "_expired_attrs_2_0.py").read_text(
        encoding="utf-8"
    ) == "VALUE = 2\n"
