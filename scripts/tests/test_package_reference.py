"""Cross-check the reader's package index against real source roots and ownership."""
from collections import Counter
import json
from pathlib import Path
import re


ROOT = Path(__file__).resolve().parents[2]


def test_package_index_has_one_source_owner_and_subject_per_module() -> None:
    data = json.loads((ROOT / "build-system/districts.json").read_text(encoding="utf-8"))
    expected = {
        f"{district['root']}/{package}": district["id"]
        for district in data["districts"] for package in district["packages"]
    }
    modules = json.loads((ROOT / "build-system/modules.json").read_text(encoding="utf-8"))
    for entry in modules["modules"]:
        if "group" not in entry["kinds"] and entry["path"] not in expected:
            expected[entry["path"]] = None

    contents = (ROOT / "docs/modules.md").read_text(encoding="utf-8")
    rows = []
    for line in contents.splitlines():
        if not line.startswith("| ") or "github.com/mirmik/termin/tree/master/" not in line:
            continue
        _, name, district, subject, _ = (cell.strip() for cell in line.split("|"))
        source = re.search(r"\[`([\w-]+)`\]\(https://github.com/mirmik/termin/tree/master/([\w/-]+)\)", name)
        assert source, line
        module, path = source.groups()
        rows.append(path)
        assert Path(path).name == module and (ROOT / path).is_dir()
        assert f'id="{module}"' in name and f"(library-dependencies.html?module={module})" in name
        owner = expected[path]
        if owner is None:
            assert district == "Вне районов"
        else:
            assert district == f"[{owner.capitalize()}](districts/{owner}/toolbox.md)"
        assert re.search(r"\]\((?:[^):]+\.md(?:#[^)]+)?|https://mirmik.github.io/termin/[^)]+)\)", subject), line
    assert Counter(rows) == Counter(expected.keys())


def test_python_index_follows_the_installation_order_and_profile_selection() -> None:
    manifest = json.loads((ROOT / "build-system/packages.json").read_bytes())["packages"]
    profiles = json.loads((ROOT / "build-system/sdk-profiles.json").read_bytes())["profiles"]
    selected = {profile["id"]: profile["python_packages"] for profile in profiles}
    assert set(selected) == {"core", "graphics", "full"}
    source = (ROOT / "docs/python-package-naming.md").read_text(encoding="utf-8")
    rows = [line for line in source.splitlines() if line.startswith('| <span id="')]
    assert len(rows) == len(manifest)
    seen = set()
    for entry, line in zip(manifest, rows, strict=True):
        _, title, supported, imports, _ = (cell.strip() for cell in line.split("|"))
        path = entry["path"]
        dist = entry["distribution"]
        assert title == f'<span id="{dist}"></span>`{dist}`<br>[{path}](modules.md#{Path(path).name})'
        expected = [
            name.capitalize() for name in ("core", "graphics", "full")
            if selected[name] is None or path in selected[name]
        ]
        assert supported.split(", ") == expected
        for quoted in imports.split("<br>"):
            name = quoted.strip("`")
            assert quoted == f"`{name}`" and all(part.isidentifier() for part in name.split("."))
            assert name not in seen, name
            seen.add(name)


def test_editorial_map_connects_each_district_package_to_documented_subjects() -> None:
    districts = json.loads((ROOT / "build-system/districts.json").read_bytes())["districts"]
    expected = Counter(
        (district["id"], Path(package).name)
        for district in districts for package in district["packages"]
    )
    path = ROOT / "docs/editorial/map.md"
    topics: set[str] = set()
    used: set[str] = set()
    packages = Counter()
    for line in path.read_text(encoding="utf-8").splitlines():
        if not line.startswith("| "):
            continue
        cells = [part.strip() for part in line.strip("|").split("|")]
        if cells[0].isdecimal():
            number, title, description, _ = cells
            assert number not in topics, line
            topics.add(number)
            assert re.fullmatch(r"\[[^]]+\]\([^)]+\.md(?:#[^)]+)?\)", title), title
            for article in re.findall(r"\]\(([^)#]+)", title + description):
                assert (path.parent / article).is_file(), (number, article)
        elif len(cells) == 3 and cells[1][:1].isdigit():
            district, references, names = cells
            used.update(part.strip() for part in references.split(","))
            for package in re.findall(r"`([\w-]+)`", names):
                packages[district.lower(), package] += 1
    assert topics == used
    assert packages == expected
