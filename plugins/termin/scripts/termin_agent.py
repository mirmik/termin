#!/usr/bin/env python3
"""Locate a Termin SDK, generate an example, or connect to a project editor."""

from __future__ import annotations

import argparse
import codecs
import json
import os
import re
import shutil
import stat
import subprocess
import sys
import tempfile
from collections.abc import Iterator
from pathlib import Path
from typing import NoReturn


SERVER_NAME = "termin_agent_editor"
EXE_SUFFIX = ".exe" if os.name == "nt" else ""
PLUGIN = Path(__file__).resolve().parents[1]
BRIDGE = PLUGIN / "skills" / "termin-scene-authoring" / "scripts" / "generate_bridge.py"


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
    raise ValueError(f"No .terminproj found from {selector}; pass --project or run 'termin init' in a new project.")


def find_engine(project_root: Path, override: Path | None) -> Path:
    if override is not None:
        candidates = [override.expanduser().resolve(strict=True)]
    else:
        candidates = list(dict.fromkeys(
            candidate
            for directory in (project_root, *project_root.parents)
            for candidate in (directory, directory / "termin")
        ))
        # A launcher used from a checkout can serve projects elsewhere.
        # A cached installation can find an SDK exposed by 'task sdk:path'.
        if PLUGIN.parent.name == "plugins":
            candidates.append(PLUGIN.parent.parent)
        termin = shutil.which("termin" + EXE_SUFFIX)
        if termin:
            binary = Path(termin).resolve()
            if binary.parent.name == "bin" and binary.parent.parent.name == "sdk":
                candidates.append(binary.parents[2])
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


def run_example(descriptor: Path, bin_dir: Path, output: Path, preview: bool) -> int:
    python = str(bin_dir / ("termin_python" + EXE_SUFFIX))
    termin = str(bin_dir / ("termin" + EXE_SUFFIX))
    project = ["--project", str(descriptor)]
    scene = output / "Bridge.scene"
    commands = [
        [python, "-I", str(BRIDGE), *project, str(output)],
        [termin, "validate", str(scene), *project],
    ]
    if preview:
        commands.append([termin, "preview", str(scene), *project, "--output-dir", str(output / "views")])
    for command in commands:
        code = subprocess.call(command)
        if code:
            return code
    return 0


def _read_config(path: Path) -> bytes | None:
    try:
        return path.read_bytes()
    except FileNotFoundError:
        return None


def _staged_replace(path: Path, original: bytes | None, updated: bytes | None) -> None:
    if updated is None:  # Undo creation if the other config could not be written.
        if _read_config(path) != original:
            raise ValueError(f"{path} changed while configuring MCP; retry.")
        path.unlink()
        return

    path.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as file:
        staged = Path(file.name)
    try:
        staged.write_bytes(updated)
        if original is not None:
            staged.chmod(stat.S_IMODE(path.stat().st_mode))
        if _read_config(path) != original:
            raise ValueError(f"{path} changed while configuring MCP; retry.")
        staged.replace(path)
    finally:
        staged.unlink(missing_ok=True)


def _already_registered(settings: dict, section: str, command: list[str]) -> bool:
    servers = settings.get(section, {})
    if not isinstance(servers, dict):
        raise ValueError(f"{section} must be an object.")
    if SERVER_NAME not in servers:
        return False
    existing = servers[SERVER_NAME]
    if not isinstance(existing, dict):
        raise ValueError(f"{section}.{SERVER_NAME} must be an object.")
    if existing.get("command") == command[0] and existing.get("args") == command[1:]:
        return True
    raise ValueError(f"{SERVER_NAME} is already configured with a different command.")


def _codex_config(original: bytes | None, command: list[str]) -> bytes:
    import tomllib

    content = original or b""
    settings = tomllib.loads(content.decode("utf-8"))
    if _already_registered(settings, "mcp_servers", command):
        return content
    command_toml = json.dumps(command[0], ensure_ascii=False)
    args_toml = json.dumps(command[1:], ensure_ascii=False)
    entry = (
        f"[mcp_servers.{SERVER_NAME}]\n"
        f"command = {command_toml}\n"
        f"args = {args_toml}\n"
        "tool_timeout_sec = 60\n"
    )
    updated = (original + b"\n\n" if original else b"") + entry.encode("utf-8")
    tomllib.loads(updated.decode("utf-8"))
    return updated


_JSON_STRING_OR_COMMENT = re.compile(r'"(?:\\.|[^"\\])*"|//[^\r\n]*|/\*[\s\S]*?\*/')
_JSON_SPACE = re.compile(r"[ \t\r\n]*")


def _mask_comment(match: re.Match[str]) -> str:
    token = match.group()
    if token.startswith('"'):
        return token
    # Keep offsets and line numbers identical to the original document.
    return re.sub(r"[^\r\n]", " ", token)


def _member_offsets(document: str, opening: int) -> Iterator[tuple[str, int]]:
    """Yield root keys and value offsets in already validated, comment-masked JSON."""
    decoder = json.JSONDecoder()
    pos = _JSON_SPACE.match(document, opening + 1).end()
    while document[pos] != "}":
        key, end = decoder.raw_decode(document, pos)
        pos = _JSON_SPACE.match(document, document.index(":", end) + 1).end()
        yield key, pos
        _, end = decoder.raw_decode(document, pos)
        pos = _JSON_SPACE.match(document, end).end()
        if document[pos] == ",":
            pos = _JSON_SPACE.match(document, pos + 1).end()


def _invalid_json_constant(token: str) -> NoReturn:
    raise ValueError(f"{token} is not valid JSON.")


def _qwen_config(original: bytes | None, command: list[str]) -> bytes:
    entry = {"command": command[0], "args": command[1:]}
    if original is None:
        settings = {"mcpServers": {SERVER_NAME: entry}}
        return (json.dumps(settings, ensure_ascii=False, indent=2) + "\n").encode("utf-8")

    text = original.decode("utf-8-sig")
    document = _JSON_STRING_OR_COMMENT.sub(_mask_comment, text)
    settings = json.loads(document, parse_constant=_invalid_json_constant)
    if not isinstance(settings, dict):
        raise ValueError("settings must be a JSON object.")
    if _already_registered(settings, "mcpServers", command):
        return original

    # Insert one member. All original bytes, including comments and formatting
    # around unrelated keys, remain in their original order.
    opening = document.index("{")
    if "mcpServers" in settings:
        opening = dict(_member_offsets(document, opening))["mcpServers"]
        container = settings["mcpServers"]
        member = {SERVER_NAME: entry}
    else:
        container = settings
        member = {"mcpServers": {SERVER_NAME: entry}}

    newline = "\r\n" if "\r\n" in text else "\n"
    line_start = text.rfind("\n", 0, opening) + 1
    indent = re.match(r"[ \t]*", text[line_start:opening]).group()
    lines = json.dumps(member, ensure_ascii=False, indent=2).split("\n")[1:-1]
    insert = "".join(newline + indent + line for line in lines)
    if container:
        insert += ","
    rest = text[opening + 1:]
    if not rest.startswith(("\n", "\r")):
        insert += newline + indent
    updated = text[:opening + 1] + insert + rest
    encoding = "utf-8-sig" if original.startswith(codecs.BOM_UTF8) else "utf-8"
    return updated.encode(encoding)


def configure_mcp(project: Path, command: list[str]) -> tuple[Path, Path]:
    codex = project / ".codex" / "config.toml"
    qwen = project / ".qwen" / "settings.json"
    changes = []
    for path, prepare in ((codex, _codex_config), (qwen, _qwen_config)):
        original = _read_config(path)
        try:
            updated = prepare(original, command)
        except ValueError as error:
            raise ValueError(f"{path}: {error}") from error
        if updated != original:
            changes.append((path, original, updated))

    applied = []
    try:
        for path, original, updated in changes:
            _staged_replace(path, original, updated)
            applied.append((path, original, updated))
    except (OSError, ValueError) as write_error:
        for path, original, updated in reversed(applied):
            try:
                _staged_replace(path, updated, original)
            except (OSError, ValueError) as rollback_error:
                raise ValueError(f"{write_error}; could not restore {path}: {rollback_error}") from rollback_error
        raise
    return codex, qwen


def main() -> int:
    # Shared parent so --project/--engine-root work both before and after the
    # action; SUPPRESS keeps a value given before the action from being
    # overwritten by the subparser default on Python 3.10.
    common = argparse.ArgumentParser(add_help=False)
    common.add_argument("--project", type=Path, default=argparse.SUPPRESS, help="Project file or directory; defaults to the current directory.")
    common.add_argument("--engine-root", type=Path, default=argparse.SUPPRESS, help="Engine checkout containing the built SDK.")
    parser = argparse.ArgumentParser(description=__doc__, parents=[common])
    actions = parser.add_subparsers(dest="action", required=True)
    actions.add_parser("doctor", parents=[common], help="Locate the project, SDK tools, handbook search, guides, examples and editor broker.")
    example = actions.add_parser("example", parents=[common], help="Generate, validate and preview a bridge and prefab.")
    example.add_argument("output", type=Path, help="New or empty trial directory")
    example.add_argument("--no-preview", action="store_true", help="Generate and validate without a render device")
    actions.add_parser("setup-mcp", parents=[common], help="Register the bound broker in the project's Codex and Qwen configs.")
    editor = actions.add_parser("editor", parents=[common], help="Call the broker with strict project selection.")
    editor.add_argument("--session", type=Path, help="Use an explicit editor session file.")
    editor.add_argument("--instance", help="Select an editor instance from the SDK registry.")
    editor.add_argument("arguments", nargs=argparse.REMAINDER)
    engine_default = os.environ.get("TERMIN_AGENT_ENGINE")
    args = parser.parse_args(namespace=argparse.Namespace(
        project=Path.cwd(),
        engine_root=Path(engine_default) if engine_default is not None else None,
    ))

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

        if args.action == "example":
            return run_example(descriptor, bin_dir, args.output.expanduser().resolve(), not args.no_preview)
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
            for path in configure_mcp(project, [*command, "serve"]):
                print(path)
            return 0
        print(json.dumps({
            "project_file": str(descriptor),
            "engine_root": str(engine),
            "sdk_root": str(sdk),
            "termin": str(bin_dir / ("termin" + EXE_SUFFIX)),
            "termin_python": str(python),
            "termin_editor": str(bin_dir / ("termin_editor" + EXE_SUFFIX)),
            "docs_index": str(engine / "docs.md"),
            "docs_search_command": ["task", "--dir", str(engine), "docs:search", "--"],
            "scene_guide": str(engine / "docs" / "scene-generation.md"),
            "scene_example": str(BRIDGE),
            "player_guide": str(engine / "editor" / "termin-app" / "docs" / "source-player.md"),
            "capture_guide": str(engine / "docs" / "diagnostics" / "player-series.md"),
            "capture_example": str(engine / "docs" / "diagnostics" / "player_series.py"),
            "lighting_guide": str(engine / "docs" / "render" / "bake-lighting.md"),
            "lightmap_guide": str(engine / "docs" / "render" / "lightmaps.md"),
            "lighting_example": str(BRIDGE.with_name("generate_lighting.py")),
            "indirect_example": str(BRIDGE.with_name("generate_indirect.py")),
            "room_example": str(BRIDGE.with_name("generate_room.py")),
            "editor_guide": str(engine / "editor" / "termin-app" / "docs" / "editor-mcp.md"),
            "mcp_command": [*command, "serve"],
        }, ensure_ascii=False, indent=2))
        return 0
    except (OSError, ValueError) as error:
        print(f"termin-agent: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
