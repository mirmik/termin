"""Keep authored and linear colors distinct at first-party API boundaries."""

from pathlib import Path
import re


ROOT = Path(__file__).resolve().parents[3]
PACKAGES = (
    "core/termin-base", "editor/termin-app", "engine/termin-components",
    "engine/termin-engine", "engine/termin-render", "engine/termin-render-passes",
    "graphics/tcplot", "graphics/termin-graphics", "graphics/termin-gui-native",
    "graphics/termin-materials", "graphics/termin-mesh", "graphics/termin-visual-scene",
    "physics/termin-navmesh", "platform/termin-web-core", "termin-csharp",
)
SKIP = {".agents", ".codex", ".git", "build", "docs", "Generated", "sdk", "thirdparty", "termin-thirdparty"}
SOURCE = {".c", ".cc", ".cpp", ".cs", ".h", ".hpp", ".py", ".pyi"}
AMBIGUOUS_COLOR = re.compile(
    r"\b(?:Color4f?|VisualColor4f|tc_ui_color|tc_material(?:_phase)?_(?:get|set)_color)\b"
    r"|\b(?:class|struct|using|typedef)\s+Color\b|^Color\s*=",
    re.MULTILINE,
)
SHADER_COLOR = re.compile(r"@property\s+Color\b")
MATERIAL_COLOR = re.compile(r"\b(?:phase|material|mat)\.set_color\s*\(")


def _sources():
    for package in PACKAGES:
        for directory, dirs, names in (ROOT / package).walk():
            dirs[:] = [name for name in dirs if name not in SKIP]
            for name in names:
                path = directory / name
                if path.suffix in SOURCE and path != Path(__file__):
                    yield path.relative_to(ROOT).as_posix(), path.read_text(encoding="utf-8")


def test_color_apis_require_explicit_srgb_or_linear_types():
    findings = []
    for path, source in _sources():
        match = AMBIGUOUS_COLOR.search(source)
        if path != "graphics/termin-materials/tests/test_shader_parser.py":
            match = match or SHADER_COLOR.search(source)
        if path.startswith(("graphics/termin-materials/python/", "graphics/termin-materials/src/")):
            match = match or MATERIAL_COLOR.search(source)
        if path == "graphics/termin-graphics/include/tgfx/tgfx_material_handle.hpp":
            match = match or re.search(r"\bvoid\s+set_color\s*\(", source)
        if match:
            line = source.count("\n", 0, match.start()) + 1
            findings.append(f"{path}:{line} {match.group()}")
    assert not findings, "\n".join(findings)
