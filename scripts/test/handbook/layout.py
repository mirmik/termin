"""Inspect every article, including the HTML appendices outside the MkDocs navigation."""

import json
from urllib.parse import quote

from . import ROOT
from .browser import Reader, check
from .edition import pages


def layout(reader: Reader) -> None:
    titles = pages(reader.root)
    bookmarks = json.loads((ROOT / "build-system/docs-bookmarks.json").read_bytes())
    check(not bookmarks.keys() - set(titles), f"Missing pages with old bookmarks: {bookmarks.keys() - set(titles)}")
    images = anchors = 0
    for number, page in enumerate(titles, 1):
        reader.size(320)
        reader.open(quote(page))
        aliases = bookmarks.get(page, {})
        narrow = reader.probe("layout", width=320, aliases=aliases)
        reader.size(1340, dark=True)
        wide = reader.probe("layout", width=1340, aliases=aliases)
        check(narrow == wide, f"Different content at the two widths: {narrow}, {wide}")
        images += narrow["images"]
        anchors += len(aliases)
        reader.verify()
        if number % 50 == 0:
            print(f"  {number}/{len(titles)} pages", flush=True)
    print(f"  {len(titles)} pages at 320 and 1340 px, {images} images, {anchors} bookmark aliases")

    # A wide table may scroll in its own container, never with the whole page.
    for name in ("contact-mechanics-reference", "spherical-coordinate-frame-formulas",
                 "plans/2026-06-17-build-system-target-architecture"):
        reader.size(320)
        reader.open(name + ".html")
        reader.probe("scroll")
        for width in (375, 530, 721, 761, 830, 1000, 1121, 1160, 1240, 1480):
            reader.size(width)
            reader.probe("layout", width=width, aliases={})
