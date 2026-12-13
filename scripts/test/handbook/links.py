"""Read the final file: URLs and round-trip the exported source listings."""

import base64
from html import unescape
from html.parser import HTMLParser
import json
from pathlib import Path
import re
from urllib.parse import quote, unquote, urljoin, urlsplit

from docs_links import BASE, REPOSITORY, Publication
from docs_sources import regular_files, source_page
from . import ROOT
from .edition import pages, sites


class PublishedPage(HTMLParser):
    """The build may fix a directory link. Once delivered, it must work as written."""

    def __init__(self, book: Publication, page: str, portable: bool):
        super().__init__()
        self.book = book
        self.page = page
        self.portable = portable
        self.base = "file:///handbook/" + quote(page)
        self.seen = set()

    def handle_starttag(self, tag, attrs):
        values = dict(attrs)
        anchor = values.get("id") or (tag == "a" and values.get("name"))
        if anchor:
            self.book.ids[self.page].add(anchor)
        if values.get("rel") == "canonical":
            return
        for key in ("src", "href", "data-graph"):
            address = values.get(key)
            if not address or address.startswith("data:"):
                continue
            follow = tag in {"a", "area"} and key == "href" and "download" not in values
            if (address, follow) in self.seen:
                continue
            self.seen.add((address, follow))
            url = urlsplit(urljoin(self.base, address))
            if url.scheme != "file":
                needs_source = (self.portable and not self.page.startswith("sources/")
                                and url.hostname == "github.com" and REPOSITORY.fullmatch(unquote(url.path))
                                and "/edit/" not in url.path)
                if key != "href" or url.hostname == BASE.hostname or needs_source:
                    self.book.errors.setdefault(f"external dependency {address}", self.page)
                continue
            if url.netloc or not url.path.startswith("/handbook/") or address.startswith(("file:", "/")):
                self.book.errors.setdefault(f"outside the book {address}", self.page)
                continue
            target = unquote(url.path.removeprefix("/handbook/"))
            self.book.record(self.page, target, url.fragment)
            if follow and target.endswith(".html") and not target.startswith("sources/"):
                self.book.navigation[self.page].add(target)


def listing(book: Publication, page: str, text: str, tracked: set[str]) -> tuple[str, int]:
    """Decode the actual exported rows. Avoid passing half a million highlighted lines to HTMLParser."""
    name = page.removeprefix("sources/").removesuffix(".html")
    file = book.repository / name
    if name == "index" or file.is_dir():
        return text, 0
    if name not in tracked or file.resolve() != file:
        raise ValueError(f"{page}: not a tracked regular source")
    data = file.read_bytes()
    if b"\0" in data:
        match = re.search(r'href="data:application/octet-stream;base64,([^"]*)"', text)
        if not match or base64.b64decode(match[1], validate=True) != data:
            raise ValueError(f"{page}: binary download differs from {name}")
        return text, 0

    content = data.decode("utf-8-sig").replace("\r\n", "\n").replace("\r", "\n")
    lines = content.removesuffix("\n").split("\n") if content else []
    before, start, code = text.partition('<pre class="code"><code>')
    code, end, after = code.partition("</code></pre>")
    rows = re.findall(r'<span id="L(\d+)" class="row"><a([^>]*)></a>(.*?)</span>(?=<span id="L|$)', code)
    if not start or not end or len(rows) != len(lines):
        raise ValueError(f"{page}: expected {len(lines)} source rows, found {len(rows)}")
    for number, (row, line) in enumerate(zip(rows, lines, strict=True), 1):
        identifier, attrs, body = row
        if (identifier != str(number) or f'href="#L{number}"' not in attrs
                or unescape(re.sub(r"<[^>]*>", "", body)) != line):
            raise ValueError(f"{page}#L{number}: source row differs from {name}")
        book.ids[page].add("L" + identifier)
        if match := re.search(r'\bid="([^"]+)"', attrs):
            book.ids[page].add(unescape(match[1]))
    return before + after, len(lines)


def graph_links(book: Publication) -> None:
    data = (book.root / "library-dependencies.js").read_text(encoding="utf-8")
    graph = json.loads(data.split("const terminModuleMap = ", 1)[1].strip().removesuffix(";"))
    for node in graph["nodes"]:
        book.record("library-dependencies.html", source_page(node["path"]), "")
    for edge in graph["edges"]:
        for kind, proof in edge["proof"].items():
            if kind != "namespace":
                name, _, line = proof.partition("#")
                book.record("library-dependencies.html", source_page(name), line)


def links(root: Path) -> None:
    book = Publication(root, ROOT)
    documents = pages(root)
    portable = "sources/index.html" in book.files
    tracked = regular_files(ROOT) if portable else set()
    listings = sorted(path for path in book.files if path.startswith("sources/") and path.endswith(".html"))
    lines = 0
    for page in documents + listings:
        text = (root / page).read_text(encoding="utf-8")
        if page.startswith("sources/"):
            text, count = listing(book, page, text, tracked)
            lines += count
        parser = PublishedPage(book, page, portable)
        parser.feed(text)
        parser.close()
    if portable:
        graph_links(book)
    entries = book.validate(sites(), documents)
    print(f"  {len(documents)} pages, {entries} search entries, {len(book.references)} target fragments")
    if portable:
        print(f"  {len(listings)} source pages, {lines} lines matched against the checkout")
