import os
import subprocess
import sys


def test_default_scene_mesh_and_material_refs_survive_editor_roundtrip() -> None:
    # Isolate the editor's global resource registry from the rest of the suite.
    result = subprocess.run(
        [sys.executable, "--termin-overlay", os.environ["TERMIN_PYTHON_OVERLAY"], __file__],
        capture_output=True,
        text=True,
    )
    output = result.stdout + result.stderr
    assert result.returncode == 0, output
    assert "[ERROR]" not in output


def _roundtrip():
    from termin.bootstrap import bootstrap_editor, shutdown_editor
    from termin.default_assets.resource_manager import DefaultResourceManager
    from termin.materials import TcMaterial
    from termin.mesh.components import MeshComponent
    from termin.project import make_default_scene
    from termin.render_components import MeshRenderer
    from termin.scene import TcScene

    material_uuid = "00000000-0001-0000-0001-000000000001"
    meshes = {
        "Cube": ("Cube", "00000000-0000-0000-0003-000000000001"),
        "Ground": ("Plane", "00000000-0000-0000-0003-000000000003"),
    }
    bootstrap_editor()
    try:
        resources = DefaultResourceManager.instance()
        resources.register_builtin_meshes()
        resources.register_material("CookTorrancePBR", TcMaterial.create("CookTorrancePBR", material_uuid))

        data = make_default_scene()["scene"]
        for stage in ("source", "restored"):
            scene = TcScene.create(stage)
            try:
                assert scene.load_from_data(data) == len(data["entities"]), stage
                data = scene.serialize()
                entities = {item["name"]: item for item in data["entities"]}
                for name, (mesh, uuid) in meshes.items():
                    entity = scene.find_entity_by_name(name)
                    assert entity.get_component(MeshComponent).mesh.uuid == uuid, (stage, name)
                    assert entity.get_component(MeshRenderer).material.uuid == material_uuid, (stage, name)
                    components = {item["type"]: item["data"] for item in entities[name]["components"]}
                    assert components["MeshComponent"]["mesh"] == {
                        "uuid": uuid, "name": mesh, "type": "uuid", "kind": "tc_mesh",
                    }, (stage, name)
                    assert "mesh" not in components["MeshRenderer"], (stage, name)
                    assert components["MeshRenderer"]["material"] == {
                        "uuid": material_uuid, "name": "CookTorrancePBR", "type": "uuid", "kind": "tc_material",
                    }, (stage, name)
            finally:
                scene.destroy()
    finally:
        DefaultResourceManager.shutdown_instance()
        shutdown_editor()


if __name__ == "__main__":
    _roundtrip()
