"""Inspect every article, including the HTML appendices outside the MkDocs navigation."""

import json
from urllib.parse import quote

from docs_history import INDEXES
from docs_links import read_catalogue
from . import ROOT
from .browser import Reader, check
from .edition import pages, sites


def history_routes(reader: Reader) -> dict[str, dict]:
    """Collect both destinations before visiting each record in the regular page sweep."""
    archived = {
        (reader.root / site / article["path"] / "index.html").as_uri()
        for site in sites() for article in read_catalogue(reader.root / site / "search/reader.js")
        if article["archive"]
    }
    routes = {}
    for index in INDEXES:
        path = index.removesuffix(".md") + ".html"
        reader.open(path)
        for row in reader.probe("history"):
            note = row["note"]
            check(note not in routes, f"Repeated history record: {note}")
            article = row["current"].partition("#")[0]
            check(article not in archived, f"History entry {note} points to another record: {article}")
            routes[note] = {
                "current": row["current"],
                "title": row["title"],
                "back": reader.base + path + "#" + row["bookmark"],
            }
    check(archived == routes.keys(), f"History indexes disagree with search: {sorted(archived ^ routes.keys())[:5]}")
    return routes


def layout(reader: Reader) -> None:
    titles = pages(reader.root)
    bookmarks = json.loads((ROOT / "build-system/docs-bookmarks.json").read_bytes())
    check(not bookmarks.keys() - set(titles), f"Missing pages with old bookmarks: {bookmarks.keys() - set(titles)}")
    routes = history_routes(reader)
    images = anchors = 0
    for number, page in enumerate(titles, 1):
        reader.size(320)
        reader.open(quote(page))
        aliases = bookmarks.get(page, {})
        route = routes.get((reader.root / page).as_uri())
        narrow = reader.probe("layout", width=320, aliases=aliases, route=route)
        reader.size(1340, dark=True)
        wide = reader.probe("layout", width=1340, aliases=aliases, route=route)
        check(narrow == wide, f"Different content at the two widths: {narrow}, {wide}")
        images += narrow["images"]
        anchors += len(aliases)
        reader.verify()
        if number % 50 == 0:
            print(f"  {number}/{len(titles)} pages", flush=True)
    print(f"  {len(titles)} pages at 320 and 1340 px, {images} images, "
          f"{anchors} bookmark aliases, {len(routes)} history records")

    # A wide table may scroll in its own container, never with the whole page.
    for name in ("contact-mechanics-reference", "spherical-coordinate-frame-formulas",
                 "plans/2026-06-17-build-system-target-architecture"):
        reader.size(320)
        reader.open(name + ".html")
        reader.probe("scroll")
        for width in (375, 530, 721, 761, 830, 1000, 1121, 1160, 1240, 1480):
            reader.size(width)
            reader.probe("layout", width=width, aliases={})
