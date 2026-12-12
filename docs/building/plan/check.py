"""On Linux, capture the paths of 72 native build plans without starting a build."""

import json
import os
from pathlib import Path
import subprocess


ROOT = Path(__file__).resolve().parents[3]


def plan(stage, profile, debug, custom_build, custom_sdk):
    command = ["task", "build"]
    options = []
    if stage == "sdk":
        if profile != "full":
            command[1] += ":" + profile
    else:
        command[1] += ":" + stage
        options.append("--profile=" + profile)
    if debug:
        options.append("--debug")
    command.extend(["--", *options, "--dry-run"])
    env = os.environ.copy()
    assignments = []
    for key, path, custom in [
        ("BUILD_DIR", "build/other/cmake", custom_build),
        ("SDK_PREFIX", "build/other/sdk", custom_sdk),
    ]:
        env.pop(key, None)
        if custom:
            env[key] = str(ROOT / path)
            assignments.append(f'{key}="$PWD/{path}"')
    output = subprocess.run(
        command, cwd=ROOT, env=env, text=True, stdout=subprocess.PIPE, check=True,
    ).stdout
    fields = {}
    for line in output.splitlines()[:3]:
        key, _, value = line.partition(":")
        fields[key] = value.strip()
    if fields["SDK profile"] != profile:
        raise RuntimeError(f"Unexpected profile for {command}: {fields}")
    return {
        "command": " ".join(assignments + command),
        "cmake": Path(fields["Build dir"]).relative_to(ROOT).as_posix(),
        "sdk": Path(fields["SDK prefix"]).relative_to(ROOT).as_posix(),
    }


if __name__ == "__main__":
    results = [
        plan(stage, profile, debug, build_dir, sdk_prefix)
        for stage in ("sdk", "cpp", "bindings")
        for profile in ("full", "graphics", "core")
        for debug in (False, True)
        for build_dir in (False, True)
        for sdk_prefix in (False, True)
    ]
    print(json.dumps(results, indent=2))
