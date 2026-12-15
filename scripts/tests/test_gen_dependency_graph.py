import functools
import importlib.util
import json
import tempfile
import unittest
from pathlib import Path


SCRIPT_PATH = Path(__file__).parents[1] / "gen-dependency-graph.py"
SPEC = importlib.util.spec_from_file_location("gen_dependency_graph", SCRIPT_PATH)
GRAPH = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(GRAPH)


class CMakeDependencyParserTests(unittest.TestCase):
    def parse(self, content):
        with tempfile.TemporaryDirectory() as temporary_directory:
            cmake_file = Path(temporary_directory) / "CMakeLists.txt"
            cmake_file.write_text(content, encoding="utf-8")
            return GRAPH.parse_cmake_deps(cmake_file)

    def test_reads_repository_package_helper_inside_condition(self):
        deps = self.parse(
            """
            if(COMMAND termin_require_package)
                termin_require_package(termin_physics termin_physics::termin_physics)
            endif()
            """
        )

        self.assertEqual(deps, {"termin-physics"})

    def test_reads_balanced_link_command_and_ignores_comment(self):
        deps = self.parse(
            """
            # termin_require_package(termin_bootstrap termin_bootstrap::termin_bootstrap)
            target_link_libraries(example PRIVATE
                $<$<BOOL:${WITH_PHYSICS}>:termin_physics::termin_physics>
                termin_modules::termin_modules
            )
            """
        )

        self.assertEqual(deps, {"termin-modules", "termin-physics"})

    def test_ignores_build_only_target_dependencies(self):
        deps = self.parse(
            """
            target_link_libraries(module_pixel_smoke PRIVATE
                termin_bootstrap::termin_bootstrap
            )
            target_link_libraries(module PUBLIC termin_scene::termin_scene)
            """
        )

        self.assertEqual(deps, {"termin-scene"})

    def test_current_modules_keep_their_native_dependencies(self):
        expected = {
            "termin-modules": ("engine", {"termin-base"}),
            "termin-physics": ("physics", {"termin-base", "termin-collision"}),
        }

        for module, (district, dependencies) in expected.items():
            with self.subTest(module=module):
                actual = GRAPH.parse_cmake_deps(
                    str(Path(GRAPH.ROOT) / district / module / "CMakeLists.txt")
                )
                self.assertTrue(dependencies <= actual)


class InteractiveDocumentTests(unittest.TestCase):
    def test_published_district_table_and_viewer_have_the_same_graph(self):
        docs = GRAPH.ROOT / "docs"
        prefix = '<script id="graph-data" type="application/json">'
        viewer = (docs / "library-dependencies.html").read_text(encoding="utf-8")
        data = json.loads(viewer.split(prefix, 1)[1].split("</script>", 1)[0])
        table = (docs / "library-dependencies.js").read_text(encoding="utf-8")
        self.assertEqual(json.loads(table.split("const terminModuleMap = ", 1)[1].strip().removesuffix(";")), data)
        groups, paths = GRAPH.catalog(GRAPH.ROOT)
        self.assertEqual({node["id"]: node["path"] for node in data["nodes"]}, paths)
        self.assertEqual({node["id"]: node["group"] for node in data["nodes"]}, groups)

    def test_embeds_direct_graph_without_external_data_file(self):
        html = GRAPH.render_interactive_html(
            {"consumer", "dependency"},
            {("consumer", "dependency")},
            {"consumer": "Test"},
        )

        self.assertNotIn("__DEPENDENCY_GRAPH_DATA__", html)
        self.assertIn('"source":"consumer","target":"dependency"', html)
        self.assertIn('<script id="graph-data" type="application/json">', html)


@functools.cache
def _catalog_graph():
    return GRAPH.build_graph()


class CatalogGraphTests(unittest.TestCase):
    def test_graph_covers_district_manifest_with_exact_paths(self):
        manifest = json.loads((Path(GRAPH.ROOT) / "build-system/districts.json").read_text(encoding="utf-8"))
        owners = {
            Path(package).name: (district["id"].capitalize(), f"{district['root']}/{package}")
            for district in manifest["districts"] for package in district["packages"]
        }
        groups, paths, evidence = _catalog_graph()
        self.assertEqual({name: (groups[name], paths[name]) for name in owners}, owners)
        self.assertEqual(set(paths) - owners.keys(), {"termin-csharp", "graphics-showcase"})
        self.assertNotIn("termin-components", paths)
        for (src, dst), reasons in evidence.items():
            self.assertNotEqual(src, dst)
            self.assertIn(src, paths)
            self.assertIn(dst, paths)
            for path in reasons.values():
                self.assertTrue(path.startswith(paths[src] + "/"), (src, dst, path))
                self.assertTrue((Path(GRAPH.ROOT) / path.split("#")[0]).is_file(), path)

    def test_sources_of_edges_are_independent(self):
        _, _, evidence = _catalog_graph()
        for src, dst, kind in [
            ("graphics-showcase", "termin-graphics", "requires"),
            ("graphics-showcase", "tcplot", "requires"),
            ("termin-web-core", "termin-runtime", "cmake"),
            ("termin-render", "termin-render-core", "cmake"),
            ("termin-physics-world-mujoco", "termin-physics-world", "cmake"),
            ("termin-glb-adapters", "termin-graphics", "requires"),
            ("termin-components-tween", "termin-tween", "requires"),
            ("termin-model-viewer", "termin-glb", "import"),
            ("termin-app", "termin-scene", "import"),
        ]:
            with self.subTest(src=src, dst=dst, kind=kind):
                self.assertIn(kind, evidence[src, dst])
        self.assertNotIn(("termin-tween", "termin-components-tween"), {
            pair for pair, sources in evidence.items() if "requires" in sources
        })

    def test_reduction_preserves_reachability_through_cycles(self):
        edges = {("a", "b"), ("b", "a"), ("a", "c"), ("b", "c"), ("b", "d"), ("c", "d")}
        reduced = GRAPH.reduce_edges(edges)
        self.assertTrue(reduced < edges)
        self.assertEqual(GRAPH.reduce_edges(reduced), reduced)
        # Both routes out of the cycle look redundant if tested on the original graph.
        for start, finish in edges:
            seen = {start}
            for _ in range(len(edges)):
                seen.update(b for a, b in reduced if a in seen)
            self.assertIn(finish, seen)

    def test_python_imports_are_resolved_without_running_the_module(self):
        with tempfile.TemporaryDirectory() as tmp:
            src = Path(tmp) / "viewer.py"
            src.write_text(
                "raise RuntimeError('must not execute')\n"
                "from termin import scene\n"
                "from termin.plot.gui_native import Gallery\n"
                "import termin.mesh as mesh, termin.base\n"
                "# from termin.player import ActiveRuntime\n", encoding="utf-8"
            )
            owners = {"termin.scene": "scene", "termin.plot": "plot", "termin.plot.gui_native": "ui",
                      "termin.mesh": "mesh", "termin.base": "base", "termin.player": "player"}
            found = set(GRAPH.python_imports(src, "termin.viewer", owners))
            self.assertEqual(found, {("scene", 2), ("ui", 3), ("mesh", 4), ("base", 4)})

    def test_native_in_library_name_is_not_a_test_target(self):
        with tempfile.TemporaryDirectory() as tmp:
            cmake = Path(tmp) / "CMakeLists.txt"
            cmake.write_text(
                "target_link_libraries(termin_gui_native PRIVATE tgfx::termin_graphics2 tmesh::termin_mesh)\n"
                "target_link_libraries(termin_gui_native_test PRIVATE termin_engine::termin_engine)\n",
                encoding="utf-8",
            )
            self.assertEqual(GRAPH.parse_cmake_deps(cmake), {"termin-graphics", "termin-mesh"})


if __name__ == "__main__":
    unittest.main()
