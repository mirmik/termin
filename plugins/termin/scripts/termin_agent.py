#!/usr/bin/env python3
"""Find a Termin project and use the broker from its engine checkout."""

from __future__ import annotations

import argparse
import json
import os
import stat
import subprocess
import sys
import tempfile
from pathlib import Path


SERVER_NAME = "termin_agent_editor"
EXE_SUFFIX = ".exe" if os.name == "nt" else ""


def project_file(selector: Path) -> Path:
    selector = selector.expanduser().resolve(strict=True)
    if selector.is_file():
        if selector.suffix != ".terminproj":
            raise ValueError(f"Expected a .terminproj file: {selector}")
        return selector

    for directory in (selector, *selector.parents):
        projects = sorted(path for path in directory.glob("*.terminproj") if path.is_file())
        if len(projects) == 1:
            return projects[0]
        if projects:
            raise ValueError(f"Multiple .terminproj files in {directory}; select a project directory with one descriptor.")
    raise ValueError(f"No .terminproj found from {selector}; pass --project.")


def find_engine(project_root: Path, override: Path | None) -> Path:
    if override is not None:
        candidates = [override.expanduser().resolve(strict=True)]
    else:
        candidates = dict.fromkeys(
            candidate
            for directory in (project_root, *project_root.parents)
            for candidate in (directory, directory / "termin")
        )
    for candidate in candidates:
        if not (candidate / "scripts" / "termin-editor-mcp").is_file():
            continue
        bin_dir = candidate / "sdk" / "bin"
        required = ("termin", "termin_python", "termin_editor")
        missing = [name for name in required if not (bin_dir / (name + EXE_SUFFIX)).is_file()]
        if missing:
            raise ValueError(f"SDK is incomplete at {bin_dir}: missing {', '.join(missing)}. Run task build in {candidate}.")
        return candidate.resolve()
    raise ValueError("Termin checkout not found; pass --engine-root or set TERMIN_AGENT_ENGINE.")


def configure_mcp(project: Path, command: list[str]) -> Path:
    import tomllib

    path = project / ".codex" / "config.toml"
    original = path.read_bytes() if path.exists() else None
    servers = tomllib.loads((original or b"").decode("utf-8")).get("mcp_servers", {})
    server = servers.get(SERVER_NAME)
    if server is not None:
        if server.get("command") == command[0] and server.get("args") == command[1:]:
            return path
        raise ValueError(f"{path} already configures {SERVER_NAME} with a different command; review that entry.")
    command_toml = json.dumps(command[0], ensure_ascii=False)
    args_toml = json.dumps(command[1:], ensure_ascii=False)
    entry = (
        f"[mcp_servers.{SERVER_NAME}]\n"
        f"command = {command_toml}\n"
        f"args = {args_toml}\n"
        "tool_timeout_sec = 60\n"
    )
    # Validate that the appended table is compatible with the existing config.
    updated = (original + b"\n\n" if original else b"") + entry.encode("utf-8")
    tomllib.loads(updated.decode("utf-8"))
    path.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as file:
        staged = Path(file.name)
    try:
        staged.write_bytes(updated)
        if original is not None:
            staged.chmod(stat.S_IMODE(path.stat().st_mode))
        if (path.read_bytes() if path.exists() else None) != original:
            raise ValueError(f"{path} changed while configuring MCP; retry.")
        staged.replace(path)
    finally:
        staged.unlink(missing_ok=True)
    return path


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--project", type=Path, default=Path.cwd(), help="Project file or directory; defaults to the current directory.")
    parser.add_argument("--engine-root", type=Path, default=os.environ.get("TERMIN_AGENT_ENGINE"), help="Engine checkout containing the built SDK.")
    actions = parser.add_subparsers(dest="action", required=True)
    actions.add_parser("doctor", help="Print the resolved project, SDK executables and broker.")
    actions.add_parser("setup-mcp", help="Register the bound broker in the project's Codex config.")
    editor = actions.add_parser("editor", help="Call the broker with strict project selection.")
    editor.add_argument("--session", type=Path, help="Use an explicit editor session file.")
    editor.add_argument("--instance", help="Select an editor instance from the SDK registry.")
    editor.add_argument("arguments", nargs=argparse.REMAINDER)
    args = parser.parse_args()

    try:
        descriptor = project_file(args.project)
        project = descriptor.parent
        if sum(path.is_file() for path in project.glob("*.terminproj")) != 1:
            raise ValueError(f"{project} must contain exactly one .terminproj to identify its editor session.")
        engine = find_engine(project, args.engine_root)
        sdk = engine / "sdk"
        bin_dir = sdk / "bin"
        python = bin_dir / ("termin_python" + EXE_SUFFIX)
        helper = engine / "scripts" / "termin-editor-mcp"
        command = [str(python), str(helper), "--project", str(project), "--strict-project"]

        if args.action == "editor":
            if not args.arguments or args.arguments[0].startswith("-"):
                raise ValueError("Pass a broker command after editor, for example editor editor-state.")
            if args.session is not None:
                command.extend(["--session", str(args.session.resolve(strict=True))])
            if args.instance is not None:
                command.extend(["--instance", args.instance])
            return subprocess.call([*command, *args.arguments])
        if args.action == "setup-mcp":
            if sys.version_info < (3, 11):
                return subprocess.call([
                    str(python), str(Path(__file__).resolve()),
                    "--project", str(descriptor), "--engine-root", str(engine), "setup-mcp",
                ])
            print(configure_mcp(project, [*command, "serve"]))
            return 0
        print(json.dumps({
            "project_file": str(descriptor),
            "engine_root": str(engine),
            "sdk_root": str(sdk),
            "termin": str(bin_dir / ("termin" + EXE_SUFFIX)),
            "termin_python": str(python),
            "termin_editor": str(bin_dir / ("termin_editor" + EXE_SUFFIX)),
            "mcp_command": [*command, "serve"],
        }, ensure_ascii=False, indent=2))
        return 0
    except (OSError, ValueError) as error:
        print(f"termin-agent: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
