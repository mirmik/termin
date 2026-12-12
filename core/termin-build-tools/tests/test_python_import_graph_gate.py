from __future__ import annotations

import json
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
import sysconfig

import pytest

from termin_build import sdk_verification
from termin_build.sdk_native_artifacts import elf_dynamic_entries
from termin_build.sdk_profiles import load_sdk_profiles


REPO_ROOT = Path(__file__).resolve().parents[3]
PROFILES = load_sdk_profiles(REPO_ROOT)


def test_installed_product_roots_include_payload_player_and_headless(
    tmp_path: Path,
) -> None:
    launcher_module = "termin." + "launcher"
    manifest = {
        "schema": sdk_verification.APPLICATION_PAYLOAD_MANIFEST_SCHEMA,
        "payloads": [
            {
                "imports": [
                    "termin.editor",
                    "termin.editor._editor_native",
                    launcher_module,
                ]
            }
        ],
    }
    (tmp_path / sdk_verification.APPLICATION_PAYLOAD_MANIFEST_NAME).write_text(
        json.dumps(manifest),
        encoding="utf-8",
    )

    roots = sdk_verification._installed_product_import_roots(
        tmp_path,
        product_import_roots=PROFILES.profile("full").native_import_roots,
    )

    assert roots == [
        "termin.editor",
        "termin.editor._editor_native",
        launcher_module,
        "termin.engine",
        "termin.player",
        "termin.player.headless",
    ]


def test_graphics_import_roots_exclude_engine_product(tmp_path):
    (tmp_path / sdk_verification.APPLICATION_PAYLOAD_MANIFEST_NAME).write_text(
        json.dumps(
            {
                "schema": sdk_verification.APPLICATION_PAYLOAD_MANIFEST_SCHEMA,
                "payloads": [],
            }
        ),
        encoding="utf-8",
    )

    roots = sdk_verification._installed_product_import_roots(
        tmp_path,
        product_import_roots=PROFILES.profile("graphics").native_import_roots,
    )

    assert roots == ["termin.plot", "termin.visual_scene", "termin.gui_native"]
    assert "termin.engine" not in roots


def test_import_graph_probe_starts_isolated_and_treats_warnings_as_errors(
    tmp_path: Path,
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    calls = []

    def fake_run(command, **kwargs):
        calls.append((command, kwargs))
        return subprocess.CompletedProcess(command, 0, stdout="{}", stderr="")

    monkeypatch.setattr(sdk_verification.subprocess, "run", fake_run)

    result = sdk_verification._run_python_import_graph_probe(
        launcher=tmp_path / "termin_python",
        extensions=["termin.sample._native"],
        entry_modules=["termin.sample"],
        runtime_paths=[],
        free_threaded=True,
        environment={"TERMIN_SDK": str(tmp_path)},
    )

    assert result.returncode == 0
    assert calls[0][0][:4] == [
        str(tmp_path / "termin_python"),
        "-W",
        sdk_verification._GIL_WARNING_FILTER,
        "-c",
    ]
    script = calls[0][0][4]
    assert "started with the GIL enabled" in script
    assert "GIL enabled after importing" in script
    assert "termin.sample._native" in script
    assert "termin.sample" in script


@pytest.mark.skipif(
    sys.platform != "linux"
    or not bool(sysconfig.get_config_var("Py_GIL_DISABLED") or 0),
    reason="requires a Linux free-threaded CPython build",
)
def test_import_graph_probe_rejects_gil_requiring_extension(
    tmp_path: Path,
) -> None:
    compiler = shlex.split(str(sysconfig.get_config_var("CC") or "cc"))
    if not compiler or shutil.which(compiler[0]) is None:
        pytest.skip("C compiler is unavailable")

    source = Path(__file__).parent / "fixtures" / "gil_required_module.c"
    extension = (
        tmp_path
        / f"_termin_gil_required_fixture{sysconfig.get_config_var('EXT_SUFFIX')}"
    )
    include = Path(str(sysconfig.get_config_var("INCLUDEPY")))
    compile_result = subprocess.run(
        [
            *compiler,
            "-shared",
            "-fPIC",
            f"-I{include}",
            str(source),
            "-o",
            str(extension),
        ],
        check=False,
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
    )
    assert compile_result.returncode == 0, compile_result.stderr

    environment = os.environ.copy()
    for name in ("PYTHONHOME", "PYTHONPATH", "PYTHONUSERBASE"):
        environment.pop(name, None)
    result = sdk_verification._run_python_import_graph_probe(
        launcher=Path(sys.executable),
        extensions=["_termin_gil_required_fixture"],
        entry_modules=[],
        runtime_paths=[],
        free_threaded=True,
        environment=environment,
        import_paths=[str(tmp_path)],
    )

    assert result.returncode != 0
    assert "_termin_gil_required_fixture" in result.stderr
    assert "GIL" in result.stderr


@pytest.mark.skipif(
    sys.platform != "linux" or sys.version_info < (3, 14),
    reason="Linux SDK loader search with ctypes.util.dllist",
)
def test_import_graph_rejects_libraries_from_a_different_sdk(tmp_path: Path) -> None:
    # A working Python import can still use a library under the original
    # installation prefix. Expose both paths under the same SONAME.
    compiler = shlex.split(str(sysconfig.get_config_var("CC") or "cc"))
    if not compiler or shutil.which(compiler[0]) is None:
        pytest.skip("C compiler is unavailable")
    original = tmp_path / "Old SDK" / "lib"
    moved = tmp_path / "New SDK" / "lib"
    original.mkdir(parents=True)
    moved.mkdir(parents=True)
    name = "libtermin_probe.so"
    subprocess.run(
        [*compiler, "-shared", "-fPIC", "-Wl,-soname," + name,
         "-x", "c", "-", "-o", str(original / name)],
        input="int value(void) { return 1; }",
        text=True,
        check=True,
    )
    shutil.copyfile(original / name, moved / name)
    (tmp_path / "probe.py").write_text(
        "import ctypes, os\nloaded = ctypes.CDLL(os.environ['PROBE_LIBRARY'])\n",
        encoding="utf-8",
    )
    for path in (original / name, moved / name):
        environment = sdk_verification._hostile_python_environment(moved.parent)
        environment["PROBE_LIBRARY"] = str(path)
        result = sdk_verification._run_python_import_graph_probe(
            launcher=Path(sys.executable),
            extensions=["probe"],
            entry_modules=[],
            runtime_paths=[str(moved / name)],
            free_threaded=bool(sysconfig.get_config_var("Py_GIL_DISABLED")),
            environment=environment,
            import_paths=[str(tmp_path)],
        )
        if path.parent == original:
            assert result.returncode != 0
            assert "outside SDK" in result.stderr
            assert str(path) in result.stderr
        else:
            assert result.returncode == 0, result.stderr


@pytest.mark.skipif(sys.platform != "linux", reason="Linux SDK ELF search path")
def test_each_installed_extension_can_reach_its_own_sdk_lib() -> None:
    sdk = os.environ.get("TERMIN_SDK")
    if not sdk:
        pytest.skip("requires an installed SDK")
    root = Path(sdk).resolve()
    artifacts = json.loads((root / "termin-artifacts.json").read_bytes())["artifacts"]
    assert artifacts
    for entry in artifacts:
        module = root / entry["path"]
        dynamic = elf_dynamic_entries(module)
        paths = [
            directory
            for key in ("RUNPATH", "RPATH")
            for search in dynamic.get(key, [])
            for directory in search.split(":")
        ]
        assert all(p == "$ORIGIN" or p.startswith("$ORIGIN/") for p in paths), module
        resolved = {
            (module.parent / p.removeprefix("$ORIGIN/")).resolve()
            for p in paths if p != "$ORIGIN"
        }
        assert root / "lib" in resolved, (module, paths)
