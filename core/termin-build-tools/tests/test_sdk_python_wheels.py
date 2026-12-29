from pathlib import Path

import pytest

from termin_build import (
    sdk,
    sdk_bundled_python,
    sdk_build_support,
    sdk_package_install,
    sdk_python_install,
    sdk_python_layout,
    sdk_runtime_metadata,
    sdk_wheel_pipeline,
)
from termin_build.package_manifest import PackageEntry


REPO_ROOT = Path(__file__).resolve().parents[3]
FULL_SDK_PROFILE = sdk.load_sdk_profiles(REPO_ROOT).profile("full")
LINUX_PYTHON = {
    "version": "3.14",
    "soabi": "cpython-314t-x86_64-linux-gnu",
    "free_threaded": True,
    "py_gil_disabled": True,
}
WINDOWS_PYTHON = {**LINUX_PYTHON, "soabi": "cp314t-win_amd64"}


def _record_commands(monkeypatch, module, *, returncode=0):
    commands = []

    def run(command, **_kwargs):
        commands.append(command)
        return returncode

    monkeypatch.setattr(module, "_run", run)
    return commands


@pytest.fixture
def package_repo(tmp_path, monkeypatch):
    (tmp_path / "sdk/lib").mkdir(parents=True)
    packages = [
        PackageEntry("engine/termin-input", "termin-input", (), ()),
        PackageEntry("editor/termin-app", "termin-app", (), ()),
    ]
    for package in packages:
        (tmp_path / package.path).mkdir(parents=True)
    for module in (sdk_package_install, sdk_build_support):
        monkeypatch.setattr(module, "_sdk_packages", lambda _root: packages)
    monkeypatch.setattr(sdk_package_install, "_python_bin", lambda: "python")
    return tmp_path


def test_install_target_cleans_stale_files_and_runs_pip_once(package_repo, monkeypatch):
    target = package_repo / "site-packages"
    old = target / "termin_input-0.1.0+old.dist-info"
    old.mkdir(parents=True)
    (old / "METADATA").write_text("Name: termin-input\n", encoding="utf-8")
    stale = target / "termin/input/removed_module.py"
    stale.parent.mkdir(parents=True)
    stale.touch()
    outside = package_repo / "outside.py"
    outside.touch()
    (old / "RECORD").write_text(
        "termin/input/removed_module.py,,\n../outside.py,,\n", encoding="utf-8",
    )
    egg = target / "termin_app.egg-info"
    egg.mkdir()
    (egg / "PKG-INFO").write_text("Name: termin-app\n", encoding="utf-8")
    unrelated = target / "unrelated-1.0.0.dist-info"
    unrelated.mkdir()
    (unrelated / "METADATA").write_text("Name: unrelated\n", encoding="utf-8")
    commands = _record_commands(monkeypatch, sdk_package_install)

    result = sdk_package_install.install_pip_packages(
        repo_root=package_repo,
        sdk_prefix=package_repo / "sdk",
        build_dir=package_repo / "build/Release",
        target_dir=target,
        editable=False,
        force=True,
    )

    assert result == 0
    [command] = commands
    assert command[:4] == ["python", "-m", "pip", "install"]
    assert "--no-build-isolation" in command
    assert command.count("--no-deps") == 1
    assert command[command.index("--target") + 1] == str(target.resolve())
    assert str(package_repo / "engine/termin-input") in command
    assert str(package_repo / "editor/termin-app") in command
    assert not old.exists()
    assert not stale.exists()
    assert not egg.exists()
    assert outside.is_file()
    assert unrelated.is_dir()


def test_force_package_cache_cleanup_removes_plain_build_lib_and_nested_egg_info(package_repo):
    package = package_repo / "engine/termin-input"
    build_lib = package / "build/lib"
    (build_lib / "example").mkdir(parents=True)
    (build_lib / "example/removed.py").touch()
    egg_info = package / "python/example.egg-info"
    egg_info.mkdir(parents=True)
    (egg_info / "SOURCES.txt").touch()

    sdk_build_support._clear_python_package_build_caches(package_repo)

    assert not build_lib.exists()
    assert not egg_info.exists()


@pytest.mark.parametrize("offline", [False, True])
@pytest.mark.parametrize("cache", ["missing", "valid", "stale"])
def test_external_runtime_wheels_are_built_from_exact_lock(tmp_path, monkeypatch, offline, cache):
    if offline:
        monkeypatch.setenv("TERMIN_PYTHON_RUNTIME_OFFLINE", "1")
    else:
        monkeypatch.delenv("TERMIN_PYTHON_RUNTIME_OFFLINE", raising=False)
    repo_root = tmp_path / "repo"
    lock_path = repo_root / sdk_runtime_metadata.RUNTIME_LOCK_RELATIVE
    lock_path.parent.mkdir(parents=True)
    lock_path.write_text("numpy==2.2.6\nwatchdog==6.0.0\n", encoding="utf-8")
    wheel_dir = repo_root / "build" / "python-runtime" / "external-wheels"
    commands = _record_commands(monkeypatch, sdk_wheel_pipeline)
    monkeypatch.setattr(sdk_wheel_pipeline, "_active_sdk_profile", lambda _root: FULL_SDK_PROFILE)
    monkeypatch.setattr(sdk_wheel_pipeline, "_python_version_and_paths", lambda _python: LINUX_PYTHON)
    monkeypatch.setattr(sdk_wheel_pipeline, "supported_wheel_tags", lambda _python: {"py3-none-any"})
    validated = []

    def validate(directory, lock, **_kwargs):
        validated.append((directory, lock))
        if directory == wheel_dir and cache != "valid":
            raise sdk_wheel_pipeline.WheelhouseError("wheelhouse incompatible with lock")

    monkeypatch.setattr(sdk_wheel_pipeline, "validate_locked_wheelhouse", validate)

    if cache != "missing":
        wheel_dir.mkdir(parents=True)
        (wheel_dir / "cached.whl").touch()
    result = sdk_wheel_pipeline._prepare_external_runtime_wheels(repo_root, wheel_dir, Path("python"))

    assert result == int(offline and cache != "valid")
    expected = {"numpy": ("numpy", "2.2.6"), "watchdog": ("watchdog", "6.0.0")}
    if offline or cache == "valid":
        assert commands == []
        assert validated == [(wheel_dir, expected)]
        return
    [command] = commands
    assert command[:4] == ["python", "-m", "pip", "wheel"]
    assert "--no-build-isolation" in command
    assert "--no-deps" in command
    assert command[command.index("-r") + 1] == str(lock_path)
    prepared = Path(command[command.index("--wheel-dir") + 1])
    initial = [(wheel_dir, expected)] if cache == "stale" else []
    assert validated == initial + [(prepared, expected)]
    assert prepared.parent.parent == wheel_dir.parent


@pytest.fixture
def build_requirements(tmp_path, monkeypatch):
    monkeypatch.delenv("TERMIN_PYTHON_BUILD_ENV", raising=False)
    requirements = tmp_path / sdk_build_support.SDK_BUILD_REQUIREMENTS_RELATIVE
    requirements.parent.mkdir(parents=True)
    requirements.write_text("pip==26.1.2\nsetuptools==83.0.0\n", encoding="utf-8")
    return requirements


@pytest.mark.parametrize("missing_pip", [False, True], ids=["ready", "repair-pip"])
def test_sdk_python_build_environment_uses_pinned_tools(tmp_path, monkeypatch, build_requirements, missing_pip):
    environment = tmp_path / "build/python-runtime/build-env"
    python = environment / "bin/python"
    python.parent.mkdir(parents=True)
    python.touch()
    commands = _record_commands(monkeypatch, sdk_build_support)
    errors = iter(["No module named pip", None] if missing_pip else [None])
    monkeypatch.setattr(sdk_build_support, "_is_windows", lambda: False)
    monkeypatch.setattr(sdk_build_support, "_python_version_and_paths", lambda _python: LINUX_PYTHON)
    monkeypatch.setattr(sdk_build_support, "_python_pip_error", lambda _python: next(errors))

    assert sdk_build_support._ensure_sdk_python_build_environment(tmp_path, base_python=Path("python")) == python
    prefix = [str(python), "-I", "-m"]
    expected = []
    if missing_pip:
        expected.append([*prefix, "ensurepip", "--upgrade", "--default-pip"])
    expected.append([*prefix, "pip", "install", "--upgrade", "--no-deps", "-r", str(build_requirements)])
    assert commands == expected
    assert (environment / "python-sdk-build-requirements.txt").read_bytes() == build_requirements.read_bytes()


def test_windows_build_environment_accepts_versioned_base_executable_alias(
    tmp_path, monkeypatch, build_requirements,
):
    environment = tmp_path / "build/python-runtime/build-env"
    build_python = environment / "Scripts/python.exe"
    build_python.parent.mkdir(parents=True)
    build_python.touch()
    (environment / "python-sdk-build-requirements.txt").write_bytes(build_requirements.read_bytes())
    runtime_root = tmp_path / "runtime"
    runtime_root.mkdir()
    python_alias = runtime_root / "python.exe"
    canonical_python = runtime_root / "python3.14t.exe"
    python_alias.touch()
    canonical_python.touch()

    monkeypatch.setattr(sdk_build_support, "_is_windows", lambda: True)
    monkeypatch.setattr(
        sdk_build_support,
        "_python_version_and_paths",
        lambda python: {
            **WINDOWS_PYTHON,
            "base_prefix": str(runtime_root),
            "base_executable": str(canonical_python if Path(python) == build_python else python_alias),
        },
    )
    commands = _record_commands(monkeypatch, sdk_build_support)
    monkeypatch.setattr(sdk_build_support, "_python_pip_error", lambda _python: None)

    result = sdk_build_support._ensure_sdk_python_build_environment(
        tmp_path,
        base_python=python_alias,
    )

    assert result == build_python
    assert commands == []


def _install_editable(repo):
    return sdk_package_install.install_pip_packages(
        repo_root=repo,
        sdk_prefix=repo / "sdk",
        build_dir=repo / "build/Release",
        target_dir=None,
        editable=True,
        force=False,
    )


def test_editable_install_cleans_legacy_bindings_and_installs_sequentially(package_repo, monkeypatch):
    source = package_repo / "editor/termin-app/termin"
    source.mkdir()
    stale = source / "_native.cp312-win_amd64.pyd"
    current = source / "_editor_native.cp312-win_amd64.pyd"
    stale.touch()
    current.touch()
    commands = _record_commands(monkeypatch, sdk_package_install)

    assert _install_editable(package_repo) == 0
    assert not stale.exists()
    assert current.is_file()
    for command, path in zip(commands, ("engine/termin-input", "editor/termin-app"), strict=True):
        assert command[:4] == ["python", "-m", "pip", "install"]
        assert "--no-build-isolation" in command
        assert "--no-deps" in command
        assert command[command.index("-e") + 1] == str(package_repo / path)


def test_editable_install_failure_reports_windows_native_lock_context(package_repo, monkeypatch, capsys):
    native = package_repo / "engine/termin-input/python/termin/input/_input_native.cp310-win_amd64.pyd"
    native.parent.mkdir(parents=True)
    native.touch()
    commands = _record_commands(monkeypatch, sdk_package_install, returncode=1)
    monkeypatch.setattr(sdk_package_install, "_is_windows", lambda: True)
    monkeypatch.setattr(
        sdk_package_install,
        "_windows_module_users",
        lambda module_name: [f"python.exe 123 Console 1 100 K {module_name}"],
    )
    monkeypatch.setattr(
        sdk_package_install, "_windows_python_processes", lambda: ["python.exe 123 Console 1 100 K"],
    )

    assert _install_editable(package_repo) == 1
    assert len(commands) == 1
    error = capsys.readouterr().err
    assert "pip install failed for termin-input (1/2)" in error
    assert "Python package sync stopped" in error
    assert str(native) in error
    assert "python.exe 123" in error
    assert "task install:packages -- --editable --force" in error


@pytest.mark.parametrize("is_windows", [False, True], ids=["linux", "windows"])
def test_sdk_python_install_repairs_runtime_builds_wheels_and_installs_offline(tmp_path, monkeypatch, is_windows):
    repo_root = tmp_path / "repo"
    sdk_prefix = repo_root / "sdk"
    build_dir = repo_root / "build/Release"
    (build_dir / "bin").mkdir(parents=True)
    bundled = sdk_prefix / ("python/Lib" if is_windows else "lib/python3.14t")
    site_packages = bundled / "site-packages"
    existing = site_packages / "example" / ("_example_native.pyd" if is_windows else "_example_native.so")
    existing.parent.mkdir(parents=True)
    existing.write_bytes(b"installed")
    (bundled / "ensurepip").mkdir()

    host = tmp_path / "host"
    (host / "stdlib/ensurepip").mkdir(parents=True)
    (host / "stdlib/os.py").touch()
    (host / "lib").mkdir()
    if is_windows:
        (host / "lib/python314t.lib").write_bytes(b"import")
        info = {**WINDOWS_PYTHON, "ldlibrary": "python314t.dll"}
    else:
        config = bundled / "config-3.14t-x86_64-linux-gnu"
        config.mkdir()
        (config / "libpython3.14t.a").touch()
        (host / "lib/libpython3.14t.so.1.0").write_bytes(b"shared")
        info = LINUX_PYTHON.copy()
    info.update(stdlib=str(host / "stdlib"), libdir=str(host / "lib"), base_prefix=str(host))
    for module in (sdk_python_install, sdk_bundled_python, sdk_python_layout):
        monkeypatch.setattr(module, "_is_windows", lambda: is_windows)
    for module in (sdk_python_install, sdk_bundled_python):
        monkeypatch.setattr(module, "_python_version_and_paths", lambda _python: info)

    lock = repo_root / FULL_SDK_PROFILE.runtime_lock
    lock.parent.mkdir(parents=True)
    lock.write_text("numpy==2.2.6\n", encoding="utf-8")
    wheel_root = tmp_path / "wheels"
    monkeypatch.setenv("TERMIN_PYTHON_RUNTIME_BUILD_DIR", str(wheel_root))
    wheel = wheel_root / "termin-wheels/example-1.0-py3-none-any.whl"
    calls = []

    def prepare(root, wheels, python):
        assert (root, wheels, python) == (repo_root, wheel_root / "external-wheels", Path("build-python"))
        calls.append("external")
        return 0

    def build(*, wheel_dir, **_kwargs):
        assert existing.read_bytes() == b"installed"
        wheel_dir.mkdir(parents=True)
        (wheel_dir / wheel.name).touch()
        calls.append("build")
        return 0

    def install(command, **_kwargs):
        assert not existing.exists()
        assert command[:4] == ["build-python", "-m", "pip", "install"]
        assert "--no-index" in command and "--no-deps" in command
        assert command[command.index("--target") + 1] == str(site_packages)
        assert command[command.index("--find-links") + 1] == str(wheel_root / "external-wheels")
        assert command[command.index("-r") + 1] == str(lock)
        assert str(wheel) in command
        calls.append("install")
        return 0

    def manifest(*args, **_kwargs):
        assert args == (repo_root, sdk_prefix, site_packages)
        calls.append("manifest")

    monkeypatch.setattr(sdk_python_install, "_active_sdk_profile", lambda _root: FULL_SDK_PROFILE)
    monkeypatch.setattr(sdk_python_install, "_sdk_packages", lambda _root: [])
    monkeypatch.setattr(sdk_python_install, "_sdk_application_payloads", lambda _root: [])
    monkeypatch.setattr(sdk_python_install, "_installed_core_input", lambda *_args, **_kwargs: None)
    monkeypatch.setattr(sdk_python_install, "ensure_bundled_python_cli", lambda *_args, **_kwargs: None)
    monkeypatch.setattr(
        sdk_python_install, "_ensure_sdk_python_build_environment", lambda _root, **_kwargs: Path("build-python"),
    )
    monkeypatch.setattr(sdk_python_install, "_prepare_external_runtime_wheels", prepare)
    monkeypatch.setattr(sdk_python_install, "_build_local_package_wheels", build)
    monkeypatch.setattr(sdk_python_install, "supported_wheel_tags", lambda _python: {"py3-none-any"})
    monkeypatch.setattr(sdk_python_install, "validate_locked_wheelhouse", lambda *_args, **_kwargs: None)
    monkeypatch.setattr(sdk_python_install, "_composed_sdk_wheel_count", lambda _root, **_kwargs: 1)
    monkeypatch.setattr(sdk_python_install, "validate_local_wheel_artifact_set", lambda *_args, **_kwargs: None)
    monkeypatch.setattr(sdk_python_install, "_run", install)
    monkeypatch.setattr(sdk_python_install, "install_application_payloads", lambda **_kwargs: None)
    monkeypatch.setattr(sdk_python_install, "write_python_runtime_manifest", manifest)

    result = sdk_python_install.install_python_packages(
        repo_root=repo_root, sdk_prefix=sdk_prefix, build_dir=build_dir, python_executable=Path("python"),
    )

    assert result == 0
    assert calls == ["external", "build", "install", "manifest"]
    if not is_windows:
        assert (sdk_prefix / "lib/libpython3.14t.so.1.0").read_bytes() == b"shared"
        assert not config.exists()


def test_install_packages_rejects_unknown_options(capsys):
    result = sdk.main(
        [
            "--repo-root",
            str(sdk.repo_root_from(Path(__file__))),
            "install-packages",
            "--unknown-option",
        ]
    )

    captured = capsys.readouterr()
    assert result == 1
    assert "unknown install-packages option" in captured.err
