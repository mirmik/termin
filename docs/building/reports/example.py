"""Store two CTest execution manifests for local use by reports.js.

python3 example.py pr/ctest-execution-manifest.json full/ctest-execution-manifest.json > example.js
"""

import json
from pathlib import Path
import sys


def read(path):
    doc = json.loads(path.read_bytes())
    if doc["schema"] != 2 or doc["executor"] != "ctest" or doc["kind"] != "termin-test-execution":
        raise ValueError(f"{path}: expected a CTest execution manifest (schema 2)")
    reg = doc["details"]["registrations"]
    if reg["failed"] or any("reason" in item for item in reg["executed"]):
        raise ValueError(f"{path}: use a successful run for the handbook")
    # Compact the repeated name/suite/capability columns. Unpack directly
    # to the same shape as a local execution manifest in the browser.
    selected = {row["name"] for row in reg["selected"]}
    groups = {}
    for key in ("executed", "skipped"):
        for row in reg[key]:
            meta = (row["module"], row["suite_id"], tuple(row["capabilities"]),
                    key, row["name"] in selected, row.get("reason", ""))
            groups.setdefault(meta, []).append(row["name"])
    keep = {key: doc[key] for key in ("kind", "schema", "executor", "profile", "sdk_profile", "platform")}
    return [keep, [[*group, names] for group, names in groups.items()]]


if __name__ == "__main__":
    first, second = sys.argv[1:]
    items = [read(Path(first)), read(Path(second))]
    print("// Generated from two local CTest runs with example.py.")
    print("const terminCTestExample = " + json.dumps(items, separators=(",", ":")) + """.map(([head, groups]) => {
  const registrations = {selected:[], executed:[], skipped:[], failed:[]};
  for (const [module, suite_id, capabilities, key, planned, reason, names] of groups) {
    for (const name of names) {
      const row = {name, module, suite_id, capabilities};
      if (planned) registrations.selected.push(row);
      registrations[key].push(reason ? {...row, reason} : row);
    }
  }
  return {...head, details:{registrations}};
});""")
