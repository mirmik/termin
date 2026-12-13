"""Test the handbook checks without relying on an installed browser or a previous build."""

import json
import os
from pathlib import Path
import subprocess
import sys
from zipfile import ZipFile

import pytest


ROOT = Path(__file__).resolve().parents[2]
with pytest.MonkeyPatch.context() as patch:
    for folder in ("scripts/test", "scripts/build", "platform/termin-web-core/tests"):
        patch.syspath_prepend(str(ROOT / folder))
    from docs_links import CATALOGUE, Publication
    from handbook.browser import browser_errors
    from handbook import edition
    from handbook.links import links, listing


def write(path: Path, text: str):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8")


@pytest.fixture
def book(tmp_path):
    root = tmp_path / "Книга без сети"
    links = []
    for path in edition.sites():
        site = root / path
        data = {"pages": [{"path": "", "title": path, "archive": False, "entries": [["lamp", "", ""]]}]}
        write(site / "search/reader.js", CATALOGUE + json.dumps(data) + ";")
        write(site / "index.html", '<h1 id="lamp">Lamp</h1>')
        links.append(f'<a href="{path}/index.html#lamp">{path}</a>')
    write(root / "index.html", '<h1 id="lamp">Lamp</h1>' + "".join(links))
    return root


def test_existing_site_can_be_checked_in_place_without_mkdocs_or_chromium(book):
    before = {p: p.read_bytes() for p in book.rglob("*") if p.is_file()}
    cmd = [sys.executable, "-I", ROOT / "scripts/test/docs.py", book, "--only", "links"]
    result = subprocess.run(cmd, cwd=book.parent, capture_output=True, text=True,
                            env=dict(os.environ, PATH="", TERMIN_WEB_BROWSER="no-browser"))
    assert not result.returncode, result
    assert {p: p.read_bytes() for p in book.rglob("*") if p.is_file()} == before


def test_fresh_edition_honours_the_offline_output(monkeypatch, tmp_path):
    calls = []
    monkeypatch.setenv("TERMIN_DOCS_OFFLINE", str(tmp_path / "output dir"))
    monkeypatch.setattr(edition.subprocess, "run", lambda args, **kw: calls.append((args, kw)))
    assert edition.fresh_archive() == tmp_path / "output dir/Termin.zip"
    assert calls == [(["task", "docs:offline"], {"cwd": ROOT, "check": True})]


@pytest.mark.parametrize(("extra", "problem"), [
    ('<a href="missing.html">Lost</a>', "missing file missing.html"),
    ('<a href="termin-app/">Directory</a>', "missing file termin-app/"),
    ('<a href="#gone">Missing</a>', "unknown anchor index.html#gone"),
    ('<a href="../outside">Escape</a>', "outside the book"),
    ('<script src="https://example.org/a.js"></script>', "external dependency"),
    ('<div data-graph="wrong.js"></div>', "missing file wrong.js"),
])
def test_final_urls_are_checked_without_rewriting(book, extra, problem):
    file = book / "index.html"
    write(file, file.read_text(encoding="utf-8") + extra)
    with pytest.raises(ValueError, match=problem):
        links(book)
    assert file.read_text(encoding="utf-8").endswith(extra)


def test_archive_uses_only_extracted_files_and_is_cleaned_even_on_failure(tmp_path, monkeypatch):
    monkeypatch.setattr(edition, "ROOT", tmp_path)
    write(tmp_path / "sources/index.html", "outside the archive")
    path = tmp_path / "copy.zip"
    with ZipFile(path, "w") as archive:
        archive.writestr("Termin/index.html", '<html data-termin-sources="sources/">')
        archive.writestr("Termin/search/reader.js", "...")
    with pytest.raises(ValueError, match="offline source index"), edition.edition(path):
        pytest.fail("A file outside the archive must not satisfy the check")
    with ZipFile(path, "a") as archive:
        archive.writestr("Termin/sources/index.html", "inside")
    with pytest.raises(RuntimeError, match="browser failed"), edition.edition(path) as root:
        assert (root / "sources/index.html").read_bytes() == b"inside"
        raise RuntimeError("browser failed")
    assert not root.exists() and not list((tmp_path / "build").iterdir())


def test_complete_listing_preserves_anchors_and_decoded_contents(tmp_path):
    book = Publication(tmp_path, tmp_path)
    (tmp_path / "test.py").write_bytes(b"if x < 5:\r\n    run()\r\n")
    markup = ('header<pre class="code"><code>'
              '<span id="L1" class="row"><a id="first" href="#L1"></a>if x &lt; <span>5</span>:</span>'
              '<span id="L2" class="row"><a href="#L2"></a>    run()</span></code></pre>footer')
    page = "sources/test.py.html"
    assert listing(book, page, markup, {"test.py"}) == ("headerfooter", 2)
    assert book.ids[page] == {"first", "L1", "L2"}
    for bad in (markup.replace("run()", "bad()"), markup.replace("#L2", "#L1")):
        with pytest.raises(ValueError, match="test.py.html#L2"):
            listing(book, page, bad, {"test.py"})
    with pytest.raises(ValueError, match="not a tracked"):
        listing(book, page, markup, set())


def test_mixed_local_remote_and_console_events():
    base = "file:///books/Termin/"
    events = [{"method": "Network.requestWillBeSent", "params": {"request": {"url": url}}}
              for url in (base + "style.css", "data:image/png;base64,...", "https://example.org/", base[:-1] + "2/code.js")]
    events.extend([
        {"method": "Network.loadingFailed", "params": {"type": "Script", "errorText": "missing"}},
        {"method": "Runtime.consoleAPICalled", "params": {"type": "error", "args": [{"value": "broken"}]}},
        {"method": "Runtime.exceptionThrown", "params": {"exceptionDetails": {"text": "exception"}}},
        {"method": "Log.entryAdded", "params": {"entry": {"level": "error", "text": "load failed"}}},
    ])
    assert browser_errors(events, base) == [
        "request outside the book: https://example.org/", "request outside the book: file:///books/Termin2/code.js",
        "Script: missing", "console: broken", "exception", "load failed",
    ]
