"""Build the reader's stage directory with the SDK compiler's catalogue rules."""

from __future__ import annotations

from html import escape
import json
from pathlib import Path
import re
import runpy
from urllib.parse import quote


ROOT = Path(__file__).resolve().parents[2]
GRAPHICS = ROOT / "graphics/termin-graphics"
SOURCES = GRAPHICS / "resources/builtin_shaders"
CATALOG = SOURCES / "engine-shader-catalog.json"
COMPILER = GRAPHICS / "cmake/compile_builtin_shader_artifacts.py"
MARKER = "<!-- builtin shader stages -->"
STAGES = {"vertex": "Вершинная", "fragment": "Фрагментная", "geometry": "Геометрическая", "compute": "Вычислительная"}


def source_link(path: str, entry: str = "") -> str:
    file = SOURCES / path
    if not file.resolve().is_relative_to(SOURCES.resolve()) or not file.is_file():
        raise ValueError(f"Unknown built-in shader source {path}")
    address = "https://github.com/mirmik/termin/blob/master/" + quote(file.relative_to(ROOT).as_posix())
    if entry:
        # Keep the file link if a macro or multiple occurrences make the line ambiguous.
        name = re.compile(r"\b" + re.escape(entry) + r"\s*\(")
        lines = [i for i, line in enumerate(file.read_text(encoding="utf-8").splitlines(), 1) if name.search(line)]
        if len(lines) == 1:
            address += f"#L{lines[0]}"
    return f'<a href="{address}"><code>{escape(path)}</code></a>'


def directory(catalog: dict) -> str:
    compiler = runpy.run_path(str(COMPILER))
    errors = compiler["validate_catalog"](catalog, SOURCES)
    if errors:
        raise ValueError(f"{CATALOG}: " + "\n".join(errors))
    targets = compiler["TARGET_EXTENSIONS"]
    parts = []
    for shader in sorted(catalog["shaders"], key=lambda item: item["uuid"]):
        uuid = shader["uuid"]
        language, stages = compiler["shader_artifact_source"](shader)
        if language != "slang":
            continue
        parts.append(f'<section class="stage-program" markdown="1">\n\n## {uuid} {{#{uuid}}}\n')
        description = escape(shader["name"])
        if "program" in shader:
            description += " · " + source_link(shader["program"]["path"])
        parts.append(f'<p class="stage-name">{description}</p>')
        for stage, spec in stages.items():
            paths = {
                target: f'shaders/{target}/' + compiler["artifact_name"](uuid, target, stage)
                for target in targets
            }
            encoded = escape(json.dumps(paths, separators=(",", ":")), quote=True)
            parts.append(
                f'<div class="stage-item" data-kind="{stage}">'
                f'<p><span>{STAGES[stage]}</span> <code>{escape(spec["entry"])}</code> '
                f'{source_link(spec["path"], spec["entry"])}</p>'
                f'<code class="stage-path" data-paths="{encoded}">{paths["vulkan"]}</code></div>'
            )
        extra = sorted(set(shader.get("runtime_sources", [])) - {s["path"] for s in stages.values()})
        if extra:
            parts.append('<p class="stage-extra">В комплекте также ' +
                         ", ".join(source_link(name) for name in extra) + "</p>")
        parts.append("</section>\n")
    return "\n\n".join(parts)


def on_page_markdown(markdown, *, page, config, files):
    if page.file.src_uri != "render/stages.md":
        return markdown
    if markdown.count(MARKER) != 1:
        raise ValueError(f"{page.file.src_uri} needs one stage directory")
    return markdown.replace(MARKER, directory(json.loads(CATALOG.read_bytes())))
