"""A portable edition must be navigable without exposing unrelated working files."""

import importlib.util
from io import BytesIO
import json
from pathlib import Path
import sys
from zipfile import ZipFile, ZipInfo

import pytest


ROOT = Path(__file__).resolve().parents[2]
SPEC = importlib.util.spec_from_file_location("docs_sources", ROOT / "scripts/build/docs_sources.py")
sources = importlib.util.module_from_spec(SPEC)
with pytest.MonkeyPatch.context() as patch:
    patch.setattr(sys, "path", list(sys.path))
    SPEC.loader.exec_module(sources)


@pytest.fixture()
def snapshot(tmp_path, monkeypatch):
    folder = tmp_path / "module"
    folder.mkdir()
    (folder / "test.py").write_text('print("<script>alert(1)</script>")\nprint("маяк")\n', encoding="utf-8")
    (folder / "README.md").write_text("# Тест\n\n## Где искать\n", encoding="utf-8")
    (folder / "other.py").touch()
    (folder / "private.txt").write_text("never copy", encoding="utf-8")
    tracked = {"module/test.py", "module/README.md", "module/other.py"}
    monkeypatch.setattr(sources, "regular_files", lambda repo: tracked)
    monkeypatch.setattr(sources.subprocess, "check_output", lambda *args, **kwargs: "123abc\n")
    return sources.Sources(tmp_path)


def test_portable_source_links_go_both_ways(snapshot):
    root = snapshot.repo / "book"
    (root / "search").mkdir(parents=True)
    (root / "index.html").write_text("""
<html lang="ru"><body>
<a href="https://github.com/mirmik/termin">Репозиторий</a>
<h2 id="фрагмент">Тема</h2>
<a href="https://github.com/mirmik/termin/blob/master/module/test.py#L2">Код</a>
<a href="https://github.com/mirmik/termin/tree/master/module">Пакет</a>
<a href="https://github.com/mirmik/termin/blob/master/module/README.md#где-искать">Пояснение</a>
<a href="https://github.com/mirmik/termin/blob/7ab8cd/file.py">Прошлая версия</a>
</body></html>""", encoding="utf-8")
    index = {"pages": [{"path": "", "title": "Свет & тень", "entries": [["фрагмент", "", ""]]}]}
    data = "document.currentScript.catalogue=" + json.dumps(index) + ";\n"
    (root / "search/reader.js").write_text(data, encoding="utf-8")
    book = sources.Publication(root, snapshot.repo, snapshot)
    book.assemble(["."])
    snapshot.build(book)
    page = (root / "index.html").read_text(encoding="utf-8")
    assert 'data-termin-sources="sources/"' in page
    assert 'href="sources/index.html"' in page
    assert 'href="sources/module/test.py.html#L2"' in page
    assert 'href="sources/module.html"' in page
    assert 'href="https://github.com/mirmik/termin/blob/7ab8cd/file.py"' in page
    listing = (root / "sources/module.html").read_text(encoding="utf-8")
    assert "test.py" in listing and "README.md" in listing
    assert "private.txt" not in listing and "other.py" not in listing
    code = (root / "sources/module/test.py.html").read_text(encoding="utf-8")
    assert 'id="L2"' in code and 'href="../../index.html#фрагмент"' in code
    assert "Свет &amp; тень" in code and "<script>" not in code
    assert 'id="где-искать"' in (root / "sources/module/README.md.html").read_text(encoding="utf-8")
    sources.archive(root)
    with ZipFile(root / "Termin.zip") as archive:
        assert archive.read("Termin/sources/module/test.py.html").decode() == code
        assert archive.testzip() is None
        assert not any(name.endswith(("private.txt", "other.py.html", "Termin.zip")) for name in archive.namelist())


def test_graph_evidence_has_working_line_numbers(snapshot):
    snapshot.include_graph({
        "nodes": [{"path": "module", "id": "test"}],
        "edges": [{"source": "test", "proof": {"import": "module/test.py#L3"}}],
    })
    snapshot.collect()
    assert snapshot.files == {"module/test.py", "module/README.md"}
    assert snapshot.anchors["module/test.py"] == {"L3"}
    with pytest.raises(ValueError, match="test.py#L3"):
        sources.source_html("test.py", (snapshot.repo / "module/test.py").read_bytes(), {"L3"})


def test_untracked_files_are_not_exported(snapshot):
    snapshot.add("module/private.txt", "blob", "index.html")
    with pytest.raises(ValueError, match="Git-tracked"):
        snapshot.collect()


@pytest.mark.skipif(sys.platform == "win32", reason="symlinks require special privileges")
def test_tracked_file_replaced_by_a_symlink_is_not_exported(snapshot):
    path = snapshot.repo / "module/test.py"
    path.unlink()
    path.symlink_to("private.txt")
    snapshot.add("module/test.py", "blob", "index.html")
    with pytest.raises(ValueError, match="Git-tracked"):
        snapshot.collect()


@pytest.mark.parametrize("filename", ["../outside", "/absolute", "folder/../../escape", "./file"])
def test_invalid_source_paths_are_refused(snapshot, filename):
    with pytest.raises(ValueError, match="source path"):
        snapshot.add(filename, "blob", "index.html")


def test_binary_downloads_are_inert():
    page = sources.source_html("tone.ogg", b"<script>\x00", set())
    assert "application/octet-stream;base64," in page and 'download="tone.ogg"' in page
    assert "<script>" not in page


@pytest.mark.parametrize("names", [
    ["other/file"], ["/Termin/abs"], ["Termin/../outside"], ["Termin//file"], ["Termin/./file"],
    ["Termin/folder."], ["Termin/con.txt"], ["Termin/dir /name"], ["Termin/a:b"], [r"Termin/a\b"],
    ["Termin/__pycache__/data"], ["Termin/compiled.pyc"], ["Termin/Python.pyo"],
    ["Termin/Путь/index.html", "Termin/путь/style.css"],
    ["Termin/café", "Termin/cafe\u0301"],
    ["Termin/page", "Termin/page/nested"], ["Termin/page/file", "Termin/page"],
])
def test_archive_rejects_nonportable_paths(names):
    with ZipFile(BytesIO(), "w") as archive:
        for name in names:
            archive.writestr(name, "test")
        with pytest.raises(ValueError):
            sources.validate_members(archive)


def test_archive_rejects_links_and_duplicate_members():
    with ZipFile(BytesIO(), "w") as archive:
        link = ZipInfo("Termin/link")
        link.external_attr = 0o120777 << 16
        archive.writestr(link, "/another/place")
        with pytest.raises(ValueError, match="regular"):
            sources.validate_members(archive)
    with ZipFile(BytesIO(), "w") as archive:
        archive.writestr("Termin/file", "first")
        with pytest.warns(UserWarning, match="Duplicate name"):
            archive.writestr("Termin/file", "second")
        with pytest.raises(ValueError, match="collide"):
            sources.validate_members(archive)


def test_archive_rejects_changed_content(tmp_path, monkeypatch):
    (tmp_path / "index.html").write_text("книга", encoding="utf-8")
    monkeypatch.setattr(ZipFile, "read", lambda self, name: b"old")
    with pytest.raises(ValueError, match="differs.*index.html"):
        sources.archive(tmp_path)
