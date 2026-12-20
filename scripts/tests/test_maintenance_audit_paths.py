import importlib.util
import json
import subprocess
from pathlib import Path
from types import SimpleNamespace


REPO_ROOT = Path(__file__).resolve().parents[2]


def _load_webgpu_audit():
    script_path = REPO_ROOT / "scripts" / "audit_webgpu_shaders.py"
    spec = importlib.util.spec_from_file_location(
        "audit_webgpu_shaders_under_test", script_path
    )
    assert spec is not None
    assert spec.loader is not None
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def test_webgpu_audit_default_catalog_uses_graphics_district() -> None:
    audit = _load_webgpu_audit()

    assert audit.DEFAULT_CATALOG == (
        REPO_ROOT
        / "graphics"
        / "termin-graphics"
        / "resources"
        / "builtin_shaders"
        / "engine-shader-catalog.json"
    )
    assert audit.DEFAULT_CATALOG.is_file()


def test_webgpu_audit_selects_catalog_targets_and_skybox_artifacts(monkeypatch, tmp_path) -> None:
    audit = _load_webgpu_audit()

    def compile_stage(slangc, naga, source_root, output_root, shader_uuid, stage, spec):
        return {
            "stage": stage,
            "source": spec["path"],
            "status": "passed",
            "resource_counts": {"uniform_buffer": 0, "texture": 0, "sampler": 0},
            "uses_matrix": False,
            "resources": [],
        }

    monkeypatch.setattr(audit, "compile_stage", compile_stage)
    monkeypatch.setattr(audit, "tool_version", lambda executable, expected: expected)
    report = audit.run(SimpleNamespace(
        catalog=audit.DEFAULT_CATALOG,
        slangc=tmp_path / "slangc",
        naga=tmp_path / "naga",
        output_dir=tmp_path,
    ))

    skybox = next(shader for shader in report["shaders"] if shader["uuid"] == "termin-engine-skybox")
    assert skybox["status"] == "passed"
    assert {stage["stage"]: stage["source"] for stage in skybox["stages"]} == {
        "vertex": "termin-engine-skybox.vert.slang",
        "fragment": "termin-engine-skybox.frag.slang",
    }
    results = {shader["uuid"]: shader for shader in report["shaders"]}
    assert results["termin-engine-standard-deferred-lighting"]["status"] == "passed"
    msaa = results["termin-engine-standard-deferred-lighting-msaa4"]
    assert msaa["status"] == "excluded"
    assert not msaa["stages"]
    assert "webgpu" in msaa["reason"]


def test_duplication_audit_defaults_cover_district_manifest() -> None:
    manifest = json.loads(
        (REPO_ROOT / "build-system" / "districts.json").read_text(encoding="utf-8")
    )
    expected = {
        (Path(district["root"]) / package).as_posix()
        for district in manifest["districts"]
        for package in district["packages"]
    }

    result = subprocess.run(
        [
            str(REPO_ROOT / "scripts" / "maintenance" / "duplication-check.sh"),
            "--list-default-targets",
        ],
        check=True,
        capture_output=True,
        text=True,
    )
    actual = set(result.stdout.splitlines())

    assert expected <= actual
    assert "editor/termin-model-viewer" in actual
    assert "termin-csharp" in actual
    assert all((REPO_ROOT / target).is_dir() for target in actual)


def test_duplication_reports_can_identify_equal_paths_in_different_roots(monkeypatch, tmp_path) -> None:
    script = REPO_ROOT / "scripts" / "maintenance" / "duplication-check.sh"
    tool = tmp_path / "jscpd"
    tool.write_text(
        "#!/bin/sh\n"
        'if [ "$1" = "--version" ]; then echo test; exit 0; fi\n'
        'printf "arg=%s\\n" "$@"\n'
        'for arg in "$@"; do if [ "$arg" = --threshold ]; then exit 1; fi; done\n',
        encoding="utf-8",
    )
    tool.chmod(0o755)
    monkeypatch.setenv("JSCPD_BIN", str(tool))

    def run(*options):
        result = subprocess.run(
            [str(script), *options, "core/termin-base", "graphics/termin-window"],
            text=True,
            capture_output=True,
        )
        return result.returncode, [
            line.removeprefix("arg=") for line in result.stdout.splitlines() if line.startswith("arg=")
        ]

    code, args = run()
    assert code == 0
    assert args[:2] == ["core/termin-base", "graphics/termin-window"]
    assert not {"--absolute", "--threshold", "--no-tips", "--exit-code"}.intersection(args)
    code, args = run("--absolute", "--threshold", "0.1")
    assert code == 1
    assert "--absolute" in args
    assert args[args.index("--threshold") + 1] == "0.1"
