"""What a reader can reach by typing a name, a phrase or a historical issue number."""

from urllib.parse import unquote

from docs_links import read_catalogue
from .edition import sites
from .browser import Reader, check


FIRST = {
    "global_position": "termin-scene/transforms",
    "local_position()": "termin-scene/transforms",
    "transform_direction": "termin-scene/transforms",
    "add_component": "termin-scene/components",
    "MeshRenderer": "render/items",
    "MeshComponent": "assets/meshes",
    "tc_scene_handle": "termin-scene/api",
    "переключить сцену": "engine/world",
    "find_entity_by_name": "termin-scene/handles",
    "raycast_closest": "termin-collision/rays",
    "CameraComponent": "render/camera",
    "WorldController": "engine/world",
    "C#": "embedding/csharp",
    "task docs:build": "building/tasks",
    "как устроена документация": "documentation-system",
    "Как писать о Termin": "writing-guide",
    "Ferry8": "port",
    "куда делись 109 стадий": "render/artifacts",
    "input_sha256": "render/artifacts",
}
HISTORY = {
    "#47": "47-qopt-effective-dynamic-system",
    "#100": "81100-nanobind-leak-reports",
    "#77": "7734119-player-shutdownfinalization",
    "#48": "48-fast-math-and-infinity-semantics",
}


def open_search(reader: Reader, *, keyboard: bool = True) -> None:
    if keyboard:
        reader.key("/")
    else:
        reader.click("#reader-open")
    reader.wait("document.querySelector('#reader').open && document.activeElement.matches('#reader input')"
                " && document.querySelector('#reader output').textContent.startsWith('Статей в поиске')")
    reader.verify()


def query(reader: Reader, text: str) -> list[str]:
    # The number of results may stay unchanged. Wait for a new rendering, not a guessed debounce delay.
    reader.js("""(() => {
        const input = document.querySelector('#reader input');
        input.focus();
        input.select();
        const status = document.querySelector('#reader output');
        const observer = new MutationObserver(() => {
            observer.disconnect();
            status.dataset.refreshed = 'yes';
        });
        delete status.dataset.refreshed;
        observer.observe(status, {childList:true});
    })()""")
    reader.call("Input.insertText", {"text": text})
    reader.wait("document.querySelector('#reader output').dataset.refreshed === 'yes'")
    links = reader.js("Array.from(document.querySelectorAll('#reader ol a'), a => a.href)")
    check(all(link.startswith(reader.base) for link in links), f"Nonlocal result for {text}: {links}")
    hits = [unquote(url.removeprefix(reader.base)) for url in links]
    check(len({link.split('#')[0] for link in hits}) == len(hits), f"Duplicate article for {text}: {hits}")
    return hits


def first(reader: Reader, text: str) -> str:
    hits = query(reader, text)
    expected = FIRST[text] + "/index.html"
    check(hits and hits[0].partition("#")[0] == expected, f"{text!r}: wanted {expected}, found {hits[:3]}")
    return hits[0]


def enter(reader: Reader, text: str, heading: str) -> None:
    hit = first(reader, text)
    check(hit.partition("#")[2] == heading, f"{text!r}: expected section #{heading}, got {hit}")
    url = reader.target("#reader ol a")
    reader.key("Enter")
    reader.arrived(url)
    check(reader.js("document.querySelector(':target')?.id") == heading, f"Missing target #{heading}")


def search(reader: Reader) -> None:
    indexes = sites()
    articles = [a for path in indexes for a in read_catalogue(reader.root / path / "search/reader.js")]
    current = sum(not entry["archive"] for entry in articles)
    for i, path in enumerate(indexes):
        reader.size((320, 1160, 760, 390, 1100)[i % 5], dark=i % 2 == 0)
        reader.open("index.html" if path == "." else path + "/index.html")
        open_search(reader, keyboard=False)
        status = reader.js("document.querySelector('#reader output').textContent")
        check(status.endswith(f": {current}"), f"Unexpected article count {status}, expected {current}")
        first(reader, "task docs:build")
        check(reader.js("Array.from(document.querySelectorAll('#reader, #reader .reader-scroll'))"
                        ".every(el => el.scrollWidth <= el.clientWidth + 1)"), "Search pane overflow")
        check(not query(reader, "qlqzxyq__nothing"), "Expected no matches")
        reader.click("#reader .reader-tools button")
        check(reader.js("!document.querySelector('#reader').open"), "Cannot dismiss search by clicking")

    reader.size(1340)
    reader.open("termin-app/play/index.html")
    open_search(reader)
    for term in FIRST:
        if term != "global_position":
            first(reader, term)
    enter(reader, "global_position", "локальные-данные-и-мировые-координаты")
    open_search(reader)
    batch = len(query(reader, "Сцена"))
    check(batch and reader.js("!document.querySelector('.reader-more').hidden"), "No second result page")
    for _ in range(batch + 2):
        reader.key("ArrowDown")
    check(reader.js("Array.from(document.querySelectorAll('#reader li a')).indexOf(document.activeElement)") == batch + 1,
          "The keyboard did not advance to the next batch")
    for _ in range(batch + 2):
        reader.key("ArrowUp")
    check(reader.js("document.activeElement.matches('#reader input')"), "ArrowUp did not return to the search field")
    reader.key("Escape")
    check(reader.js("!document.querySelector('#reader').open"), "Escape did not dismiss search")

    for width in (320, 1340):
        reader.size(width)
        reader.open("index.html")
        open_search(reader)
        reader.js("""(() => {
            const scope = document.querySelector('#reader select');
            scope.value = 'archive';
            scope.dispatchEvent(new Event('change'));
        })()""")
        status = reader.js("document.querySelector('#reader output').textContent")
        check(status.endswith(f": {len(articles) - current}"), f"Unexpected history count {status}")
        for ticket, target in HISTORY.items():
            hits = query(reader, ticket)
            check(f"longrun_logs/2026-06-26-bug-batch/index.html#{target}" in hits, f"{ticket}: {hits}")
    print(f"  {len(indexes)} books, {len(FIRST)} first results, {len(HISTORY)} history queries, keyboard and pointer")
