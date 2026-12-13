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
