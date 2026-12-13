"""The published portal, package pages and search must refer to the same files."""

import importlib.util
import json
from pathlib import Path

import pytest


ROOT = Path(__file__).resolve().parents[2]
SPEC = importlib.util.spec_from_file_location("docs_links", ROOT / "scripts/build/docs_links.py")
links = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(links)


def write(file: Path, text: str):
    file.parent.mkdir(parents=True, exist_ok=True)
    file.write_text(text, encoding="utf-8")


def catalogue(site: Path, page: str = "", anchor: str = ""):
    index = {"pages": [{"path": page, "title": "Порт", "entries": [[anchor, "Заголовок", "Текст"]]}]}
    write(site / "search/reader.js", links.CATALOGUE + json.dumps(index) + ";\n")


@pytest.fixture
def book(tmp_path):
    site = tmp_path / "Две книги"
    write(site / "index.html", '<h1 id="top">Порт</h1><a href="module/a%20b/">Глава</a>')
    write(site / "module/a b/index.html", '<h1 id="маяк">Маяк</h1>')
    write(site / "module/sample.scene", "{}")
    catalogue(site)
    catalogue(site / "module", "a b/", "маяк")
    return site


def assemble(site: Path):
    links.Publication(site, site.parent).assemble([".", "module"])


def test_portable_links_across_books_preserve_contents_queries_and_fragments(book):
    page = book / "index.html"
    raw = """
<link rel="canonical" href="https://mirmik.github.io/termin/">
<script>const tag = '<a href="missing">';</script>
<!-- <img src='gone.png'> -->
<code>&lt;a href="missing"&gt;</code>
<a href="#top" title="href='missing'">В начало</a>
<a href="https://example.org/termin/page/">Другой сайт</a>
"""
    write(page, page.read_text(encoding="utf-8") + raw + """
<a class="next" href='https://mirmik.github.io/termin/module/a%20b/?x=1&amp;y=2#маяк'>Маяк</a>
<a
 href = "module/a%20b.md#маяк">План</a>
<a href=module/sample.scene download>Сцена</a>
""")
    nested = book / "module/a b/index.html"
    write(nested, nested.read_text(encoding="utf-8") + """
<a href='/termin/#top'>Книги</a><link rel="prev" href="../..">
<img src='../sample.scene'><a href='?find=term'>Поиск</a>
""")
    for _ in range(2):
        assemble(book)
        contents = page.read_text(encoding="utf-8")
        assert raw in contents
        assert "href='module/a%20b/index.html?x=1&amp;y=2#маяк'" in contents
        assert 'href = "module/a%20b/index.html#маяк"' in contents
        text = nested.read_text(encoding="utf-8")
        assert "href='../../index.html#top'" in text
        assert 'rel="prev" href="../../index.html"' in text
        assert "href='?find=term'" in text


def test_hosted_not_found_links_remain_absolute(book):
    tag = '<a href="/termin/module/a%20b/">Маяк</a>'
    write(book / "404.html", tag)
    assemble(book)
    assert (book / "404.html").read_text(encoding="utf-8") == tag


@pytest.mark.parametrize(("tag", "error"), [
    ('<a href="#missing">', "unknown anchor other.html#missing"),
    ('<a href="module/a%20b/#wrong">', "unknown anchor module/a b/index.html#wrong"),
    ('<a href="https://mirmik.github.io/termin/absent/">', "missing file absent"),
    ('<img src="missing.png">', "missing file missing.png"),
    ('<a href="../escape/">', "outside the portal"),
    ('<a href="https://github.com/mirmik/termin/blob/master/gone.py">', "missing repository path gone.py"),
    ('<a href="https://github.com/mirmik/termin/tree/master/gone/">', "missing repository path gone"),
])
def test_broken_target_fails_before_installation(book, tag, error):
    write(book / "other.html", tag)
    with pytest.raises(ValueError, match=error):
        assemble(book)


def test_navigation_reaches_every_article_through_real_links(book):
    # A cycle of pages, an entry in the search index and a link on the 404
    # page still leave the article inaccessible from the handbook.
    write(book / "404.html", '<a href="island.html">Остров</a>')
    write(book / "island.html", '<a href="module/a%20b/">Маяк</a>')
    write(book / "module/a b/index.html", '<a id="маяк" href="../../island.html">Остров</a>')
    write(book / "index.html", """
        <link rel="next" href="island.html">
        <a href="island.html" download>Скачать</a>
        <a href="404.html">Ошибка</a>""")
    with pytest.raises(ValueError) as caught:
        assemble(book)
    assert "unreachable page island.html" in str(caught.value)
    assert "unreachable page module/a b/index.html" in str(caught.value)
    write(book / "index.html", '<link rel="next" href="island.html"><a href="island.html">Остров</a>')
    assemble(book)


def test_search_target_and_coverage_are_checked(book):
    catalogue(book / "module", "a b/", "нет")
    write(book / "omitted/index.html", "...")
    with pytest.raises(ValueError) as caught:
        assemble(book)
    assert "module/a b/index.html#нет" in str(caught.value)
    assert "not indexed omitted/index.html" in str(caught.value)


def bookmarks(site, targets):
    write(site.parent / "build-system/docs-bookmarks.json", json.dumps(targets, ensure_ascii=False))


def test_old_bookmarks_follow_heading_names_even_after_reordering(book):
    page = "module/a b/index.html"
    write(book / "index.html", '<a href="module/a%20b/#_2">Старый адрес</a>')
    write(book / page, """<h1 id="маяк">Маяк</h1>
<h2 id="новая-глава">Новая глава</h2>
<h2 class="example" id="причал">Причал<a href="#причал">¶</a></h2>
<script>const tag = '<h2 id="причал">';</script>""")
    bookmarks(book, {page: {"_2": "причал", "pier": "причал"}})
    assemble(book)
    raw = (book / page).read_text(encoding="utf-8")
    assert raw.count('id="_2"') == raw.count('id="pier"') == 1
    assert raw.index('id="причал"') < raw.index('id="_2"') < raw.index('Причал')
    assert '<a href="#причал">' in raw
    assert "const tag = '<h2 id=\"причал\">';" in raw


@pytest.mark.parametrize(("targets", "reason"), [
    ({"lost/index.html": {"_1": "маяк"}}, "missing file lost/index.html"),
    ({"index.html": {"_1": "нет"}}, "missing bookmark heading index.html#нет"),
    ({"index.html": {"_1": "пример"}}, "missing bookmark heading index.html#пример"),
    ({"index.html": {"_2": "top"}}, "bookmark already in use index.html#_2"),
    ({"index.html": {"top": "top"}}, "bookmark already in use index.html#top"),
])
def test_broken_bookmark_fails_before_installation(book, targets, reason):
    write(book / "index.html", '<h1 id="top">Порт</h1><p id="пример">…</p><p id="_2">…</p>')
    bookmarks(book, targets)
    with pytest.raises(ValueError) as caught:
        assemble(book)
    assert reason in str(caught.value)
