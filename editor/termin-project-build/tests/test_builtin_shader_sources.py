"""Source and installed exporters must not mix two built-in shader trees."""

import importlib.util
import json
from pathlib import Path
import shutil

import pytest

from termin.project_build.runtime_package import builtin_shader_catalog


def _load_module(base: Path):
    path = base / "termin/project_build/runtime_package/builtin_shader_catalog.py"
    path.parent.mkdir(parents=True)
    shutil.copyfile(builtin_shader_catalog.__file__, path)
    spec = importlib.util.spec_from_file_location("isolated_builtin_shader_catalog", path)
    assert spec is not None and spec.loader is not None
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def _write_catalog(root: Path, label: str):
    root.mkdir(parents=True)
    catalog = {"version": 1, "shaders": [{"uuid": "signal", "name": label}]}
    (root / "engine-shader-catalog.json").write_text(json.dumps(catalog), encoding="utf-8")
    (root / "signal.slang").write_text(label, encoding="utf-8")


@pytest.fixture
def checkout(tmp_path, monkeypatch):
    root = tmp_path / "Два каталога"
    sources = root / "graphics/termin-graphics/resources/builtin_shaders"
    sdk = root / "sdk"
    installed = sdk / "share/termin/builtin_shaders"
    _write_catalog(sources, "checkout")
    _write_catalog(installed, "installed")
    monkeypatch.setenv("TERMIN_SDK", str(sdk))
    return root, sources, installed


def test_exporter_loaded_from_checkout_reads_graphics_sources(checkout):
    root, sources, _ = checkout
    module = _load_module(root / "editor/termin-project-build/python")
    assert module.builtin_shader_catalog_path().parent == sources
    assert module.builtin_shader_catalog_entry("signal")["name"] == "checkout"
    assert module.builtin_shader_source("signal.slang") == "checkout"


def test_installed_exporter_inside_checkout_uses_installed_catalog(checkout):
    root, _, installed = checkout
    module = _load_module(root / "sdk/lib/python3.14t/site-packages")
    assert module.builtin_shader_catalog_path().parent == installed
    assert module.builtin_shader_catalog_entry("signal")["name"] == "installed"
    assert module.builtin_shader_source("signal.slang") == "installed"


def test_missing_stage_cannot_be_substituted_from_another_sdk(checkout):
    root, sources, _ = checkout
    (sources / "signal.slang").unlink()
    module = _load_module(root / "editor/termin-project-build/python")
    with pytest.raises(FileNotFoundError) as caught:
        module.builtin_shader_source("signal.slang")
    assert Path(caught.value.filename) == sources / "signal.slang"
