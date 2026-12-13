#!/usr/bin/env python3
"""Build a source-level library map from the repository catalog, without importing the SDK."""
from __future__ import annotations

import argparse
import ast
from collections import defaultdict
from importlib.util import resolve_name
import json
from pathlib import Path
import re
import subprocess
import sys

if sys.version_info >= (3, 11):
    import tomllib
else:
    import tomli as tomllib

ROOT = Path(__file__).resolve().parents[1]
HTML_TEMPLATE = ROOT / "scripts/dependency-graph-template.html"
sys.path.insert(0, str(ROOT / "core/termin-build-tools"))

from termin_build.application_payload import load_application_payloads
from termin_build.package_manifest import load_manifest, setup_install_requires
from termin_build.repository_control import load_modules


def catalog(root):
    """Match paths, not basenames: an organizational group is not a package."""
    source = json.loads((root / "build-system/districts.json").read_text(encoding="utf-8"))
    owners = {(Path(d["root"]) / p).as_posix(): d["id"].capitalize()
              for d in source["districts"] for p in d["packages"]}
    paths, groups = {}, {}
    for module in load_modules(root):
        if "group" in module.kinds:
            continue
        if module.id in paths:
            raise ValueError(f"duplicate module id {module.id}")
        paths[module.id] = module.path
        groups[module.id] = owners.pop(module.path, "Вне районов")
    if owners:
        raise ValueError(f"district packages absent from the module catalog: {sorted(owners)}")
    return groups, paths


# Most package names follow termin_foo -> termin-foo. Some installed
# namespaces use a short name; distinct local targets are indexed below.
ALIASES = {
    "tcbase": "termin-base",
    "tgfx": "termin-graphics",
    "tmesh": "termin-mesh",
    "termin_graphics2": "termin-graphics",
}
CMAKE_INPUTS = ("CMakeLists.txt", "cpp/CMakeLists.txt", "python/CMakeLists.txt",
                "platform/app/src/main/cpp/CMakeLists.txt")


def target_owners(paths):
    result = {name.replace("-", "_"): name for name in paths}
    result.update({k: v for k, v in ALIASES.items() if v in paths})
    return result


def strip_cmake_comments(content):
    """Remove line comments without treating ``#`` inside strings as syntax."""
    result = []
    index = 0
    quote = None
    while index < len(content):
        char = content[index]
        if quote:
            result.append(char)
            if char == "\\" and index + 1 < len(content):
                index += 1
                result.append(content[index])
            elif char == quote:
                quote = None
        elif char in ('"', "'"):
            quote = char
            result.append(char)
        elif char == "#":
            newline = content.find("\n", index)
            if newline == -1:
                break
            result.append("\n")
            index = newline
        else:
            result.append(char)
        index += 1
    return "".join(result)


def iter_cmake_commands(content, command_names):
    """Yield ``(command_name, body)`` for balanced CMake command calls.

    A non-greedy regular expression stops at the first parenthesis and breaks
    on generator expressions and nested conditions.  This small scanner is not
    a complete CMake parser, but it does preserve balanced calls and quoted
    text while ignoring comments.
    """
    content = strip_cmake_comments(content)
    names = set(command_names)
    command_re = re.compile(r"\b([A-Za-z_][A-Za-z0-9_]*)\s*\(")
    position = 0

    while True:
        match = command_re.search(content, position)
        if match is None:
            return
        position = match.end()
        command = match.group(1)
        depth = 1
        index = position
        quote = None

        while index < len(content) and depth:
            char = content[index]
            if quote:
                if char == "\\":
                    index += 2
                    continue
                if char == quote:
                    quote = None
                index += 1
                continue
            if char in ('"', "'"):
                quote = char
                index += 1
                continue
            if char == "(":
                depth += 1
            elif char == ")":
                depth -= 1
            index += 1

        if depth:
            return
        if command in names:
            yield command, content[position:index - 1]
            position = index
        else:
            # Search inside control-flow commands such as if()/foreach().
            position = match.end()


def first_cmake_argument(body):
    """Return the first plain argument from a CMake command body."""
    match = re.search(r'[^\s"\']+|"([^"]*)"|\'([^\']*)\'', body)
    if match is None:
        return None
    return next((group for group in match.groups() if group is not None), match.group(0))


def local_targets(cmake, targets):
    """Index literal local target names, including GUI adapters and bindings."""
    for module, files in cmake.items():
        for path in files:
            text = path.read_text(encoding="utf-8")
            for _, body in iter_cmake_commands(text, {"add_library", "add_executable"}):
                name = first_cmake_argument(body)
                if (name and re.fullmatch(r"(?:termin_|tcplot|tgfx)\w+", name)
                        and not re.search(r"\b(?:ALIAS|IMPORTED)\b", body)):
                    old = targets.setdefault(name, module)
                    if old != module:
                        raise ValueError(f"ambiguous CMake target {name}: {old}, {module}")


def parse_cmake_deps(cmake_path, targets=None):
    """Extract literal package requests and link names in any condition."""
    if targets is None:
        targets = target_owners(catalog(ROOT)[1])
    text = Path(cmake_path).read_text(encoding="utf-8")
    commands = {"termin_require_package", "termin_csharp_require_package",
                "find_package", "target_link_libraries"}
    dependencies = set()
    for command, body in iter_cmake_commands(text, commands):
        name = first_cmake_argument(body)
        if not name:
            continue
        if command == "target_link_libraries":
            if re.search(r"_(?:tests?|smoke|examples?|benchmark|bench|validator)(?:_|$)", name):
                continue
            # Ignore paths and ordinary variable references. A link can be
            # target, namespace::target, or wrapped in a generator expression.
            tail = body.split(name, 1)[1]
            for ns, target in re.findall(r"(?<![\w{/])\b(\w+)(?:::(\w+))?\b(?![/}])", tail):
                owner = targets.get(ns) or targets.get(target)
                if owner:
                    dependencies.add(owner)
        elif name in targets:
            dependencies.add(targets[name])
    return dependencies


def python_sources(root, paths, packages):
    """Index source modules and declared extensions without running project code."""
    owners, sources = {}, []

    def export(name, module):
        if not name or name == "termin":
            return
        previous = owners.setdefault(name, module)
        if previous != module:
            raise ValueError(f"ambiguous Python module {name}: {previous}, {module}")

    def scan(directory, base, module, prefix=""):
        files = [directory] if directory.is_file() else directory.rglob("*.py")
        for file in sorted(files):
            parts = file.relative_to(base).with_suffix("").parts
            if set(parts) & {"tests", "build", "__pycache__", "examples"}:
                continue
            parent = ".".join(parts[:-1])
            name = parent if file.name == "__init__.py" else ".".join(parts)
            export(prefix + name, module)
            sources.append((file, (prefix + parent).rstrip("."), module))

    modules = {path: name for name, path in paths.items()}
    for package in packages:
        module = modules[package.path]
        path = root / package.path
        for ext in package.native_extensions:
            export(ext.extension, module)
        for directory in sorted(path.iterdir()):
            if not directory.is_dir():
                continue
            if directory.name == "python":
                scan(directory, directory, module)
            elif re.fullmatch(r"termin(?:_\w+)?", directory.name):
                scan(directory, path, module)

    # The editor owns an application payload, not a wheel.
    for payload in load_application_payloads(root):
        module, = [name for name, path in paths.items()
                   if Path(payload.source_root).is_relative_to(path)]
        base = root / payload.source_root
        prefix = payload.destination_root.replace("/", ".") + "."
        for name in payload.paths:
            scan(base / name, base, module, prefix)
        for ext in payload.native_extensions:
            export(ext.extension, module)

    example = root / paths["graphics-showcase"]
    scan(example / "main.py", example, "graphics-showcase")
    scan(example / "graphics_showcase", example, "graphics-showcase")
    return owners, sources


def python_imports(file, package, owners):
    """Find static imports, including optional and function-local imports."""
    tree = ast.parse(file.read_text(encoding="utf-8-sig"), filename=str(file))
    for node in ast.walk(tree):
        if isinstance(node, ast.Import):
            names = [item.name for item in node.names]
        elif isinstance(node, ast.ImportFrom):
            base = resolve_name("." * node.level + (node.module or ""), package)
            names = [f"{base}.{item.name}" for item in node.names]
        else:
            continue
        for name in names:
            while name:
                if name in owners:
                    yield owners[name], node.lineno
                    break
                name = name.rpartition(".")[0]


def build_graph(root=ROOT, show_namespace=False):
    """Return labels, paths and one reproducible source per kind of edge."""
    groups, paths = catalog(root)
    evidence = defaultdict(dict)

    def record(src, dst, kind, file, line=None):
        if src == dst:
            return
        location = file.relative_to(root).as_posix()
        if line is not None:
            location += f"#L{line}"
        evidence[src, dst].setdefault(kind, location)

    cmake = {module: [base / fname for fname in CMAKE_INPUTS if (base / fname).is_file()]
             for module, base in ((m, root / p) for m, p in paths.items())}
    targets = target_owners(paths)
    local_targets(cmake, targets)
    for module, files in cmake.items():
        for path in files:
            for dep in parse_cmake_deps(path, targets):
                record(module, dep, "cmake", path)

    packages = load_manifest(root)
    names = {path: name for name, path in paths.items()}
    distributions = {p.distribution: names[p.path] for p in packages}
    for module, path in paths.items():
        base = root / path
        for dep in setup_install_requires(base):
            if dep in distributions:
                record(module, distributions[dep], "requires", base / "setup.py")
        project = base / "pyproject.toml"
        if project.is_file():
            info = tomllib.loads(project.read_text(encoding="utf-8"))
            for entry in info.get("project", {}).get("dependencies", []):
                name = re.match(r"[\w.-]+", entry.strip())
                if name:
                    dep = re.sub(r"[-_.]+", "-", name.group()).lower()
                    if dep in distributions:
                        record(module, distributions[dep], "requires", project)

    owners, sources = python_sources(root, paths, packages)
    for file, package, module in sources:
        for dep, line in python_imports(file, package, owners):
            record(module, dep, "import", file, line)
    if show_namespace:
        groups["termin"] = "Пространство имён"
        paths["termin"] = ""
        for name, module in sorted(owners.items()):
            if name.startswith("termin."):
                evidence[module, "termin"]["namespace"] = name
    return groups, paths, dict(evidence)


def reduce_edges(edges):
    """Remove redundant edges one at a time, retaining reachability even in cycles."""
    outgoing = defaultdict(set)
    for src, dst in edges:
        outgoing[src].add(dst)
    for src, dst in sorted(edges):
        outgoing[src].remove(dst)
        seen = {src}
        todo = list(outgoing[src])
        while todo:
            node = todo.pop()
            if node == dst:
                break
            if node not in seen:
                seen.add(node)
                todo.extend(outgoing[node] - seen)
        else:
            outgoing[src].add(dst)
    return {(src, dst) for src, targets in outgoing.items() for dst in targets}


def graph_json(all_nodes, direct_edges, node_to_group, *, paths=None, evidence=None):
    """Serialize the same evidence for the district table and standalone viewer."""
    graph = {
        "nodes": [
            {"id": node, "group": node_to_group.get(node, "Вне районов"), "path": (paths or {}).get(node, "")}
            for node in sorted(all_nodes)
        ],
        "edges": [
            {"source": src, "target": dst, "proof": (evidence or {}).get((src, dst), {})}
            for src, dst in sorted(direct_edges)
        ],
    }
    return json.dumps(graph, ensure_ascii=False, separators=(",", ":")).replace("<", "\\u003c")


def render_interactive_html(all_nodes, direct_edges, node_to_group, *, paths=None, evidence=None):
    """Render a standalone focused graph with the direct edges and their sources."""
    data = graph_json(all_nodes, direct_edges, node_to_group, paths=paths, evidence=evidence)
    return HTML_TEMPLATE.read_text(encoding="utf-8").replace(
        "__DEPENDENCY_GRAPH_DATA__", data
    )


def render_dot(groups, edges):
    """Printable overview grouped by the package owner."""
    colors = {"Core": "#dff0e7", "Graphics": "#e6e5fa", "Physics": "#fce9d5",
              "Engine": "#dceef5", "Editor": "#f8e5e9", "Platform": "#feefb8"}
    lines = [
        "digraph termin_dependencies {",
        '  graph [bgcolor="white", nodesep=.34, pad=.18, rankdir=LR, ranksep=.72, newrank=true];',
        '  node [color="#496577", fontcolor="#0f2a3a", fontname="DejaVu Sans", fontsize=11,',
        '        height=.36, margin=".12,.06", shape=box, style="rounded,filled"];',
        '  edge [arrowsize=.7, color="#5f7587"];',
    ]
    for i, group in enumerate(sorted(set(groups.values()))):
        lines.extend([
            f"  subgraph cluster_{i} {{",
            f'    label="{group}"; fontname="DejaVu Sans"; style="rounded"; color="#a8b7bf";',
            f'    node [fillcolor="{colors.get(group, "#f5f4ec")}"];',
        ])
        for name in sorted(name for name, owner in groups.items() if owner == group):
            lines.append(f'    "{name}";')
        lines.append('  }')
    for src, dst in sorted(edges):
        lines.append(f'  "{src}" -> "{dst}";')
    return "\n".join([*lines, "}", ""])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--show-namespace", action="store_true", help="include the termin namespace")
    parser.add_argument("--all-direct", action="store_true", help="retain every edge in DOT and images")
    parser.add_argument("--no-render", action="store_true", help="only generate DOT, HTML and the data script")
    parser.add_argument("--output-dir", type=Path, default=ROOT / "docs", help="destination for library-dependencies.*")
    parser.add_argument("--check", action="store_true", help="verify DOT, HTML and JS without writing files")
    args = parser.parse_args()
    groups, paths, evidence = build_graph(show_namespace=args.show_namespace)
    direct = set(evidence)
    edges = direct if args.all_direct else reduce_edges(direct)
    print(f"{len(paths)} nodes, {len(direct)} direct edges, {len(edges)} in DOT")
    dest = args.output_dir
    texts = {
        dest / "library-dependencies.dot": render_dot(groups, edges),
        dest / "library-dependencies.js": (
            "// Generated by task docs:graph. This data file also works from file://.\n"
            "const terminModuleMap = " + graph_json(paths, direct, groups, paths=paths, evidence=evidence) + ";\n"
        ),
        dest / "library-dependencies.html": render_interactive_html(
            paths, direct, groups, paths=paths, evidence=evidence
        ),
    }
    if args.check:
        stale = [p for p, content in texts.items() if not p.is_file() or p.read_text(encoding="utf-8") != content]
        if stale:
            parser.error("missing or stale files: " + ", ".join(map(str, stale)))
        return
    dest.mkdir(parents=True, exist_ok=True)
    for path, content in texts.items():
        path.write_text(content, encoding="utf-8", newline="\n")
        print(f"Written {path}")
    if not args.no_render:
        dot = dest / "library-dependencies.dot"
        for fmt in ("png", "svg"):
            output = dot.with_suffix("." + fmt)
            subprocess.run(["dot", "-T" + fmt, str(dot), "-o", str(output)], check=True)
            print(f"Rendered {output}")


if __name__ == "__main__":
    main()
