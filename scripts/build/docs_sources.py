"""Build the portable edition. Only referenced, tracked files enter the snapshot."""

from __future__ import annotations

import base64
from collections import defaultdict
from functools import lru_cache
from html import escape, unescape
import json
from pathlib import Path
import posixpath
import re
import stat
import subprocess
import sys
import unicodedata
from urllib.parse import quote, unquote, urlsplit
from zipfile import ZIP_DEFLATED, ZipFile


ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts/build"))
from docs_links import Publication, local_link


def source_page(path: str) -> str:
    return f"sources/{path}.html" if path else "sources/index.html"


def regular_files(repo: Path) -> set[str]:
    listing = subprocess.check_output(["git", "ls-files", "-s", "-z"], cwd=repo)
    files = set()
    for entry in listing.split(b"\0"):
        if not entry:
            continue
        meta, name = entry.split(b"\t", 1)
        mode, _, stage = meta.split()
        if mode in {b"100644", b"100755"} and stage == b"0":
            files.add(name.decode("utf-8"))
    return files


@lru_cache(maxsize=None)
def lexer(name: str):
    from pygments.lexers import get_lexer_by_name

    return get_lexer_by_name(name, stripnl=False, ensurenl=False)


LANGUAGES = {
    ".h": "cpp", ".hpp": "cpp", ".c": "c", ".cpp": "cpp", ".cs": "csharp",
    ".py": "python", ".js": "javascript", ".mjs": "javascript", ".sh": "bash",
    ".ps1": "powershell", ".json": "json", ".yml": "yaml", ".toml": "toml",
    ".scene": "json", ".cmake": "cmake", ".xml": "xml", ".slang": "hlsl",
}


def source_html(path: str, data: bytes, anchors: set[str]) -> str:
    from pygments import highlight
    from pygments.formatters import HtmlFormatter

    file = Path(path)
    if b"\0" in data:
        if anchors:
            raise ValueError(f"{path}: unexpected line references for a binary file")
        uri = "data:application/octet-stream;base64," + base64.b64encode(data).decode("ascii")
        return (f'<p>Двоичный файл, {len(data)} байт.</p>'
                f'<a download="{escape(file.name)}" href="{uri}">Сохранить файл</a>')

    content = data.decode("utf-8-sig").replace("\r\n", "\n").replace("\r", "\n")
    language = "cmake" if file.name == "CMakeLists.txt" else LANGUAGES.get(file.suffix, "text")
    markup = highlight(content, lexer(language), HtmlFormatter(nowrap=True))
    # A lexer must never change the sample. Pygments adds a final newline.
    if unescape(re.sub(r"<[^>]+>", "", markup)).removesuffix("\n") != content.removesuffix("\n"):
        raise ValueError(f"{path}: highlighting changed the source")
    lines = markup.removesuffix("\n").split("\n") if content else []
    aliases = {}
    if file.suffix == ".md":
        # Links to a repository README can address a heading instead of a line.
        for number, line in enumerate(content.split("\n"), 1):
            if match := re.match(r"^#{1,6}\s+(.+)", line):
                slug = re.sub(r"[^\w -]", "", match[1].strip().lower()).replace(" ", "-")
                if slug in anchors and slug not in aliases.values():
                    aliases[number] = slug
    for anchor in anchors:
        if anchor not in aliases.values() and not (
            re.fullmatch(r"L[1-9]\d*", anchor) and int(anchor[1:]) <= len(lines)
        ):
            raise ValueError(f"Unknown source line or heading {path}#{anchor}")
    extra = {i: f' id="{escape(slug)}"' for i, slug in aliases.items()}
    rows = "".join(
        f'<span id="L{i}" class="row"><a{extra.get(i, "")} href="#L{i}" aria-label="{i}"></a>{line}</span>'
        for i, line in enumerate(lines, 1)
    )
    return ('<label><input id="wrap" type="checkbox" checked> Переносить длинные строки</label>'
            f'<pre class="code"><code>{rows}</code></pre>')


class Sources:
    def __init__(self, repo: Path):
        self.repo = repo.resolve()
        self.tracked = regular_files(self.repo)
        self.files: set[str] = set()
        self.directories: set[str] = set()
        self.parents: dict[str, set[str]] = defaultdict(set)
        self.mentions: dict[str, dict[str, str]] = defaultdict(dict)
        self.anchors: dict[str, set[str]] = defaultdict(set)
        self.head = subprocess.check_output(
            ["git", "rev-parse", "--short", "HEAD"], cwd=repo, text=True,
        ).strip()

    def add(self, name: str, kind: str, page: str, section: str = "", anchor: str = "") -> None:
        name = name.rstrip("/")
        if not name or posixpath.normpath(name) != name or name.startswith(("/", "../")) or name in {".", ".."}:
            raise ValueError(f"Invalid source path {name!r}")
        if kind == "tree":
            self.directories.add(name)
        else:
            self.files.add(name)
        if page:
            self.mentions[name].setdefault(page, section)
        if anchor:
            self.anchors[name].add(unquote(anchor))

    def include_graph(self, graph: dict) -> None:
        for node in graph["nodes"]:
            self.add(node["path"], "tree", "library-dependencies.html?module=" + node["id"])
        for edge in graph["edges"]:
            for key, path in edge["proof"].items():
                if key != "namespace":
                    name, _, line = path.partition("#")
                    self.add(name, "blob", "library-dependencies.html?module=" + edge["source"], anchor=line)

    def collect(self) -> None:
        for folder in self.directories:
            readme = f"{folder}/README.md"
            if readme in self.tracked:
                self.files.add(readme)
            if not (self.repo / folder).is_dir():
                raise ValueError(f"Missing directory: {folder}")
        if "LICENSE" in self.tracked:
            self.files.add("LICENSE")
        for path in sorted(self.files | self.directories):
            source = self.repo / path
            if path in self.files and (path not in self.tracked or source.resolve() != source or not source.is_file()):
                raise ValueError(f"Not a regular Git-tracked source file: {path}")
            if path in self.directories:
                self.parents.setdefault(path, set())
            while path:
                parent = posixpath.dirname(path)
                self.parents[parent].add(path)
                path = parent

    def render(self, book: Publication, path: str) -> None:
        target = source_page(path)
        file = book.root / target
        file.parent.mkdir(parents=True, exist_ok=True)

        def link(to: str, label: str, fragment: str = "") -> str:
            url = urlsplit(to)
            href = local_link(target, url.path, url.query, fragment)
            return f'<a href="{escape(href)}">{escape(label)}</a>'

        title = posixpath.basename(path) or "Исходники Termin"
        trail = [link("index.html", "Справочник")]
        if path:
            trail.append(link(source_page(""), "Исходники"))
            folder = ""
            for part in path.split("/")[:-1]:
                folder = posixpath.join(folder, part)
                trail.append(link(source_page(folder), part))
            trail.append(f'<a href="#start" class="current">{escape(title)}</a>')
        mentions = []
        for page, section in sorted(self.mentions[path].items()):
            label = book.titles.get(page)
            if page.startswith("library-dependencies.html?module="):
                label = "Схема зависимостей · " + page.split("=", 1)[1]
            mentions.append(link(page, label or page, section))
        uses = ""
        if mentions:
            links = " · ".join(mentions)
            if len(mentions) > 3:
                uses = f'<details><summary>Где упоминается этот путь ({len(mentions)})</summary>{links}</details>'
            else:
                uses = f'<p class="mentions">{links}</p>'
        tree = path not in self.files
        if tree:
            items = []
            for child in sorted(self.parents[path], key=lambda name: (name in self.files, name.casefold())):
                label = posixpath.basename(child) + ("" if child in self.files else "/")
                items.append("<li>" + link(source_page(child), label) + "</li>")
            listing = '<ul>' + "".join(items) + '</ul>' if items else '<p>Здесь нет отдельных файлов в подборке.</p>'
            body = ('<p>В справочнике собраны файлы, на которые ссылаются статьи и схема зависимостей, '
                    'а также описания пакетов. Полное дерево доступно на GitHub.</p>' + listing)
        else:
            body = source_html(path, (self.repo / path).read_bytes(), self.anchors[path])
        github = "https://github.com/mirmik/termin"
        if path:
            github += ("/tree/master/" if tree else "/blob/master/") + quote(path)
        css = local_link(target, "sources/style.css")
        file.write_text(f"""<!doctype html>
<html lang="ru">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>{escape(path or title)} · Termin</title>
<link rel="stylesheet" href="{css}">
</head>
<body id="start">
<nav aria-label="Путь">{' / '.join(trail)}</nav>
<main>
<h1>{escape(title)}</h1>
<p class="version">Рабочая копия на основе <code>{escape(self.head)}</code> · <a href="{github}">На GitHub</a></p>
{uses}
{body}
</main>
</body>
</html>
""", encoding="utf-8")

    def build(self, book: Publication) -> None:
        from pygments.formatters import HtmlFormatter

        self.collect()
        print(f"Preparing {len(self.files)} source files and {len(self.parents)} directories", flush=True)
        for path in sorted(self.files | self.parents.keys()):
            self.render(book, path)
        light = HtmlFormatter(style="friendly").get_style_defs(".code")
        dark = HtmlFormatter(style="native").get_style_defs(".code")
        css = (ROOT / "build-system/docs-sources.css").read_text(encoding="utf-8")
        (book.root / "sources/style.css").write_text(
            light + "\n@media (prefers-color-scheme: dark) {\n" + dark + "\n}\n" + css, encoding="utf-8",
        )


def validate_members(archive: ZipFile) -> None:
    """Check all names before unpacking, including conflicting directory prefixes."""
    seen: dict[str, tuple[str, bool]] = {}
    for member in archive.infolist():
        name = member.orig_filename
        parts = name.split("/")
        if (len(parts) < 2 or parts[0] != "Termin" or name != member.filename
                or stat.S_IFMT(member.external_attr >> 16) not in {0, stat.S_IFREG}):
            raise ValueError(f"Expected a regular file below Termin/: {name!r}")
        for i, part in enumerate(parts):
            if (not part or part.endswith((" ", ".")) or re.search(r'[<>:"\\|?*\x00-\x1f]', part)
                    or re.fullmatch(r"(?i)aux|con|prn|nul|com[1-9]|lpt[1-9]", part.split(".")[0])):
                raise ValueError(f"Non-portable path in Termin.zip: {name!r}")
            if part == "__pycache__" or part.endswith((".pyc", ".pyo")):
                raise ValueError(f"Python cache in Termin.zip: {name!r}")
            path = "/".join(parts[:i + 1])
            key = unicodedata.normalize("NFC", path).casefold()
            folder = i < len(parts) - 1
            if key in seen and (not folder or seen[key] != (path, True)):
                raise ValueError(f"Archive paths collide: {seen[key][0]!r}, {name!r}")
            seen[key] = (path, folder)


def archive(root: Path) -> None:
    target = root / "Termin.zip"
    members = sorted(p for p in root.rglob("*") if p.is_file())
    with ZipFile(target, "x", ZIP_DEFLATED, compresslevel=6) as output:
        for path in members:
            output.write(path, "Termin/" + path.relative_to(root).as_posix())
    with ZipFile(target) as output:
        validate_members(output)
        for path in members:
            name = "Termin/" + path.relative_to(root).as_posix()
            if output.read(name) != path.read_bytes():
                raise ValueError(f"Archive differs from the handbook: {name}")
    print(f"Verified {len(members)} files in Termin.zip ({target.stat().st_size:,} bytes)")


def main(root: Path, sites: list[str]) -> None:
    sources = Sources(ROOT)
    book = Publication(root, ROOT, sources)
    book.assemble(sites)
    data = (root / "library-dependencies.js").read_text(encoding="utf-8")
    sources.include_graph(json.loads(data.split("const terminModuleMap = ", 1)[1].strip().removesuffix(";")))
    sources.build(book)
    archive(root)


if __name__ == "__main__":
    try:
        main(Path(sys.argv[1]), sys.argv[2:])
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        sys.exit(f"ERROR: {error}")
