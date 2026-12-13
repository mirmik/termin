"""Resolve cross-site links and verify the assembled handbook before installation."""

from __future__ import annotations

from collections import defaultdict
from html import escape, unescape
from html.parser import HTMLParser
import json
from pathlib import Path
import posixpath
import re
from urllib.parse import quote, unquote, urljoin, urlsplit, urlunsplit


PORTAL = "https://mirmik.github.io/termin/"
BASE = urlsplit(PORTAL)
REPOSITORY = re.compile(r"^/mirmik/termin/(blob|tree|edit)/(?:master|main)/(.+)$")
ATTRIBUTE = re.compile(r"""\s([\w:.-]+)\s*=\s*(?:"([^"]*)"|'([^']*)'|([^\s"'=<>]+))""")
CATALOGUE = "document.currentScript.catalogue="
BOOKMARKS = "build-system/docs-bookmarks.json"


def read_catalogue(file: Path) -> list[dict]:
    data = file.read_text(encoding="utf-8").strip()
    if not data.startswith(CATALOGUE) or not data.endswith(";"):
        raise ValueError(f"{file}: expected a search catalogue")
    return json.loads(data[len(CATALOGUE):-1])["pages"]


def local_link(page: str, target: str, query: str = "", fragment: str = "") -> str:
    relative = posixpath.relpath(target, posixpath.dirname(page))
    return urlunsplit(("", "", quote(relative), query, fragment))


class Document(HTMLParser):
    """Edit the original attribute spans only. Preserve scripts, SVG and code examples."""

    def __init__(self, book: Publication, page: str):
        super().__init__(convert_charrefs=False)
        self.book = book
        self.page = page
        self.urls: dict[tuple[str, str, bool], str] = {}
        self.section = ""
        self.changes: list[tuple[int, int, str]] = []
        self.headings: dict[str, int] = {}

    def process(self) -> None:
        source = self.book.root / self.page
        text = source.read_text(encoding="utf-8")
        self.starts = [0, *(m.end() for m in re.finditer("\n", text))]
        self.feed(text)
        self.close()
        self.restore_bookmarks()
        if self.changes:
            chunks = []
            at = 0
            for start, end, value in sorted(self.changes):
                chunks.extend((text[at:start], value))
                at = end
            chunks.append(text[at:])
            source.write_text("".join(chunks), encoding="utf-8")
        self.book.links += len({key[0] for key in self.urls})

    def restore_bookmarks(self) -> None:
        # An old #_5 belongs to the original heading even if another section
        # has since been inserted before it. Never recalculate it from order.
        used = self.book.ids[self.page]
        for old, heading in self.book.bookmarks.get(self.page, {}).items():
            if old in used:
                self.book.errors[f"bookmark already in use {self.page}#{old}"] = BOOKMARKS
            elif heading not in self.headings:
                self.book.errors[f"missing bookmark heading {self.page}#{heading}"] = BOOKMARKS
            else:
                pos = self.headings[heading]
                self.changes.append((pos, pos, f'<span id="{escape(old, quote=True)}"></span>'))
                used.add(old)

    def handle_starttag(self, tag, attrs):
        if tag == "html" and self.book.sources:
            line, column = self.getpos()
            start = self.starts[line - 1] + column + len("<html")
            path = local_link(self.page, "sources")
            self.changes.append((start, start, f' data-termin-sources="{path}/"'))
        values = dict(attrs)
        anchor = values.get("id") or (tag == "a" and values.get("name"))
        if anchor:
            self.book.ids[self.page].add(anchor)
            if tag in {"h1", "h2", "h3", "h4", "h5", "h6"}:
                line, column = self.getpos()
                self.headings[anchor] = self.starts[line - 1] + column + len(self.get_starttag_text())
            if tag in {"h2", "h3", "h4"}:
                self.section = anchor
        if not (values.get("href") or values.get("src")):
            return

        for attr in ATTRIBUTE.finditer(self.get_starttag_text()):
            if attr[1].lower() not in ("href", "src"):
                continue
            field = attr.lastindex
            address = unescape(attr[field])
            if not address:
                continue
            section = self.section if self.book.sources and address.startswith("https://github.com/") else ""
            follow = tag in {"a", "area"} and attr[1].lower() == "href" and "download" not in values
            key = address, section, follow
            if key not in self.urls:
                self.urls[key] = self.book.resolve(self.page, address, section, follow=follow)
            changed = self.urls[key]
            # A hosted 404 is served at an unknown path and needs absolute URLs.
            if (address == changed or "canonical" in (values.get("rel") or "").split()
                    or (not self.book.sources and posixpath.basename(self.page) == "404.html")):
                continue
            line, column = self.getpos()
            offset = self.starts[line - 1] + column
            value = escape(changed, quote=True)
            if field == 4:
                value = '"' + value + '"'
            self.changes.append((offset + attr.start(field), offset + attr.end(field), value))


class Publication:
    def __init__(self, root: Path, repository: Path, sources=None):
        self.sources = sources
        self.titles: dict[str, str] = {}
        self.root = root
        self.repository = repository
        self.files = {p.relative_to(root).as_posix() for p in root.rglob("*") if p.is_file()}
        self.ids: dict[str, set[str]] = defaultdict(set)
        self.references: dict[tuple[str, str], str] = {}
        self.links = 0
        self.repo_links: set[tuple[str, str]] = set()
        self.navigation: dict[str, set[str]] = defaultdict(set)
        self.errors: dict[str, str] = {}
        self.bookmarks: dict[str, dict[str, str]] = {}

    def record(self, page: str, target: str, fragment: str) -> None:
        if target not in self.files:
            self.errors.setdefault("missing file " + target, page)
        elif fragment and target.endswith(".html"):
            self.references.setdefault((target, unquote(fragment)), page)

    def resolve(self, page: str, address: str, section: str = "", *, follow: bool = False) -> str:
        url = urlsplit(urljoin(PORTAL + quote(page), address))
        path = unquote(url.path)
        if self.sources and address.rstrip("/") == "https://github.com/mirmik/termin":
            return local_link(page, "sources/index.html")
        if url.hostname == "github.com" and (match := REPOSITORY.fullmatch(path)):
            self.repo_links.add((page, address))
            kind, name = match.groups()
            source = self.repository / name
            if ".." in name.split("/") or name.startswith("/") or not (
                source.is_dir() if kind == "tree" else source.is_file()
            ):
                self.errors.setdefault("missing repository path " + name, page)
            elif self.sources and kind != "edit":
                self.sources.add(name, kind, page, section, url.fragment)
                return local_link(page, f"sources/{name.rstrip('/')}.html", fragment=url.fragment)
            return address
        if url.netloc != BASE.netloc or not path.startswith(BASE.path):
            if not urlsplit(address).netloc and not urlsplit(address).scheme:
                self.errors.setdefault("link outside the portal " + address, page)
            return address
        target = posixpath.normpath(path.removeprefix(BASE.path))
        if target not in self.files:
            # Standalone HTML in the source tree can also link to a Markdown article.
            if target.endswith(".md"):
                target = target[:-3]
                if posixpath.basename(target) == "index":
                    target = posixpath.dirname(target)
            index = posixpath.normpath(posixpath.join(target, "index.html"))
            if index in self.files:
                target = index
        self.record(page, target, url.fragment)
        if follow and target.endswith(".html") and posixpath.basename(target) != "404.html":
            self.navigation[page].add(target)
        if address.startswith(("#", "?")):
            return address
        return local_link(page, target, url.query, url.fragment)

    def check_navigation(self, documents: list[str]) -> None:
        """Only actual links count. Search entries and links from a 404 are not routes."""
        reached = set()
        todo = ["index.html"]
        while todo:
            page = todo.pop()
            if page in reached:
                continue
            reached.add(page)
            todo.extend(self.navigation.get(page, ()))
        for page in documents:
            if page not in reached and posixpath.basename(page) != "404.html":
                self.errors.setdefault("unreachable page " + page, "index.html")

    def check_search(self, sites: list[str], documents: list[str]) -> int:
        indexed = set()
        entries = 0
        for directory in sites:
            name = posixpath.normpath(posixpath.join(directory, "search/reader.js"))
            for article in read_catalogue(self.root / name):
                target = posixpath.normpath(posixpath.join(directory, article["path"], "index.html"))
                indexed.add(target)
                self.titles[target] = article["title"]
                for anchor, *_ in article["entries"]:
                    self.record(name, target, anchor)
                    entries += 1
        for page in set(documents) - indexed:
            if posixpath.basename(page) == "index.html":
                self.errors.setdefault("not indexed " + page, "search")
        return entries

    def assemble(self, sites: list[str]) -> None:
        documents = sorted(path for path in self.files if path.endswith(".html"))
        bookmarks = self.repository / BOOKMARKS
        if bookmarks.is_file():
            self.bookmarks = json.loads(bookmarks.read_bytes())
            for page in self.bookmarks.keys() - set(documents):
                self.errors["missing file " + page] = BOOKMARKS
        for page in documents:
            Document(self, page).process()
        entries = self.validate(sites, documents)
        print(f"Checked {len(documents)} HTML documents, {self.links} URLs "
              f"({len(self.repo_links)} in the repository), {entries} search entries")

    def validate(self, sites: list[str], documents: list[str]) -> int:
        """Check the collected targets, without changing any files."""
        self.check_navigation(documents)
        entries = self.check_search(sites, documents)
        for (page, fragment), origin in self.references.items():
            if fragment not in self.ids[page]:
                self.errors.setdefault(f"unknown anchor {page}#{fragment}", origin)
        if self.errors:
            details = "\n".join(f"{page}: {error}" for error, page in sorted(self.errors.items())[:25])
            raise ValueError(f"{len(self.errors)} documentation link error(s):\n{details}")
        return entries
