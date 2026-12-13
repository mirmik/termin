"""Reproduce the handbook's TPLT examples with the installed Full SDK."""

import argparse
import base64
import hashlib
import json
from pathlib import Path
import tempfile
from uuid import NAMESPACE_URL, uuid5

from termin.player import open_authoring_project


def build(root, key, name, depth):
    from termin.default_assets.render.pipeline_asset import PipelineAsset

    uuid = str(uuid5(NAMESPACE_URL, "termin-docs:beam/" + key))
    document = {
        "uuid": uuid,
        "name": name,
        "passes": [{
            "type": "ColorPass",
            "pass_name": "Стекло",
            "data": {"phase_mark": "opaque", "output_res": "beam"},
        }],
        "pipeline_specs": [{
            "resource": "beam", "resource_type": "fbo",
            "size": [800, 600], "format": "RGBA16_FLOAT",
            "has_color": True, "has_depth": True,
            "clear_color": [0.125, 0.25, 0.5, 1.0], "clear_depth": depth,
        }],
        "targets": [{"export_name": "light", "color_content": "display_linear"}],
        "resource_views": {"light": {"parent": "beam", "attachment": "color"}},
        "fbo_compositions": {"joined": {"color": "light", "depth": "beam"}},
    }
    source = root / (name + ".pipeline")
    source.write_text(json.dumps(document, ensure_ascii=False, indent=2), encoding="utf-8")
    asset = PipelineAsset(name=name, source_path=source, uuid=uuid)
    try:
        template = asset.canonical_resource
        if template is None or template.uuid != uuid:
            raise RuntimeError(f"No template for {uuid}")
        payload = template.serialize()
        return {
            "uuid": uuid,
            "sha256": hashlib.sha256(payload).hexdigest(),
            "data": base64.b64encode(payload).decode("ascii"),
        }
    finally:
        asset.unload()


def samples():
    with tempfile.TemporaryDirectory() as work:
        root = Path(work)
        project = root / "Beacon.terminproj"
        project.write_text('{"name": "Beacon", "version": 1}', encoding="utf-8")
        with open_authoring_project(project):
            first = build(root, "first", "Маяк", 0.75)
            second = build(root, "second", "Маяк", 0.75)
            shorter = build(root, "first", "Port", 0.75)
            change = build(root, "first", "Маяк", 0.50)
    if first["uuid"] == second["uuid"] or first["data"] != second["data"]:
        raise RuntimeError("The identity experiment no longer holds")
    return [first, second, shorter, change]


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path, help="directory for samples.js and four pipeline descriptors")
    args = parser.parse_args()
    records = samples()
    args.output.mkdir(parents=True, exist_ok=True)
    for i, record in enumerate(records, 1):
        content = base64.b64decode(record["data"])
        print(i, record["uuid"], len(content), record["sha256"])
        (args.output / f"{i}.pipeline-template").write_bytes(content)
    (args.output / "samples.js").write_text(
        'document.getElementById("tplt").samples = ' + json.dumps(records, indent=2) + ";\n",
        encoding="utf-8",
    )
