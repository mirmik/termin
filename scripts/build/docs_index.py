"""MkDocs hooks for the shared, file-readable Termin search catalogue."""

from __future__ import annotations

from html import unescape
import json
import os
from pathlib import Path
import re

from mkdocs.plugins import event_priority


def on_config(config):
    # A standalone mkdocs serve has just one site. The combined build passes
    # paths relative to this site's root, ordered like the publication plan.
    config.extra["catalogues"] = json.loads(os.environ.get("TERMIN_DOCS_CATALOGUES", '["."]'))


def on_nav(nav, *, config, files):
    sections = {}
    for page in nav.pages:
        titles = []
        parent = page.parent
        while parent:
            titles.append(parent.title)
            parent = parent.parent
        sections[page.url] = " / ".join(reversed(titles))
    config.extra["article_sections"] = sections


def plain(markup: str) -> str:
    text = re.sub(r"</?code>", "", markup)
    return " ".join(unescape(re.sub(r"</?(?:p|ul|ol|li|pre)>", " ", text)).split())


def history(path: str) -> bool:
    return (
        path.startswith(("plans/", "analysis/", "architecture-council/", "tickets/", "longrun_logs/"))
        or (path.startswith("architecture/") and path != "architecture/")
        or path in {"development-tension-report/", "architecture_boundary_violations_audit/"}
    )


def on_page_context(context, *, page, config, nav):
    context["archived"] = history(page.url)


def articles(rows: list[dict], sections: dict[str, str]) -> list[dict]:
    pages = {}
    for row in rows:
        path, _, anchor = row["location"].partition("#")
        title = plain(row["title"])
        if not anchor:
            pages[path] = {
                "path": path, "title": title, "section": sections.get(path, ""),
                "archive": history(path), "entries": [],
            }
        pages[path]["entries"].append([anchor, title if anchor else "", plain(row["text"])])
    return list(pages.values())


@event_priority(-100)
def on_post_build(*, config):
    folder = Path(config.site_dir) / "search"
    index = json.loads((folder / "search_index.json").read_bytes())
    pages = articles(index["docs"], config.extra["article_sections"])
    data = json.dumps({"site": config.site_name, "pages": pages}, ensure_ascii=False, separators=(",", ":"))
    # Classic scripts from adjacent folders work on file: URLs without fetch or workers.
    (folder / "reader.js").write_text("document.currentScript.catalogue=" + data + ";\n", encoding="utf-8")
