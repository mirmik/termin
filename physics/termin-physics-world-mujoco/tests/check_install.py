"""Exercise package replacement using the real adapter and a broken install script."""

from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from install_package import DESCRIPTOR, install, verify


def check_replacement(build_dir: Path, work: Path) -> None:
    target = work / "package"
    install(build_dir, target)
    stale = target / "lib" / "libmujoco.so.0.0.0"
    stale.write_bytes(b"obsolete")
    install(build_dir, target)
    verify(target)
    assert not stale.exists()

    descriptor = (target / DESCRIPTOR).read_bytes()
    unrelated = target / "lib" / "keep.txt"
    unrelated.write_bytes(b"unrelated")
    try:
        install(build_dir, target)
    except ValueError as error:
        assert str(unrelated) in str(error)
    else:
        raise AssertionError("Replaced a directory containing unrelated files")
    assert unrelated.read_bytes() == b"unrelated"
    unrelated.unlink()

    (target / DESCRIPTOR).write_text('{"name": "unrelated"}', encoding="utf-8")
    try:
        install(build_dir, target)
    except ValueError as error:
        assert "descriptor" in str(error)
    else:
        raise AssertionError("Replaced an unrelated module descriptor")
    assert (target / DESCRIPTOR).read_text(encoding="utf-8") == '{"name": "unrelated"}'
    (target / DESCRIPTOR).write_bytes(descriptor)

    broken = work / "broken"
    broken.mkdir()
    (broken / "cmake_install.cmake").write_text(
        'file(WRITE "${CMAKE_INSTALL_PREFIX}/physics_world_mujoco.module" "partial")\n'
        'message(FATAL_ERROR "simulated packaging failure")\n', encoding="utf-8",
    )
    try:
        install(broken, target)
    except subprocess.CalledProcessError:
        pass
    else:
        raise AssertionError("Published a failed installation")
    assert (target / DESCRIPTOR).read_bytes() == descriptor
    verify(target)
    assert not list(work.glob(".mujoco-*"))


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as work:
        check_replacement(Path(sys.argv[1]), Path(work))
