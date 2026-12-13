"""Cross-check interactive indexes against their own published rows and dependency evidence."""

from .browser import Reader, check


def catalogues(reader: Reader) -> None:
    for name in ("modules", "building/tasks", "python-package-naming", "render/stages",
                 "districts", "library-dependencies"):
        path = name + (".html" if name == "library-dependencies" else "/index.html")
        script = {"render/stages": "stages", "districts": "matrix", "library-dependencies": "graph"}.get(name, "catalogue")
        results = []
        for width in (1340, 320):
            reader.size(width, dark=width == 320)
            reader.open(path)
            results.append(reader.probe(script, base=reader.base, portable=reader.portable))
            reader.verify()
        check(results[0] == results[1], f"{name}: inconsistent results on the phone and desktop: {results}")
        rows, operations = results[0]
        units = "selections", "proof links"
        if script in {"catalogue", "stages"}:
            units = "rows", "queries"
        print(f"  {name}: {rows} {units[0]}, {operations} {units[1]} at each width")
