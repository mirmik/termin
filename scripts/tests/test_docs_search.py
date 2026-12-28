"""Handbook questions should lead to the same articles before and after publication."""

import json
from pathlib import Path
import shutil
import subprocess
import sys

import pytest


ROOT = Path(__file__).resolve().parents[2]
with pytest.MonkeyPatch.context() as patch:
    patch.syspath_prepend(str(ROOT / "scripts/build"))
    patch.syspath_prepend(str(ROOT / "scripts/test"))
    import docs_search as docs
    from handbook.queries import FIRST, HISTORY


def location(file: Path) -> str:
    for site in docs.publication(ROOT)["public_sites"]:
        root = ROOT / site["root"]
        if file.is_relative_to(root):
            relative = file.relative_to(root)
            page = relative.parent if relative.name == "index.md" else relative.with_suffix("")
            return (Path(site["site_path"]) / page).as_posix()
    pytest.fail(f"{file} outside the handbook")


@pytest.mark.parametrize("query,article", FIRST.items())
def test_handbook_questions(query, article):
    hits = docs.search(ROOT, query)
    assert hits and location(hits[0].path) == article, hits[:3]
    assert len({hit.path for hit in hits}) == len(hits)
    first = hits[0]
    assert first.excerpt, first
    line = first.path.read_text(encoding="utf-8").splitlines()[first.line - 1]
    assert line.startswith("#"), (line, first)


@pytest.mark.parametrize("query,command", [
    ("как запустить тесты", "task test -- --python"),
    ("как запустить тест", "task test -- --python"),
    ("как запустить редактор", "sdk/bin/termin_editor"),
    ("как открыть проект", "sdk/bin/termin_editor"),
    ("создание проекта", "termin init"),
    ("загрузить ассет", "asset.ensure_loaded()"),
])
def test_first_excerpt_shows_the_operation(query, command):
    assert command in docs.search(ROOT, query)[0].excerpt


@pytest.mark.parametrize("ticket,target", HISTORY.items())
def test_history_finds_the_numbered_section(ticket, target):
    hits = docs.search(ROOT, ticket, "history")
    page = target.partition("/index.html")[0]
    assert any(location(hit.path) == page and ticket in hit.title for hit in hits)


def test_scopes_and_history_links():
    books = set(docs.sources(ROOT, "current"))
    history = set(docs.sources(ROOT, "history"))
    internal = set(docs.sources(ROOT, "internal"))
    assert not books & history and not internal & (books | history)
    assert ROOT / "docs/editorial/map.md" not in books | history | internal
    assert ROOT / "docs/plans/index.md" in books
    assert ROOT / "graphics/termin-render-core/docs/render-item-task-planning.md" in internal
    references = docs.current_articles(ROOT)
    assert references.keys() == history
    for target in references.values():
        assert ROOT / target.partition("#")[0] in books, target


@pytest.mark.skipif(not shutil.which("rg"), reason="ripgrep is optional")
def test_plain_ripgrep_keeps_the_handbook_and_reproduction_code():
    paths = subprocess.check_output(
        ["rg", "--no-config", "--files", "docs"], cwd=ROOT, encoding="utf-8",
    )
    visible = {ROOT / path for path in paths.splitlines()}
    assert visible.isdisjoint(docs.sources(ROOT, "history"))
    assert {p for p in docs.sources(ROOT, "current") if p.is_relative_to(ROOT / "docs")} <= visible
    assert ROOT / "docs/analysis/cold_relay_frames.py" in visible


def test_working_copy_has_no_implicit_history_fallback(tmp_path):
    plan = tmp_path / "build-system/docs-publication.json"
    plan.parent.mkdir()
    plan.write_text(json.dumps({
        "public_sites": [{"root": "docs", "site_path": "."}],
        "internal_roots": [],
    }), encoding="utf-8")
    book = tmp_path / "docs"
    (book / "analysis").mkdir(parents=True)
    (book / "analysis/draft.md").write_text("# ANewIdentifier\n", encoding="utf-8")
    assert not docs.search(tmp_path, "ANewIdentifier")
    assert docs.search(tmp_path, "ANewIdentifier", "history")
    (book / "example.md").write_text(
        "# Фонарь\n[Описание](ANewIdentifier)\n\n## Счётчик\n"
        "```python\n# example\nread_count()\n```\n\n## Дверь\nДругой раздел\n",
        encoding="utf-8",
    )
    assert not docs.search(tmp_path, "ANewIdentifier")
    assert not docs.search(tmp_path, "дверь read_count")
    hit, = docs.search(tmp_path, "счетчик READ_COUNT()")
    assert hit.line == 4 and hit.title == "Фонарь › Счётчик"


def test_excerpt_shows_the_answer_without_the_next_table():
    paragraphs = ["Вызов `step()` продвигает время игры.", "", "| Команда | Пример |", "| --- | --- |",
                  "| Пауза | pause() |", "| Кадр | capture() |"]
    assert docs.snippet(paragraphs, "step", ["step"], "цикл") == "Вызов step() продвигает время игры."
    # A match in a heading should show the lead, even when the phrase recurs later.
    assert docs.snippet(paragraphs, "пример", ["пример"], "пример") == "Вызов step() продвигает время игры."
    assert docs.snippet(paragraphs, "capture", ["capture"], "цикл") == "Кадр | capture()"
    assert docs.snippet(paragraphs[2:], "capture", ["capture"], "capture") == "Кадр | capture()"


def test_portal_history_link_distinguishes_sections_from_illustration_folders(tmp_path, monkeypatch):
    book = tmp_path / "docs"
    other = tmp_path / "editor/docs"
    (book / "analysis").mkdir(parents=True)
    (book / "project").mkdir()
    (book / "project.md").touch()
    (other / "launch").mkdir(parents=True)
    (other / "launch/index.md").touch()
    monkeypatch.setattr(docs.history, "INDEXES", {"analysis/index.md": "Notes"})
    monkeypatch.setattr(docs, "publication", lambda root: {"public_sites": [
        {"root": "docs", "site_path": "."},
        {"root": "editor/docs", "site_path": "app"},
    ]})
    (book / "analysis/index.md").write_text(
        f"| — | [A](a.md) | [Project]({docs.PORTAL}project/#start) |\n"
        f"| — | [B](b.md) | [Launch]({docs.PORTAL}app/launch/) |\n",
        encoding="utf-8",
    )
    assert docs.current_articles(tmp_path) == {
        book / "analysis/a.md": "docs/project.md#start",
        book / "analysis/b.md": "editor/docs/launch/index.md",
    }


def test_search_command_from_outside_checkout(tmp_path):
    def run(*args):
        return subprocess.run(
            [sys.executable, "-I", ROOT / "scripts/build/docs_search.py", *args],
            cwd=tmp_path, encoding="utf-8", capture_output=True,
        )

    current = run("-n", "1", "загрузка", "сцены")
    assert current.returncode == 0 and current.stdout.startswith("docs/engine/loading.md:"), current
    archived = run("--history", "#138")
    assert archived.returncode == 0, archived
    assert "В справочнике → engine/termin-modules/docs/lifecycle.md" in archived.stdout
    internal = run("--internal", "-n", "1", "RenderItem")
    assert internal.stdout.startswith("graphics/termin-render-core/docs/render-item-task-planning.md:")
    for args in (("--history", "--internal", "ABC"), ("-n", "0", "scene"), ("!!!",)):
        result = run(*args)
        assert result.returncode == 2 and result.stderr, result
