"""The stage directory must point at compiled names and real shader source lines."""

from html import unescape
import importlib.util
import json
from pathlib import Path
import re
from types import SimpleNamespace

import pytest


ROOT = Path(__file__).resolve().parents[2]
SPEC = importlib.util.spec_from_file_location("docs_shaders", ROOT / "scripts/build/docs_shaders.py")
shaders = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(shaders)


def test_stage_directory_matches_the_engine_catalog_and_all_targets():
    path = "render/stages.md"
    source = (ROOT / "docs" / path).read_text(encoding="utf-8")
    page = SimpleNamespace(file=SimpleNamespace(src_uri=path))
    result = shaders.on_page_markdown(source, page=page, config=None, files=None)
    assert shaders.MARKER not in result
    assert set(re.findall(r'<option value="(\w+)">', source)) == {
        "vulkan", "opengl", "opengl330", "webgpu", "webgl2", "d3d11",
    }
    programs = json.loads(shaders.CATALOG.read_bytes())["shaders"]
    expected = {}
    for program in programs:
        if program["language"] == "glsl":
            continue
        uuid = program["uuid"]
        if "program" in program:
            assert program["program"]["path"] in result
        for stage, item in program.get("artifact_stages", program.get("stages")).items():
            expected[uuid, stage] = item
    entries = re.findall(r'## ([\w.-]+) \{#\1\}(.*?)</section>', result, re.DOTALL)
    assert len(entries) == len({uuid for uuid, _ in expected})
    for uuid, part in entries:
        for stage, row in re.findall(r'data-kind="(\w+)">(.*?)</div>', part, re.DOTALL):
            item = expected.pop((uuid, stage))
            assert f'<code>{item["entry"]}</code>' in row
            file = shaders.SOURCES / item["path"]
            url = re.search(r'<a href="([^"]+)">', row)[1]
            path, _, line = url.partition("#L")
            assert path.endswith("/" + file.relative_to(ROOT).as_posix())
            if line:
                text = file.read_text(encoding="utf-8").splitlines()[int(line) - 1]
                assert item["entry"] in text
            names = json.loads(unescape(re.search(r'data-paths="([^"]+)"', row)[1]))
            assert set(names) == set(re.findall(r'<option value="(\w+)">', source))
            suffix = {"vertex": "vert", "fragment": "frag", "geometry": "geom", "compute": "comp"}[stage]
            assert names["vulkan"] == f"shaders/vulkan/{uuid}.{suffix}.spv"
            assert names["webgpu"] == f"shaders/webgpu/{uuid}.{suffix}.wgsl"
            win = {"vertex": "vs", "fragment": "ps", "geometry": "gs", "compute": "cs"}[stage]
            assert names["d3d11"] == f"shaders/d3d11/{uuid}.{win}.cso"
    assert not expected


def test_directory_rejects_missing_sources_and_duplicate_entries():
    item = json.loads(shaders.CATALOG.read_bytes())["shaders"][0]
    with pytest.raises(ValueError, match="duplicate shader uuid"):
        shaders.directory({"shaders": [item, item]})
    with pytest.raises(ValueError, match="Unknown built-in shader source"):
        shaders.source_link("../outside.slang")


def test_function_references_are_not_guessed_when_ambiguous():
    link = shaders.source_link("termin-engine-screen-line.slang", "vs_cap_main")
    assert re.search(r"screen-line\.slang#L\d+", link)
    assert "#L" not in shaders.source_link("termin-engine-screen-line.slang", "missing_entry")
