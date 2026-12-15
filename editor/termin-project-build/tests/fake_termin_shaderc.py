#!/usr/bin/env python3
"""Small shaderc stand-in shared by CLI and in-process desktop package tests."""

import json
from pathlib import Path
import sys


def compile_stage(argv):
    source = Path(argv[argv.index("--input") + 1]).read_text(encoding="utf-8")
    output = Path(argv[argv.index("--output") + 1])
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_bytes(b"SPIRV")
    resources = []
    for declaration, name, kind, scope in (
        ("ConstantBuffer<PerFrame> per_frame", "per_frame", "constant_buffer", "frame"),
        ("ConstantBuffer<ShadowPushData> shadow_draw", "shadow_draw", "constant_buffer", "draw"),
        ("ConstantBuffer<MaterialParams> material", "material", "constant_buffer", "material"),
        ("Sampler2D u_input", "u_input", "texture", "transient"),
    ):
        if declaration in source:
            resources.append({"name": name, "kind": kind, "scope": scope})
    Path(f"{output}.layout.json").write_text(
        json.dumps({"version": 1, "resources": resources}, indent=2), encoding="utf-8",
    )


if __name__ == "__main__":
    compile_stage(sys.argv)
