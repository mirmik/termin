"""Reading an old record must lead back to the same row and to a current article."""

import importlib.util
from pathlib import Path
import re
from types import SimpleNamespace

import pytest


ROOT = Path(__file__).resolve().parents[2]
SPEC = importlib.util.spec_from_file_location("docs_history", ROOT / "scripts/build/docs_history.py")
history = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(history)


def source(path, text=""):
    url = path.removesuffix("index.md") if path.endswith("/index.md") else path.removesuffix(".md") + "/"
    return SimpleNamespace(src_uri=path, url=url, content_string=text)


def test_all_historical_records_have_one_topic_and_a_distinct_return_address():
    docs = ROOT / "docs"
    sources = {}
    for file in docs.rglob("*.md"):
        path = file.relative_to(docs).as_posix()
        sources[path] = source(path, file.read_text(encoding="utf-8") if path in history.INDEXES else "")
    expected = {
        file.url for path, file in sources.items() if path not in history.INDEXES and
        path.startswith(("plans/", "architecture/", "analysis/", "architecture-council/", "tickets/", "longrun_logs/"))
    } | {"development-tension-report/", "architecture_boundary_violations_audit/"}
    config = SimpleNamespace(extra={})
    history.on_nav(None, config=config, files=SimpleNamespace(src_uris=sources))
    references = config.extra["historical_references"]
    assert references.keys() == expected
    bookmarks = []
    for path in history.INDEXES:
        file = sources[path]
        page = SimpleNamespace(file=file)
        marked = history.on_page_markdown(file.content_string, page=page, config=config, files=None)
        bookmarks.extend(file.url + "#" + item for item in re.findall(r"\{#(\S+) \.history-note\}", marked))
    assert len(set(bookmarks)) == len(bookmarks) == len(references)
    assert set(bookmarks) == {detail["index"] for detail in references.values()}
    for url, detail in references.items():
        assert detail["article"].partition("#")[0] not in expected
        context = {}
        history.on_page_context(context, page=SimpleNamespace(url=url), config=config, nav=None)
        assert context["reference"] == detail


@pytest.fixture
def publication():
    files = {path: source(path) for path in history.INDEXES}
    files["render/view.md"] = source("render/view.md")
    files["plans/lens.md"] = source("plans/lens.md")
    files["plans/index.md"].content_string = "| 05.03 | [Lens](lens.md) | [Камера](../render/view.md#луч) |"
    return files


def test_cross_site_links_and_local_fragments_survive_the_round_trip(publication):
    note = publication["plans/lens.md"]
    page = SimpleNamespace(file=note)
    text = "Original note\n| — | [A](a.md) | [B](b.md) |"
    assert history.on_page_markdown(text, page=page, config=None, files=None) == text
    assert history.reference_map(publication)[note.url] == {
        "title": "Камера", "article": "render/view/#луч", "group": "Планы и миграции",
        "index": "plans/#note-lens",
    }
    target = "https://mirmik.github.io/termin/termin-scene/transforms/#parent"
    publication["plans/index.md"].content_string = f"| — | [Lens](lens.md) | [Сцена]({target}) |"
    assert history.reference_map(publication)[note.url]["article"] == target


@pytest.mark.parametrize("old,new,problem", [
    ("05.03", "March", "without an index row"),
    ("lens.md", "unknown.md", "unknown or repeated"),
    ("../render/view.md", "lens.md", "expected a handbook article"),
    ("../render/view.md", "missing.md", "expected a handbook article"),
    ("../render/view.md", "https://example.org/", "expected a handbook article"),
])
def test_unindexed_records_and_broken_pairs_are_errors(publication, old, new, problem):
    index = publication["plans/index.md"]
    index.content_string = index.content_string.replace(old, new)
    with pytest.raises(ValueError, match=problem):
        history.reference_map(publication)


def test_repeat_and_ambiguous_return_addresses_are_rejected(publication):
    index = publication["plans/index.md"]
    index.content_string += "\n" + index.content_string
    with pytest.raises(ValueError, match="unknown or repeated"):
        history.reference_map(publication)
    publication["analysis/lens.md"] = source("analysis/lens.md")
    index.content_string = index.content_string.replace("(lens.md)", "(../analysis/lens.md)", 1)
    with pytest.raises(ValueError, match="ambiguous historical bookmark"):
        history.reference_map(publication)
