import os
import subprocess
import sys
import textwrap


def test_script_mesh_roundtrip_has_one_mesh_and_no_missing_renderer_error() -> None:
    result = subprocess.run(
        [
            sys.executable,
            "--termin-overlay",
            os.environ["TERMIN_PYTHON_OVERLAY"],
            "-c",
            textwrap.dedent(
                """
                import sys
                from termin.bootstrap import bootstrap_player, shutdown_runtime
                from termin.engine import scene as engine_scene
                from termin.mesh import TcMesh
                from termin.mesh.components import MeshComponent, ProceduralMeshComponent, ScriptMeshComponent
                from termin.scene import ComponentRegistry, TcScene

                bootstrap_player()
                assert "termin.csg._csg_native" not in sys.modules
                assert "termin.csg.editor_controller" not in sys.modules
                document = ProceduralMeshComponent()
                assert document.serialize_data()["document"]["items"] == []
                assert "termin.csg._csg_native" not in sys.modules
                del document
                assert ComponentRegistry.instance().requirements_of(
                    "ScriptMeshComponent"
                ) == ["MeshComponent"]

                source = TcScene.create("script-mesh-source")
                entity = source.create_entity("Generated")
                entity.add_component(ScriptMeshComponent())
                source.notify_editor_start()
                mesh = entity.get_component(MeshComponent)
                assert not mesh.mesh.is_valid
                cold = source.serialize()["entities"][0]["components"]
                assert next(c for c in cold if c["type"] == "ScriptMeshComponent")["data"]["script"]
                assert "termin.csg._csg_native" not in sys.modules
                source.set_mode(engine_scene.SceneMode.STOP)
                assert source.consume_render_request()
                assert mesh.mesh.is_valid
                assert "termin.csg._csg_native" in sys.modules
                assert "termin.csg.editor_controller" not in sys.modules
                revision = mesh.mesh_revision
                source.set_mode(engine_scene.SceneMode.INACTIVE)
                source.set_mode(engine_scene.SceneMode.PLAY)
                assert mesh.mesh_revision == revision
                source.set_mode(engine_scene.SceneMode.INACTIVE)
                mesh.set_generated_mesh(TcMesh())
                source.set_mode(engine_scene.SceneMode.STOP)
                assert mesh.mesh.is_valid
                payload = source.serialize()

                components = payload["entities"][0]["components"]
                serialized_mesh = next(
                    item for item in components if item["type"] == "MeshComponent"
                )["data"]
                assert serialized_mesh["mesh_generated"] is True
                assert serialized_mesh["mesh"]["type"] == "none"
                components.sort(
                    key=lambda item: 0 if item["type"] == "ScriptMeshComponent" else 1
                )
                source.destroy()

                restored = TcScene.create("script-mesh-restored")
                restored.load_from_data(payload)
                restored_entity = restored.find_entity_by_name("Generated")
                mesh_components = [
                    component
                    for component in restored_entity.components
                    if isinstance(component, MeshComponent)
                ]
                assert len(mesh_components) == 1
                assert not mesh_components[0].mesh.is_valid
                restored.set_mode(engine_scene.SceneMode.STOP)
                assert mesh_components[0].mesh.is_valid

                restored.destroy()
                shutdown_runtime()
                """
            ),
        ],
        check=False,
        capture_output=True,
        text=True,
    )

    output = result.stdout + result.stderr
    assert result.returncode == 0, output
    assert "[RenderingManager] instance() called but no instance set" not in output
    assert "[ScriptMeshComponent] Failed to request render update" not in output
    assert "[TcMesh] Mesh 'script_mesh' not found" not in output
    assert "[ERROR]" not in output
