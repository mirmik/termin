from termin.csg.document_edit import set_contour_point
from termin.csg.procedural_document import ProceduralPlane
from termin.mesh.components.procedural_mesh_component import ProceduralMeshComponent


class _MeshComponent:
    def __init__(self):
        self.mesh = None
        self.set_mesh_count = 0
        self.mesh_is_generated = False
        self.notify_mesh_changed_count = 0

    def set_generated_mesh(self, mesh):
        self.mesh = mesh
        self.mesh_is_generated = True
        self.set_mesh_count += 1

    def notify_mesh_changed(self):
        self.notify_mesh_changed_count += 1


class _TestProceduralMeshComponent(ProceduralMeshComponent):
    def __init__(self, mesh_component):
        super().__init__(auto_regenerate=False)
        self._test_mesh_component = mesh_component

    def _mesh_component(self):
        return self._test_mesh_component


def test_procedural_mesh_component_updates_existing_tc_mesh_on_regenerate():
    mesh_component = _MeshComponent()
    component = _TestProceduralMeshComponent(mesh_component)
    contour = component.document.add_contour_on_plane_from_points(
        [
            (0.0, 0.0, 0.0),
            (1.0, 0.0, 0.0),
            (1.0, 1.0, 0.0),
        ],
        ProceduralPlane(),
    )
    assert contour is not None
    sketch_id = component.document.find_sketch_id_for_contour(contour.id)
    assert sketch_id is not None
    operation = component.document.add_extrude_operation_for_sketch(sketch_id, height=1.0)
    assert operation is not None

    assert component.regenerate() is True
    first_mesh = mesh_component.mesh
    assert first_mesh is not None
    first_uuid = first_mesh.uuid
    first_vertex_count = first_mesh.vertex_count
    assert mesh_component.set_mesh_count == 1

    assert set_contour_point(component.document, contour.id, 2, (1.5, 1.25)) is True
    component.mark_dirty()

    assert component.regenerate() is True
    assert mesh_component.mesh is first_mesh
    assert mesh_component.mesh.uuid == first_uuid
    assert mesh_component.mesh.vertex_count == first_vertex_count
    assert mesh_component.set_mesh_count == 1
    assert mesh_component.notify_mesh_changed_count == 1


def test_cold_document_edits_wait_for_activation():
    from termin.bootstrap import bootstrap_player
    from termin.engine import scene as engine_scene
    from termin.mesh.components import MeshComponent
    from termin.scene import TcScene

    bootstrap_player()
    scene = TcScene.create("procedural-document-lifecycle")
    try:
        entity = scene.create_entity("Solid")
        # Explicit output also exercises scenes saved before it was a declared dependency.
        mesh = MeshComponent()
        entity.add_component(mesh)
        document = ProceduralMeshComponent()
        entity.add_component(document)
        assert document.add_contour_from_points([(0, 0, 0), (1, 0, 0), (1, 1, 0)])
        sketch = document.document.items[0].id
        assert document.add_extrude_operation_for_sketch(sketch, height=2.0)
        assert not mesh.mesh.is_valid
        saved = scene.serialize()["entities"][0]["components"]
        model = next(c["data"]["document"] for c in saved if c["type"] == "ProceduralMeshComponent")
        assert model == document.document.to_dict()
        scene.notify_editor_start()
        assert not mesh.mesh.is_valid
        scene.set_mode(engine_scene.SceneMode.STOP)
        assert mesh.mesh.is_valid and mesh.mesh.vertex_count > 0
        revision = mesh.mesh_revision
        scene.set_mode(engine_scene.SceneMode.INACTIVE)
        assert document.add_extrude_operation_for_sketch(sketch, height=1.0)
        assert mesh.mesh_revision == revision
        scene.set_mode(engine_scene.SceneMode.PLAY)
        assert mesh.mesh_revision > revision
    finally:
        scene.destroy()


def test_extrude_component_keeps_the_sketch_when_restoring_the_scene():
    from termin.bootstrap import bootstrap_player
    from termin.engine import SceneMode
    from termin.mesh.components import MeshComponent
    from termin.scene import TcScene

    bootstrap_player()
    scene = TcScene.create("extrude")
    try:
        entity = scene.create_entity("Wall")
        component = ProceduralMeshComponent()
        entity.add_component(component)
        assert component.add_contour_from_points([(0, 0, 0), (4, 0, 0), (4, 0, 3), (0, 0, 3)])
        assert component.add_extrude_operation(0.25)
        scene.set_mode(SceneMode.PLAY)
        mesh = entity.get_component(MeshComponent)
        assert mesh.mesh.is_valid and mesh.mesh.triangle_count == 12
        data = scene.serialize()
    finally:
        scene.destroy()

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
        assert mesh.mesh.is_valid and mesh.mesh.triangle_count == 12
        assert component.add_contour_from_points([(0, 0, 0), (4, 0, 0), (4, 1, 0)])
        assert not component.add_extrude_operation()
        assert len(model.operations) == 1
        assert component.add_extrude_operation_for_sketch(model.items[1].id)
        assert mesh.mesh.triangle_count > 12
    finally:
        restored.destroy()
