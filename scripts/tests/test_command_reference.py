"""Keep the public command index and its host filter aligned with Task."""

from pathlib import Path
import re

import yaml


ROOT = Path(__file__).resolve().parents[2]
LABELS = {
    (): "—",
    ("linux",): "Linux",
    ("windows",): "Windows",
    ("linux", "windows"): "Linux и Windows",
    ("linux/amd64",): "Linux x86-64",
}


def test_command_reference_covers_public_tasks_and_platforms() -> None:
    root = yaml.safe_load((ROOT / "Taskfile.yml").read_text(encoding="utf-8"))
    taskfiles = [root]
    for include in root["includes"].values():
        assert include["flatten"], "The public task names in the index are unqualified"
        taskfiles.append(yaml.safe_load((ROOT / include["taskfile"]).read_text(encoding="utf-8")))

    expected = {}
    for taskfile in taskfiles:
        for name, spec in taskfile["tasks"].items():
            if name == "default" or spec.get("internal"):
                continue
            assert name not in expected, f"Duplicate task {name}"
            platforms = tuple(sorted(spec.get("platforms", [])))
            assert platforms in LABELS, f"Add the host filter and label for {name}: {platforms}"
            expected[name] = LABELS[platforms]

    commands = (ROOT / "docs/building/tasks.md").read_text(encoding="utf-8")
    rows = re.findall(r"^\| `task ([^\s`]+)` \| ([^|]+) \| \S", commands, re.MULTILINE)
    assert len(rows) == len(dict(rows)), "Duplicate command in docs/building/tasks.md"
    assert dict(rows) == expected
