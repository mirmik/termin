import importlib.util
import hashlib
import json
import subprocess
import sys
import threading
from pathlib import Path


def _repo_root() -> Path:
    return Path(__file__).resolve().parents[3]


def _catalog_module():
    path = _repo_root() / "termin-graphics" / "cmake" / "compile_builtin_shader_artifacts.py"
    spec = importlib.util.spec_from_file_location("compile_builtin_shader_artifacts", path)
    assert spec is not None and spec.loader is not None
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def _source_root() -> Path:
    return _repo_root() / "termin-graphics" / "resources" / "builtin_shaders"


def test_builtin_shader_manifest_is_complete_and_resolves_every_source() -> None:
    source_root = _source_root()
    catalog = json.loads((source_root / "engine-shader-catalog.json").read_text())

    assert _catalog_module().validate_catalog(catalog, source_root) == []
    registered_sources = {
        stage["path"]
        for shader in catalog["shaders"]
        for field in ("stages", "artifact_stages")
        for stage in shader.get(field, {}).values()
    }
    registered_sources.update(
        shader["program"]["path"] for shader in catalog["shaders"] if "program" in shader
    )
    engine_sources = {
        path.name for path in source_root.glob("termin-engine-*") if path.suffix in {".slang", ".shader"}
    }
    assert engine_sources
    assert engine_sources <= registered_sources, engine_sources - registered_sources
    assert any(shader["uuid"] == "termin-engine-id-batched" for shader in catalog["shaders"])
    assert any(shader["uuid"] == "termin-engine-multiview-output-transform" for shader in catalog["shaders"])
    assert all(shader["uuid"] != "termin-engine-foliage-shadow" for shader in catalog["shaders"])


def test_builtin_shader_manifest_rejects_duplicate_uuid_and_missing_source(tmp_path: Path) -> None:
    catalog = {
        "shaders": [
            {
                "uuid": "duplicate",
                "name": "First",
                "language": "slang",
                "stages": {"vertex": {"path": "missing.slang", "entry": "vs_main"}},
            },
            {
                "uuid": "duplicate",
                "name": "Second",
                "language": "slang",
                "stages": {"fragment": {"path": "also-missing.slang", "entry": ""}},
            },
        ]
    }

    errors = _catalog_module().validate_catalog(catalog, tmp_path)

    assert "duplicate shader uuid: duplicate" in errors
    assert any("source does not exist" in error for error in errors)
    assert any("has no entry" in error for error in errors)


def test_builtin_shader_webgpu_artifact_name_uses_wgsl_extension() -> None:
    module = _catalog_module()

    assert module.artifact_name("termin-engine-example", "webgpu", "vertex") == "termin-engine-example.vert.wgsl"
    assert module.artifact_name("termin-engine-example", "webgpu", "fragment") == "termin-engine-example.frag.wgsl"
    assert module.artifact_name("termin-engine-example", "webgpu", "compute") == "termin-engine-example.comp.wgsl"


def test_builtin_shader_constrained_gl_artifact_names_are_distinct() -> None:
    module = _catalog_module()

    assert module.artifact_name("termin-engine-example", "opengl330", "vertex") == "termin-engine-example.vert.glsl"
    assert module.artifact_name("termin-engine-example", "webgl2", "fragment") == "termin-engine-example.frag.glsl"


def test_builtin_shader_compiler_writes_versioned_artifact_manifest(
    tmp_path: Path,
) -> None:
    source_root = tmp_path / "sources"
    source_root.mkdir()
    (source_root / "example.slang").write_text("shader source", encoding="utf-8")
    catalog = {
        "version": 1,
        "shaders": [
            {
                "uuid": "termin-engine-example",
                "name": "Example",
                "language": "slang",
                "stages": {"vertex": {"path": "example.slang", "entry": "vs_main"}},
            }
        ],
    }
    catalog["shaders"].append(dict(catalog["shaders"][0], uuid="desktop-only", targets=["vulkan"]))
    (source_root / "engine-shader-catalog.json").write_text(json.dumps(catalog), encoding="utf-8")
    compiler = tmp_path / "fake_shaderc.py"
    compiler.write_text(
        "#!/usr/bin/env python3\n"
        "import json, pathlib, sys\n"
        "out = pathlib.Path(sys.argv[sys.argv.index('--output') + 1])\n"
        "out.write_text('compiled', encoding='utf-8')\n"
        "pathlib.Path(str(out) + '.layout.json').write_text(json.dumps({'version': 1}), encoding='utf-8')\n",
        encoding="utf-8",
    )
    compiler.chmod(0o755)
    output_root = tmp_path / "output"

    completed = subprocess.run(
        [
            sys.executable,
            str(_repo_root() / "termin-graphics/cmake/compile_builtin_shader_artifacts.py"),
            "--shaderc",
            str(compiler),
            "--source-dir",
            str(source_root),
            "--output-root",
            str(output_root),
            "--target",
            "webgl2",
        ],
        check=False,
        text=True,
        capture_output=True,
    )

    assert completed.returncode == 0, completed.stderr
    manifest = json.loads((output_root / "builtin-shader-artifacts.json").read_text(encoding="utf-8"))
    assert len(manifest["artifacts"]) == 1
    artifact = output_root / manifest["artifacts"][0]["path"]
    assert manifest["schema_version"] == 1
    assert manifest["targets"] == ["webgl2"]
    assert manifest["artifacts"][0]["sha256"] == hashlib.sha256(artifact.read_bytes()).hexdigest()
    assert (output_root / "builtin_shaders/example.slang").is_file()


def test_shader_workers_overlap_and_stop_scheduling_after_failure() -> None:
    module = _catalog_module()
    barrier = threading.Barrier(2, timeout=5)
    started = []

    def compile_one(index):
        started.append(index)
        barrier.wait()
        return False

    assert not module.run_compilers([(i,) for i in range(10)], 2, compile_one)
    assert sorted(started) == [0, 1]


def test_builtin_shader_cache_tracks_program_inputs_and_recovers_outputs(tmp_path: Path) -> None:
    source_root = tmp_path / "sources"
    source_root.mkdir()
    (source_root / "vertex.slang").write_text("import shared;\n", encoding="utf-8")
    (source_root / "shared.slang").write_text('#include "math.slang"\n', encoding="utf-8")
    (source_root / "math.slang").write_text("// a helper\n", encoding="utf-8")
    (source_root / "fragment.slang").write_text("// a fragment\n", encoding="utf-8")
    (source_root / "other.slang").write_text("// unrelated\n", encoding="utf-8")
    shaders = [
        {
            "uuid": "program",
            "name": "Program",
            "language": "slang",
            "stages": {
                "vertex": {"path": "vertex.slang", "entry": "main"},
                "fragment": {"path": "fragment.slang", "entry": "main"},
            },
        },
        {
            "uuid": "other",
            "name": "Other",
            "language": "slang",
            "stages": {"vertex": {"path": "other.slang", "entry": "main"}},
        },
    ]
    catalog_path = source_root / "engine-shader-catalog.json"
    catalog_path.write_text(json.dumps({"shaders": shaders}), encoding="utf-8")
    compiler = tmp_path / "fake_shaderc.py"
    compiler.write_text(
        "#!/usr/bin/env python3\n"
        "import pathlib, sys\n"
        "def opt(name): return sys.argv[sys.argv.index(name) + 1]\n"
        "if 'BROKEN' in pathlib.Path(opt('--input')).read_text(): sys.exit(1)\n"
        "out = pathlib.Path(opt('--output'))\n"
        "inputs = [pathlib.Path(sys.argv[index + 1]).read_text()\n"
        "          for index, arg in enumerate(sys.argv) if arg == '--program-source']\n"
        "out.write_text(opt('--debug-name') + opt('--target') + ''.join(inputs))\n"
        "pathlib.Path(str(out) + '.layout.json').write_text('{}')\n"
        "if opt('--stage') == 'fragment' and pathlib.Path(__file__).with_name('stop').exists(): sys.exit(1)\n",
        encoding="utf-8",
    )
    compiler.chmod(0o755)
    output = tmp_path / "output"

    def build(destination=output, *, expected=0, count=None, jobs=1):
        result = subprocess.run(
            [
                sys.executable, str(_catalog_module().__file__),
                "--shaderc", str(compiler), "--source-dir", str(source_root),
                "--output-root", str(destination), "--target", "vulkan", "--target", "webgl2",
                "--jobs", str(jobs),
            ],
            capture_output=True,
            text=True,
            check=False,
        )
        assert result.returncode == expected, result.stderr
        if count is not None:
            assert result.stdout.count("] compiling ") == count, result.stdout
        return result.stdout

    # Fail after both vertex targets have completed. Even a failed compiler
    # that leaves both files behind must not make its own result reusable.
    stop = tmp_path / "stop"
    stop.touch()
    build(expected=1, count=3)
    pending = output / ".builtin-shaders-pending"
    assert not (output / "builtin-shader-artifacts.json").exists()
    assert not (output / "shaders").exists()
    build(expected=1, count=1)
    (pending / "shaders/vulkan/program.vert.spv.layout.json").write_text("damaged")
    build(expected=1, count=2)
    (source_root / "math.slang").write_text("// changed while stopped\n", encoding="utf-8")
    build(expected=1, count=3)
    stop.unlink()
    build(count=4, jobs=3)
    assert not pending.exists()
    manifest = output / "builtin-shader-artifacts.json"
    reused = output / "shaders/vulkan/other.vert.spv"
    stamp = Path(str(reused) + ".artifact")
    foreign = reused.with_name("foreign.vert.spv.artifact")
    foreign.write_text("unrelated")
    stamp.write_text("shader_version=2")
    original_times = (manifest.stat().st_mtime_ns, reused.stat().st_mtime_ns)
    build(count=0)
    assert (manifest.stat().st_mtime_ns, reused.stat().st_mtime_ns) == original_times
    assert not stamp.exists()
    assert foreign.read_text() == "unrelated"

    (source_root / "math.slang").write_text("// updated helper\n", encoding="utf-8")
    progress = build(count=4)
    assert "program:vertex" in progress and "program:fragment" in progress
    assert reused.stat().st_mtime_ns == original_times[1]
    (source_root / "fragment.slang").write_text("// updated fragment\n", encoding="utf-8")
    build(count=4)

    layout = output / "shaders/vulkan/program.vert.spv.layout.json"
    layout.unlink()
    build(count=1)
    reused.write_bytes(b"corrupt")
    stamp.write_text("shader_version=2")
    build(count=1)
    assert not stamp.exists()
    assert foreign.read_text() == "unrelated"
    clean = tmp_path / "clean"
    build(clean, count=6)
    assert manifest.read_bytes() == (clean / manifest.name).read_bytes()

    successful = manifest.read_bytes()
    stamp.write_text("retained until successful publication")
    original_artifact = (output / "shaders/vulkan/program.vert.spv").read_bytes()
    (source_root / "fragment.slang").write_text("BROKEN", encoding="utf-8")
    build(expected=1, jobs=2)
    assert stamp.exists()
    assert manifest.read_bytes() == successful
    assert (output / "shaders/vulkan/program.vert.spv").read_bytes() == original_artifact

    catalog_path.write_text(json.dumps({"shaders": [shaders[1]]}), encoding="utf-8")
    build(count=0)
    assert not layout.exists()
    assert reused.exists()
    compiler.write_text(compiler.read_text(encoding="utf-8") + "# compiler update\n", encoding="utf-8")
    build(count=2)


def test_builtin_shader_install_only_updates_manifest_entries(tmp_path: Path) -> None:
    source = tmp_path / "share/termin"
    sdk = tmp_path / "sdk"
    destination = sdk / "share/termin"
    path = "shaders/vulkan/example.vert.spv"
    layout = path + ".layout.json"
    foreign = "shaders/vulkan/foreign.vert.spv"
    for root in (source, destination):
        (root / path).parent.mkdir(parents=True)
        (root / (path + ".artifact")).write_text("shader_version=2")
        (root / (foreign + ".artifact")).write_text("foreign")
    (source / foreign).write_bytes(b"dev")
    (source / path).write_bytes(b"compiled")
    (source / layout).write_text("{}")
    (source / "builtin-shader-artifacts.json").write_text(json.dumps({
        "schema_version": 1,
        "artifacts": [{"path": path, "layout": layout,
                       "sha256": hashlib.sha256(b"compiled").hexdigest(),
                       "layout_sha256": hashlib.sha256(b"{}").hexdigest()}],
    }))
    template = Path(_catalog_module().__file__).with_name("install_builtin_shader_artifacts.cmake.in")
    script = tmp_path / "install.cmake"
    script.write_text(
        'set(CMAKE_INSTALL_DATADIR share)\n'
        f'configure_file("{template.as_posix()}" install-shaders.cmake @ONLY)\n'
        'include(install-shaders.cmake)\n'
    )
    install = ["cmake", f"-DCMAKE_INSTALL_PREFIX={sdk}", "-P", str(script)]
    for _ in range(2):
        subprocess.run(install, cwd=tmp_path, check=True)
        assert (destination / path).read_bytes() == b"compiled"
        assert (destination / layout).read_text() == "{}"
        assert not (destination / (path + ".artifact")).exists()
        assert not (destination / foreign).exists()
        assert (destination / (foreign + ".artifact")).read_text() == "foreign"
        (destination / (path + ".artifact")).write_text("shader_version=2")

    (source / path).write_bytes(b"partial")
    failed = subprocess.run(install, cwd=tmp_path, capture_output=True, text=True)
    assert failed.returncode != 0 and "differs from its manifest" in failed.stderr
    assert (destination / path).read_bytes() == b"compiled"
    assert (destination / (path + ".artifact")).exists()

    # A target omitted by the next build retires only its owned files.
    (source / "builtin-shader-artifacts.json").write_text('{"schema_version": 1, "artifacts": []}')
    subprocess.run(install, cwd=tmp_path, check=True)
    assert not (destination / path).exists()
    assert not (destination / layout).exists()
    assert not (destination / (path + ".artifact")).exists()
    assert (destination / (foreign + ".artifact")).read_text() == "foreign"
