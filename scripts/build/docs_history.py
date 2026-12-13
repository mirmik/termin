"""Connect the two columns of the historical indexes without editing the records."""

from pathlib import PurePosixPath
import posixpath
import re


INDEXES = {
    "architecture/index.md": "Архитектурные решения",
    "architecture-council/index.md": "Архитектурный совет",
    "analysis/index.md": "Разборы и измерения",
    "plans/index.md": "Планы и миграции",
}
FOLDERS = tuple(posixpath.dirname(path) + "/" for path in INDEXES) + ("tickets/", "longrun_logs/")
REPORTS = {"development-tension-report.md", "architecture_boundary_violations_audit.md"}
ROW = re.compile(
    r"^\| *(?:\d{2}\.\d{2}|—) *\| *(\[[^\]\n]+\]\((?P<note>[^)\n]+\.md)\)) *\| *"
    r"\[(?P<title>[^\]\n]+)\]\((?P<article>[^)\n]+)\) *\| *$", re.MULTILINE,
)


def anchor(row):
    return "note-" + PurePosixPath(row["note"]).stem


def reference_map(sources):
    records = {
        path for path in sources if path.endswith(".md") and path.startswith(FOLDERS) and path not in INDEXES
    } | REPORTS.intersection(sources)
    result = {}
    for path, group in INDEXES.items():
        directory = posixpath.dirname(path)
        index = sources[path]
        bookmarks = set()
        for row in ROW.finditer(index.content_string):
            note = posixpath.normpath(posixpath.join(directory, row["note"]))
            if note not in sources or note not in records or note in result:
                raise ValueError(f"{path}: unknown or repeated historical record {note}")
            if anchor(row) in bookmarks:
                raise ValueError(f"{path}: ambiguous historical bookmark {anchor(row)}")
            bookmarks.add(anchor(row))
            target = row["article"]
            if not target.startswith("https://mirmik.github.io/termin/"):
                article, mark, section = target.partition("#")
                key = posixpath.normpath(posixpath.join(directory, article))
                if key not in sources or key in records or not key.endswith(".md"):
                    raise ValueError(f"{path}: expected a handbook article for {note}: {target}")
                target = sources[key].url + mark + section
            result[note] = dict(
                title=row["title"], article=target, group=group, index=index.url + "#" + anchor(row)
            )
    if missing := records - result.keys():
        raise ValueError(f"Historical records without an index row: {sorted(missing)}")
    return {sources[path].url: item for path, item in result.items()}


def on_nav(nav, *, config, files):
    config.extra["historical_references"] = reference_map(files.src_uris)


def on_page_markdown(markdown, *, page, config, files):
    if page.file.src_uri not in INDEXES:
        return markdown

    def bookmark(row):
        return row[0].replace(row[1], row[1] + "{#" + anchor(row) + " .history-note}", 1)

    return ROW.sub(bookmark, markdown)


def on_page_context(context, *, page, config, nav):
    context["reference"] = config.extra["historical_references"].get(page.url)
