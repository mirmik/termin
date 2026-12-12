"""Compile a separate minimal program for each CMake target in catalog.md."""

import argparse
from concurrent.futures import ThreadPoolExecutor
import json
from pathlib import Path
import re
import subprocess
import tempfile


LEVELS = {"Core": 0, "Graphics": 1, "Full": 2}
ROW = re.compile(
    r"\| \[.+?\]\(.*?\) \| `([a-z0-9_]+)` \| `([\w:-]+)` \| (?:`(\w+)`|—) \|"
)


def entries(document, level):
    section = None
    for line in document.splitlines():
        if line.startswith("## "):
            section = LEVELS.get(line[3:])
        if section is None or section > level or not line.startswith("| ["):
            continue
        row = ROW.fullmatch(line)
        if not row:
            raise ValueError(f"unrecognised catalog entry: {line}")
        yield row.groups()


def check(sdk, package, target, component):
    request = f" COMPONENTS {component}" if component else ""
    project = f"""\
cmake_minimum_required(VERSION 3.20)
project(Probe LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_FIND_USE_PACKAGE_REGISTRY OFF)
set(CMAKE_FIND_USE_SYSTEM_PACKAGE_REGISTRY OFF)
find_package({package} CONFIG REQUIRED{request} PATHS "${{CMAKE_PREFIX_PATH}}" NO_DEFAULT_PATH)
add_executable(app main.cpp)
target_link_libraries(app PRIVATE {target})
"""
    with tempfile.TemporaryDirectory(prefix="termin-cmake-") as work:
        root = Path(work)
        (root / "CMakeLists.txt").write_text(project, encoding="utf-8")
        (root / "main.cpp").write_text("int main() { return 0; }\n", encoding="utf-8")
        for cmd in (
            [
                "cmake", "-S", ".", "-B", "out", "-DCMAKE_BUILD_TYPE=Release",
                f"-DCMAKE_PREFIX_PATH={sdk}",
            ],
            ["cmake", "--build", "out", "--config", "Release"],
        ):
            result = subprocess.run(
                cmd, cwd=root, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True
            )
            if result.returncode:
                raise RuntimeError(f"{sdk} | {target} | {cmd}\n{result.stdout}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("sdk", nargs="+", type=Path)
    parser.add_argument("-j", type=int, default=3, help="parallel CMake projects")
    args = parser.parse_args()
    document = Path(__file__).with_name("catalog.md").read_text(encoding="utf-8")
    with ThreadPoolExecutor(max_workers=args.j) as pool:
        for folder in args.sdk:
            sdk = folder.resolve()
            manifest = json.loads((sdk / "sdk-product.json").read_text(encoding="utf-8"))
            profile = manifest["profile_id"].capitalize()
            rows = list(entries(document, LEVELS[profile]))
            if not rows or len({target for _, target, _ in rows}) != len(rows):
                raise ValueError(f"empty catalog or duplicate target for {profile}")
            checks = [pool.submit(check, sdk, *row) for row in rows]
            for job in checks:
                job.result()
            print(f"{profile}: {len({row[0] for row in rows})} packages, {len(rows)} targets")


if __name__ == "__main__":
    main()
