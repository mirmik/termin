import numpy as np

from termin.editor_core.project_file_watcher import create_editor_project_file_watcher
from termin.editor_core.registry_sources import (
    NavMeshRegistrySource,
    SceneRegistrySource,
    build_core_registry_pages,
    build_resource_manager_pages,
)
from termin.editor_core.registry_viewer_model import RegistryCatalogController, RegistryCollectionController
from termin.editor_native.registry_viewer import build_native_registry_catalog_viewer
from termin.gui_native import EventResult, KeyCode, KeyEvent, KeyEventType, Rect
from termin_assets.preload import PreLoadResult


def test_resource_manager_activates_only_the_filtered_mesh_by_uuid(document, resource_manager, tmp_path):
    pages = build_resource_manager_pages(resource_manager)
    ids = [page.stable_id for page in pages]
    assert ids == ["material", "shader", "mesh", "texture", "voxel_grid", "navmesh", "skeleton", "ui", "pipeline"]
    for folder in ("Two", "One"):
        path = tmp_path / folder / "shared.obj"
        path.parent.mkdir()
        path.write_text("v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n", encoding="utf-8")
        resource_manager.register_file(PreLoadResult("mesh", str(path), uuid=f"mesh-{folder}"))

    catalog = RegistryCatalogController(pages)
    viewer = build_native_registry_catalog_viewer(
        document, catalog, title="Resource Manager",
        viewport=lambda: Rect(0, 0, 1280, 720), request_render=lambda: None,
    )
    viewer.page_selector.selected_index = ids.index("mesh")
    rows = catalog.snapshot().rows
    assert [(row.stable_id, row.cells[0]) for row in rows] == [
        ("mesh-One", f"shared — {tmp_path / 'One/shared.obj'}"),
        ("mesh-Two", f"shared — {tmp_path / 'Two/shared.obj'}"),
    ]
    viewer.filter_input.text = str(tmp_path / "Two/shared.obj")
    assert viewer.table_model.row_count == 1
    assert viewer.table_model.row_at(0).data.cells[1] == "not loaded"
    assert viewer.table_widget.select(0)
    enter = KeyEvent()
    enter.type, enter.key = KeyEventType.Down, KeyCode.Enter
    assert viewer.table_widget.widget.dispatch_key_event(enter) == EventResult.Handled
    assert catalog.snapshot().selected_id == "mesh-Two"
    assert viewer.table_model.row_at(0).data.cells[1] == "loaded"
    assert resource_manager.get_mesh_asset_by_uuid("mesh-Two").is_loaded
    assert not resource_manager.get_mesh_asset_by_uuid("mesh-One").is_loaded
    viewer.filter_input.text = ""
    assert viewer.table_widget.selected_indices == [1]


def test_watched_file_links_to_the_same_mesh_as_the_resource_catalog(resource_manager, tmp_path, monkeypatch):
    path = tmp_path / "Assets/cube.obj"
    path.parent.mkdir()
    path.touch()
    watcher, _ = create_editor_project_file_watcher(resource_manager)
    monkeypatch.setattr(watcher, "_start_observer", lambda path: None)
    watcher.watch_directory(str(tmp_path))

    pages = {page.stable_id: page for page in build_resource_manager_pages(resource_manager, watcher)}
    mesh, = resource_manager.iter_runtime_assets("mesh")
    row, = pages["mesh"].source.load_rows()
    assert row.cells == ("cube", "not loaded", str(mesh.version), mesh.uuid[:16])
    rows = {row.stable_id: row for row in pages["watched-files"].source.load_rows()}
    assert rows["watcher/extensions/.obj"].parent_id == "watcher/extensions"
    assert rows[f"watcher/directories/{path.parent}"].parent_id == "watcher/directories"
    tracked = rows[f"watcher/processors/mesh/{path}"]
    assert tracked.parent_id == "watcher/processors/mesh"
    assert row.stable_id == mesh.uuid == tracked.cells[1]
    assert mesh.uuid in tracked.details


def test_core_registry_exposes_canonical_resource_pools_by_uuid(player_runtime):
    from termin.animation import TcAnimationClip
    from termin.graphics import TcShaderProgram
    from termin.navmesh import TcNavMesh
    from termin.render_framework import TcPipelineTemplate
    from termin.skeleton import TcSkeleton
    from termin.voxels import TcVoxelGrid

    resources = {
        "shader-programs": TcShaderProgram.declare("program-uuid", "Program"),
        "pipeline-templates": TcPipelineTemplate.declare("pipeline-uuid", "Pipeline"),
        "animations": TcAnimationClip.create("Walk"),
        "skeletons": TcSkeleton.create("Bones"),
        "navmesh-resources": TcNavMesh.declare("navmesh-uuid", "NavMesh"),
        "voxel-grids": TcVoxelGrid.declare("voxel-uuid", "Voxel"),
    }
    pages = {page.stable_id: page for page in build_core_registry_pages()}
    for page_id, resource in resources.items():
        row, = (r for r in pages[page_id].source.load_rows() if r.stable_id == resource.uuid)
        assert row.cells[0] == resource.name
        assert f"uuid: {resource.uuid}" in row.details


def test_filtering_scene_by_child_uuid_keeps_its_ancestors(scene):
    child = scene.create_entity("Child")
    parent = scene.create_entity("Parent")
    child.transform.set_parent(parent.transform)
    child.add_component_by_name("MeshRenderer")
    scene.create_entity("Unrelated")

    controller = RegistryCollectionController(SceneRegistrySource())
    controller.refresh()
    rows = {row.cells[0]: row for row in controller.set_filter(child.uuid).rows}
    assert rows.keys() == {scene.name, "Parent", "Child"}
    assert rows["Parent"].parent_id == rows[scene.name].stable_id
    assert rows["Child"].parent_id == rows["Parent"].stable_id
    assert "MeshRenderer" in rows["Child"].details


def test_scene_registry_lists_delegated_slot_without_reading_scene(monkeypatch):
    from termin.engine import scene as engine_scene

    def unavailable(handle):
        raise AssertionError(f"attempted live access to delegated scene {handle}")

    monkeypatch.setattr(engine_scene, "tc_scene_registry_get_all_info",
                        lambda: [{"handle": (2, 4), "details_available": False}])
    monkeypatch.setattr(engine_scene, "tc_scene_get_entities", unavailable)
    monkeypatch.setattr(engine_scene, "tc_scene_get_component_types", unavailable)
    row, = SceneRegistrySource().load_rows()
    assert row.stable_id == "scene:2:4"
    assert row.cells[1] == "Details unavailable"


def test_navmesh_registry_groups_sources_by_scene_and_agent(scene):
    from termin.navmesh import NavMesh, NavPolygon
    from termin.navmesh.registry import NavMeshRegistry

    scene.uuid = "editor-test-navmesh"
    polygon = NavPolygon(
        vertices=np.array([[0, 0, 0], [1, 0, 0], [1, 1, 0], [0, 1, 0]], np.float32),
        triangles=np.array([[0, 1, 2], [0, 2, 3]], np.int32),
        normal=np.array([0, 0, 1], np.float32),
    )
    try:
        NavMeshRegistry.for_scene(scene).register("Human", NavMesh(polygons=[polygon]), scene.create_entity("Floor"))
        root, agent, source = NavMeshRegistrySource().load_rows()
    finally:
        NavMeshRegistry.clear_instance(scene.uuid)
    assert (root.cells[0], agent.cells[0], source.cells[0]) == (f"Scene: {scene.uuid}", "Human", "Floor")
    assert agent.parent_id == root.stable_id and source.parent_id == agent.stable_id
    assert "Triangles: 2" in source.details
