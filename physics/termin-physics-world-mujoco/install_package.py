"""Stage and atomically publish a standalone Linux MuJoCo module."""

import ctypes
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile


DESCRIPTOR = "physics_world_mujoco.module"
ADAPTER = "libphysics_world_mujoco.so"
VERSIONED_LIBRARY = re.compile(r"libmujoco\.so\.\d+(?:\.\d+)*")
NOTICES = {"LICENSE-mujoco.txt", "LICENSES_THIRD_PARTY-mujoco.md"}


def package_files(root: Path) -> set[str]:
    """Only replace directories wholly owned by this package, including old versions."""
    if root.is_symlink() or not root.is_dir():
        raise ValueError(f"Not a MuJoCo package directory: {root}")
    entries = set(root.iterdir())
    if not entries:
        return set()
    lib = root / "lib"
    descriptor = root / DESCRIPTOR
    if (entries != {lib, descriptor} or lib.is_symlink() or not lib.is_dir()
            or descriptor.is_symlink() or not descriptor.is_file()):
        raise ValueError(f"Unexpected package contents in {root}")
    metadata = json.loads(descriptor.read_text(encoding="utf-8"))
    if (metadata.get("name") != "physics_world_mujoco" or metadata.get("type") != "cpp"
            or metadata.get("build", {}).get("output") != f"lib/{ADAPTER}"):
        raise ValueError(f"Unexpected module descriptor in {root}")
    names = set()
    for path in lib.iterdir():
        if (path.is_symlink() or not path.is_file() or
                (path.name not in NOTICES and path.name != ADAPTER and not VERSIONED_LIBRARY.fullmatch(path.name))):
            raise ValueError(f"Refusing to replace unrelated file: {path}")
        names.add(path.name)
    return names


def verify(root: Path) -> None:
    files = package_files(root)
    build = json.loads((root / DESCRIPTOR).read_text(encoding="utf-8"))["build"]
    runtime = set(build["runtime_files"])
    libraries = {name for name in runtime if VERSIONED_LIBRARY.fullmatch(name)}
    if (files != runtime | {ADAPTER} or ADAPTER in runtime or len(libraries) != 1
            or "LICENSE-mujoco.txt" not in runtime):
        raise ValueError(f"Invalid staged MuJoCo package: {root}")
    dynamic = subprocess.check_output(["readelf", "-d", root / "lib" / ADAPTER], text=True)
    needed = re.findall(r"\(NEEDED\)[^\n]*\[(libmujoco\.so[^\]]*)\]", dynamic)
    if sorted(libraries) != needed:
        raise ValueError(f"MuJoCo DT_NEEDED {needed} does not match {libraries}")


def install(build_dir: Path, destination: Path) -> None:
    destination.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=destination.parent, prefix=".mujoco-") as work:
        staged = Path(work) / "package"
        subprocess.run(["cmake", "--install", build_dir, "--prefix", staged], check=True)
        verify(staged)
        if not destination.exists() and not destination.is_symlink():
            staged.rename(destination)
            return
        package_files(destination)
        # Linux renameat2(RENAME_EXCHANGE) leaves both directories intact on
        # failure. On success the old package is inside the temporary directory.
        rename = ctypes.CDLL(None, use_errno=True).renameat2
        rename.argtypes = [ctypes.c_int, ctypes.c_char_p, ctypes.c_int, ctypes.c_char_p, ctypes.c_uint]
        at_fdcwd, exchange = -100, 2
        if rename(at_fdcwd, os.fsencode(staged), at_fdcwd, os.fsencode(destination), exchange):
            code = ctypes.get_errno()
            raise OSError(code, os.strerror(code), destination)


if __name__ == "__main__":
    install(Path(sys.argv[1]), Path(sys.argv[2]))
