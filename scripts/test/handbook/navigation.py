"""Follow real links between books, history indexes, diagrams and source lines."""

import json
from urllib.parse import quote

from docs_history import INDEXES
from .browser import Reader, check
from .search import enter, open_search


def books(reader: Reader) -> None:
    reader.open("index.html")
    reader.follow(".termin-routes a[href='termin-app/index.html']", "termin-app/index.html")
    reader.click(".md-header label[for=__palette_1]")
    reader.wait("document.body.dataset.mdColorScheme === 'slate'")
    reader.follow("a.md-nav__link[href='../index.html']", "index.html")
    check(reader.js("document.body.dataset.mdColorScheme") == "slate", "Lost theme on return from editor book")
    reader.follow(".termin-routes a[href='modules/index.html']", "modules/index.html")
    for topic in ("termin-scene", "termin-collision", "termin-modules"):
        reader.open("index.html")
        path = topic + "/index.html"
        selector = f"a.md-nav__link[href='{path}']"
        label = reader.js(f"document.querySelector({json.dumps(selector)}).closest('nav').getAttribute('aria-labelledby')")
        reader.click("#" + label)
        reader.wait(f"document.querySelector({json.dumps(selector)}).closest('nav').getAttribute('aria-expanded') === 'true'")
        reader.follow(selector, path)

    reader.open("plans/2026-06-17-build-system-target-architecture/index.html")
    reader.follow("a[href*='build-runtime-system-audit']", "analysis/2026-06-17-build-runtime-system-audit/index.html")
    reader.follow(".termin-history a", "build-system/index.html")


def history(reader: Reader) -> None:
    for width in (1340, 320):
        reader.size(width)
        count = 0
        for article in INDEXES:
            path = article.removesuffix(".md") + ".html"
            reader.open(path)
            rows = reader.probe("history")
            count += len(rows)
            row = rows[3 * len(rows) // 4]
            bookmark = row["bookmark"]
            reader.follow("#" + bookmark)
            check(reader.target(".termin-history a") == row["current"], f"Wrong modern article for {bookmark}")
            reader.follow(".termin-history div:last-child a", path)
            selected = reader.js("""(() => {
                const link = document.querySelector(':target');
                const bounds = link.getBoundingClientRect();
                const header = document.querySelector('.md-header').getBoundingClientRect().bottom;
                return [link.id, bounds.top >= header - 1 && bounds.bottom <= innerHeight + 1,
                        Number(getComputedStyle(link).fontWeight) >= 600];
            })()""")
            check(selected == [bookmark, True, True], f"Return to {bookmark}: {selected}")
        print(f"  {count} history rows at {width}px")
        page = "termin-scene/ownership/index.html"
        for fragment in ("_5", "кто-удерживает-компонент"):
            reader.open(page + "#" + quote(fragment))
            reader.wait("document.querySelector(':target')?.closest('h2')?.id === 'кто-удерживает-компонент'")
            check(reader.js("""(() => {
                const top = document.querySelector(':target').closest('h2').getBoundingClientRect().top;
                return top >= document.querySelector('.md-header').getBoundingClientRect().bottom - 1 && top < innerHeight;
            })()"""), f"Hidden target #{fragment}")


def sources(reader: Reader) -> None:
    reader.size(1280)
    reader.open("diagnostics/remote/index.html")
    reader.follow("article a[href*='termin-profiler-remote/docs/index.md.html#']")
    check(reader.js("document.querySelector(':target')?.parentElement.textContent.trim()") ==
          "## Проверка двух процессов", "Wrong Markdown heading")
    reader.follow(".mentions a", "diagnostics/remote/index.html")
    check(reader.js("document.querySelector(':target')?.id") == "что-теряется-при-перегрузке",
          "Source backlink did not land on the referring section")

    reader.open("library-dependencies.html?module=termin-tween&kind=import")
    reader.js("document.querySelectorAll('details').forEach(item => item.open = true)")
    reader.follow("a[href*='#L'][href*='tween.py.html']")
    check("from termin.geombase import" in reader.js("document.querySelector(':target').textContent"),
          "Dependency proof points at the wrong line")
    reader.size(375)
    reader.wait("document.querySelector('.code').scrollWidth <= document.querySelector('.code').clientWidth")
    reader.click("#wrap")
    reader.wait("document.querySelector('.code').scrollWidth > document.querySelector('.code').clientWidth")
    check(reader.js("document.documentElement.scrollWidth <= innerWidth"), "No-wrap mode widened the entire page")

    reader.size(1340)
    reader.open("districts/index.html")
    reader.follow("#district-map li a[title][href*='#L']")
    check(reader.js("document.querySelector(':target')?.matches('.row')"), "Missing line in district evidence")

    # Look up the link by its role in the article. Its numeric line may change with the code.
    for width, query, section, label, expected in (
        (320, "input_sha256", "три-контрольные-суммы", "ключ", "base_inputs = {"),
        (1340, "куда делись 109 стадий", "куда-делись-109-стадий", "сборщик", "desired = {entry"),
    ):
        reader.size(width)
        reader.open("termin-app/index.html")
        open_search(reader, keyboard=False)
        enter(reader, query, section)
        link = reader.js(f"""Array.from(document.querySelectorAll('article a[href*="#L"]'))
            .find(a => a.textContent === {json.dumps(label)})?.getAttribute("href")""")
        check(link, f"No link for {label!r}")
        reader.follow(f'article a[href="{link}"]')
        line, visible = reader.js("""(() => {
            const row = document.querySelector('.row:target');
            const box = row.getBoundingClientRect();
            return [row.textContent, box.top >= 0 && box.top < innerHeight];
        })()""")
        check(visible and expected in line, f"{label!r} should show {expected!r}, found {line!r}")
    print("  article → Markdown heading → referring section, graph and matrix → code, search → article → line")


def navigation(reader: Reader) -> None:
    books(reader)
    history(reader)
    if reader.portable:
        sources(reader)
