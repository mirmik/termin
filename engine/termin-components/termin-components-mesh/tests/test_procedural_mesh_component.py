import pytest

from termin.bootstrap import bootstrap_player, shutdown_player
from termin.csg.document_edit import set_contour_point
from termin.engine import SceneMode
from termin.mesh.components import MeshComponent, ProceduralMeshComponent
from termin.scene import TcScene


@pytest.fixture
def scene():
    bootstrap_player()
    scene = TcScene.create("procedural")
    yield scene
    scene.destroy()
    shutdown_player()


def test_regeneration_updates_the_same_mesh_and_preserves_it_on_failure(scene):
    entity = scene.create_entity("Solid")
    component = ProceduralMeshComponent(auto_regenerate=False)
    entity.add_component(component)
    output = entity.get_component(MeshComponent)
    document = component.document
    contour = document.add_contour_from_points([(0, 0, 0), (1, 0, 0), (1, 1, 0)])
    operation = document.add_extrude_operation(height=1.0)
    assert component.regenerate()
    mesh, revision = output.mesh, output.mesh_revision
    vertex_count = mesh.vertex_count

    assert set_contour_point(document, contour.id, 2, (1.5, 1.25))
    assert component.regenerate_if_needed()
    assert output.mesh == mesh and output.mesh.vertex_count == vertex_count
    assert output.mesh_revision == revision + 1

    operation.kind = "unknown"
    assert not component.regenerate_if_needed()
    assert output.mesh == mesh and output.mesh_revision == revision + 1

    output.mesh = mesh  # A manually assigned mesh no longer belongs to the generator.
    document.operations.clear()
    assert component.regenerate_if_needed()
    assert output.mesh == mesh and not output.mesh_is_generated


def test_cold_document_edits_wait_for_activation(scene):
    entity = scene.create_entity("Solid")
    # Exercise scenes saved before MeshComponent was a declared dependency.
    mesh = MeshComponent()
    entity.add_component(mesh)
    component = ProceduralMeshComponent()
    entity.add_component(component)
    assert component.add_contour_from_points([(0, 0, 0), (1, 0, 0), (1, 1, 0)])
    sketch = component.document.items[0].id
    assert component.add_extrude_operation_for_sketch(sketch, height=2.0)
    assert not mesh.mesh.is_valid
    saved = scene.serialize()["entities"][0]["components"]
    model = next(c["data"]["document"] for c in saved if c["type"] == "ProceduralMeshComponent")
    assert model == component.document.to_dict()
    scene.notify_editor_start()
    assert not mesh.mesh.is_valid
    scene.set_mode(SceneMode.STOP)
    assert mesh.mesh.is_valid and mesh.mesh.vertex_count > 0
    revision = mesh.mesh_revision
    scene.set_mode(SceneMode.INACTIVE)
    assert component.add_extrude_operation_for_sketch(sketch, height=1.0)
    assert mesh.mesh_revision == revision
    scene.set_mode(SceneMode.PLAY)
    assert mesh.mesh_revision > revision


def test_extrude_component_keeps_the_sketch_when_restoring_the_scene(scene):
    entity = scene.create_entity("Wall")
    component = ProceduralMeshComponent()
    entity.add_component(component)
    assert component.add_contour_from_points([(0, 0, 0), (4, 0, 0), (4, 0, 3), (0, 0, 3)])
    assert component.add_extrude_operation(0.25)
    scene.set_mode(SceneMode.PLAY)
    assert entity.get_component(MeshComponent).mesh.triangle_count == 12
    data = scene.serialize()

    restored = TcScene.create("restore")
    try:
        restored.load_from_data(data)
        entity = restored.find_entity_by_name("Wall")
        component = entity.get_component(ProceduralMeshComponent)
        model = component.document
        assert model.operations[0].params["source_sketch_id"] == model.items[0].id
        assert model.operations[0].params["vector"] == [0, -0.25, 0]
        mesh = entity.get_component(MeshComponent)
        assert not mesh.mesh.is_valid
        restored.set_mode(SceneMode.PLAY)
        assert mesh.mesh.triangle_count == 12
        assert component.add_contour_from_points([(0, 0, 0), (4, 0, 0), (4, 1, 0)])
        assert not component.add_extrude_operation()
        assert len(model.operations) == 1
        assert component.add_extrude_operation_for_sketch(model.items[1].id)
        assert mesh.mesh.triangle_count > 12
    finally:
        restored.destroy()
