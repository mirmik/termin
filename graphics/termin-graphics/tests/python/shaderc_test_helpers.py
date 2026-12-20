import json
import os
import shutil
import subprocess
import struct
from pathlib import Path

import pytest


def _shader_tool(variable: str, installed: Path, *, search_path: bool = False) -> Path:
    explicit = os.environ.get(variable)
    if explicit:
        path = Path(explicit)
    elif search_path and (found := shutil.which(installed.name)):
        path = Path(found)
    else:
        path = installed
        if not path.is_file():
            pytest.skip(f"shader tool is not installed: {path}")
    if not path.is_file() or not os.access(path, os.X_OK):
        pytest.fail(f"{variable} is not an executable file: {path}")
    return path.resolve()


def _resolve_slangc(*, search_path: bool = True) -> Path:
    root = Path(__file__).resolve().parents[4]
    lock = json.loads((root / "build-system/slang-toolchain-lock.json").read_text(encoding="utf-8"))
    executable = "slangc.exe" if os.name == "nt" else "slangc"
    installed = root / "build/toolchains" / f"slang-{lock['version']}" / "bin" / executable
    return _shader_tool("TERMIN_SLANGC", installed, search_path=search_path)


def _termin_shaderc() -> Path:
    explicit = os.environ.get("TERMIN_SHADERC")
    if not explicit:
        pytest.fail("TERMIN_SHADERC must point to the compiler built by the current C++ test graph")
    compiler = Path(explicit)
    if not compiler.is_file() or not os.access(compiler, os.X_OK):
        pytest.fail(f"TERMIN_SHADERC is not an executable file: {compiler}")
    return compiler


def _spirv_fixture(*names: str) -> bytes:
    """Instruction stream for structural checks, with one active descriptor per name."""
    words = [0x07230203, 0x00010500, 0, len(names) + 1, 0]
    for resource_id, name in enumerate(names, 1):
        raw = name.encode("utf-8") + b"\0"
        raw += b"\0" * (-len(raw) % 4)
        label = struct.unpack(f"<{len(raw) // 4}I", raw)
        words += [((len(label) + 2) << 16) | 5, resource_id, *label]  # OpName
        words += [(4 << 16) | 71, resource_id, 33, resource_id - 1]  # Binding
        words += [(4 << 16) | 71, resource_id, 34, 0]  # DescriptorSet
    return struct.pack(f"<{len(words)}I", *words)


_FAKE_SLANGC_HEADER = (
    "#!/usr/bin/env python3\n"
    "import json, os, pathlib, struct, sys\n"
    "if '-no-codegen' in sys.argv and '-reflection-json' not in sys.argv: raise SystemExit(0)\n"
)


def _write_fake_slangc(
    path: Path, *, exit_code: int = 0, spirv_resources: tuple[str, ...] = ()
) -> Path:
    path.write_text(
        _FAKE_SLANGC_HEADER
        + "args_path = os.environ.get('FAKE_SLANGC_ARGS')\n"
        "if args_path:\n"
        "    pathlib.Path(args_path).write_text(json.dumps(sys.argv[1:]), encoding='utf-8')\n"
        f"exit_code = {exit_code}\n"
        "if exit_code != 0:\n"
        "    sys.stderr.write('fake slangc failure\\n')\n"
        "    raise SystemExit(exit_code)\n"
        "out = pathlib.Path(sys.argv[sys.argv.index('-o') + 1])\n"
        "reflection = pathlib.Path(sys.argv[sys.argv.index('-reflection-json') + 1])\n"
        "reflection.write_text(json.dumps({'parameters': []}), encoding='utf-8')\n"
        "target = sys.argv[sys.argv.index('-target') + 1]\n"
        "out.parent.mkdir(parents=True, exist_ok=True)\n"
        f"out.write_bytes({_spirv_fixture(*spirv_resources)!r} if target == 'spirv' else ('FAKE-' + target).encode('ascii'))\n",
        encoding="utf-8",
    )
    path.chmod(0o755)
    return path


def _write_fake_fxc(path: Path, *, exit_code: int = 0) -> Path:
    path.write_text(
        "#!/usr/bin/env python3\n"
        "import json, os, pathlib, sys\n"
        "args_path = os.environ.get('FAKE_FXC_ARGS')\n"
        "if args_path:\n"
        "    pathlib.Path(args_path).write_text(json.dumps(sys.argv[1:]), encoding='utf-8')\n"
        f"exit_code = {exit_code}\n"
        "if exit_code != 0:\n"
        "    sys.stderr.write('fake fxc failure\\n')\n"
        "    raise SystemExit(exit_code)\n"
        "out = pathlib.Path(sys.argv[sys.argv.index('/Fo') + 1])\n"
        "out.parent.mkdir(parents=True, exist_ok=True)\n"
        "out.write_bytes(b'FAKE-CSO')\n",
        encoding="utf-8",
    )
    path.chmod(0o755)
    return path


def _run_shaderc(args: list[str], *, env: dict[str, str] | None = None) -> subprocess.CompletedProcess[str]:
    merged_env = os.environ.copy()
    if env:
        merged_env.update(env)
    return subprocess.run(
        [str(_termin_shaderc()), *args],
        text=True,
        capture_output=True,
        check=False,
        env=merged_env,
    )


def _stable_resource_name_hash(value: str) -> int:
    result = 2166136261
    for byte in value.encode("utf-8"):
        result ^= byte
        result = (result * 16777619) & 0xFFFFFFFF
    return result


def _resource_binding_class(kind: str, target: str) -> str:
    if target != "opengl":
        return "descriptor"
    if kind in {"constant_buffer", "uniform_buffer"}:
        return "constant_buffer"
    if kind in {"storage_buffer", "storage_texture", "sampler", "texture"}:
        return kind
    return kind


def _scoped_binding_range(kind: str, scope: str, target: str = "vulkan") -> tuple[int, int]:
    if kind in {"constant_buffer", "uniform_buffer"}:
        return {
            "frame": (0, 4),
            "pass": (4, 4),
            "material": (8, 8),
            "draw": (16, 16),
            "transient": (32, 8),
        }.get(scope, (0, 0))
    if kind == "storage_buffer":
        return {
            "draw": (40, 16),
            "pass": (56, 8),
            "material": (64, 8),
            "frame": (72, 4),
            "transient": (76, 8),
        }.get(scope, (0, 0))
    if kind in {"texture", "storage_texture", "sampler"}:
        if target == "opengl":
            return {
                "frame": (0, 4),
                "material": (4, 16),
                "pass": (20, 8),
                "draw": (28, 4),
                "transient": (32, 16),
            }.get(scope, (0, 0))
        return {
            "material": (80, 32),
            "pass": (112, 16),
            "draw": (128, 16),
            "transient": (144, 48),
            "frame": (192, 8),
        }.get(scope, (0, 0))
    return (0, 0)


def _expected_scoped_bindings(
    resources: list[tuple[str, str, str]],
    *,
    target: str = "vulkan",
) -> dict[str, int]:
    result: dict[str, int] = {}
    occupied: set[tuple[int, int, str]] = set()
    for name, kind, scope in resources:
        base, size = _scoped_binding_range(kind, scope, target)
        assert size > 0, (name, kind, scope, target)
        binding = base + (_stable_resource_name_hash(name) % size)
        binding_class = _resource_binding_class(kind, target)
        for _ in range(size):
            key = (0, binding, binding_class)
            if key not in occupied:
                break
            binding = base + ((binding - base + 1) % size)
        result[name] = binding
        occupied.add((0, binding, binding_class))
    return result


def _expected_scoped_binding(
    name: str,
    kind: str,
    scope: str,
    *,
    target: str = "vulkan",
) -> int:
    return _expected_scoped_bindings([(name, kind, scope)], target=target)[name]


def _spirv_decoration_value(path: Path, resource_id: int, decoration: int) -> int | None:
    data = path.read_bytes()
    if len(data) % 4 != 0:
        return None
    words = struct.unpack("<" + "I" * (len(data) // 4), data)
    index = 5
    while index < len(words):
        instruction = words[index]
        word_count = instruction >> 16
        opcode = instruction & 0xFFFF
        if word_count == 0 or index + word_count > len(words):
            return None
        if opcode == 71 and word_count >= 4 and words[index + 1] == resource_id:
            if words[index + 2] == decoration:
                return words[index + 3]
        index += word_count
    return None


def _spirv_opcodes(path: Path) -> list[int]:
    data = path.read_bytes()
    assert len(data) % 4 == 0
    words = struct.unpack("<" + "I" * (len(data) // 4), data)
    assert words[0] == 0x07230203
    opcodes: list[int] = []
    index = 5
    while index < len(words):
        instruction = words[index]
        word_count = instruction >> 16
        assert word_count > 0
        assert index + word_count <= len(words)
        opcodes.append(instruction & 0xFFFF)
        index += word_count
    return opcodes
