import subprocess
import sys
import textwrap


def _run_isolated(source: str) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        [sys.executable, "-c", textwrap.dedent(source)],
        check=False,
        capture_output=True,
        text=True,
    )


def test_script_mesh_roundtrip_builds_convex_hull_after_mesh_publication() -> None:
    result = _run_isolated(
        """
        from termin.bootstrap import bootstrap_player, shutdown_runtime
        from termin.colliders import ColliderType
        from termin.colliders.collider_component import ColliderComponent
        from termin.collision import CollisionWorld
        from termin.geombase import Ray3, Vec3
        from termin.mesh.components import MeshComponent, ScriptMeshComponent
        from termin.scene import TcScene
        from termin.mesh import TcMesh
        from termin.engine import scene as engine_scene, scene_ext_attached_names

        bootstrap_player()

        source = TcScene.create("script-mesh-collider-source")
        entity = source.create_entity("Generated")
        script = ScriptMeshComponent()
        entity.add_component(script)

        collider = ColliderComponent()
        collider.collider_type = "ConvexHull"
        collider.convex_hull_mesh_source = "MeshComponent"
        entity.add_component(collider)
        assert collider.collider_revision == 0
        assert "collision_world" not in scene_ext_attached_names(source)
        assert collider.collider is None
        script.generate()
        assert collider.collider_revision == 0
        ray = Ray3(Vec3(0, 0, 4), Vec3(0, 0, -1))
        assert CollisionWorld.from_scene(source).raycast_closest(ray).hit()
        source.set_mode(engine_scene.SceneMode.STOP)
        assert collider.collider.type() == ColliderType.ConvexHull

        payload = source.serialize()
        components = payload["entities"][0]["components"]
        components.sort(
            key=lambda item: {
                "MeshComponent": 0,
                "ColliderComponent": 1,
                "ScriptMeshComponent": 2,
            }.get(item["type"], 3)
        )
        source.destroy()

        restored = TcScene.create("script-mesh-collider-restored")
        restored.load_from_data(payload)
        restored_entity = restored.find_entity_by_name("Generated")
        restored_mesh = restored_entity.get_component(MeshComponent)
        restored_script = restored_entity.get_component(ScriptMeshComponent)
        restored_collider = restored_entity.get_component(ColliderComponent)

        assert restored_collider.collider_revision == 0
        restored.set_mode(engine_scene.SceneMode.PLAY)
        assert restored_mesh.mesh_is_generated
        assert restored_mesh.mesh.vertex_count == 36
        assert restored_collider.collider.type() == ColliderType.ConvexHull

        revision = restored_collider.collider_revision
        restored_mesh.notify_mesh_changed()
        assert restored_collider.collider_revision == revision + 1

        restored_mesh.set_generated_mesh(TcMesh())
        assert restored_collider.collider is None
        restored_script.generate()
        assert restored_mesh.mesh.vertex_count == 36
        assert restored_collider.collider.type() == ColliderType.ConvexHull

        restored.destroy()
        shutdown_runtime()
        """
    )

    output = result.stdout + result.stderr
    assert result.returncode == 0, output
    assert "[TcMesh] Mesh 'script_mesh' not found" not in output
    assert "requires a valid entity" not in output
    assert "requires source mesh with loaded vertex data" not in output
    assert "[ERROR]" not in output


def test_invalid_convex_hull_source_reports_once_without_fallback_box() -> None:
    result = _run_isolated(
        """
        from termin.bootstrap import bootstrap_player, shutdown_runtime
        from termin.colliders.collider_component import ColliderComponent
        from termin.scene import TcScene

        bootstrap_player()
        scene = TcScene.create("invalid-convex-hull-source")
        entity = scene.create_entity("Invalid")

        collider = ColliderComponent()
        collider.collider_type = "ConvexHull"
        collider.convex_hull_mesh_source = "MeshComponent"
        entity.add_component(collider)

        assert collider.collider_revision == 0
        collider.rebuild_collider()
        collider.rebuild_collider()
        assert collider.collider is None

        scene.destroy()
        shutdown_runtime()
        """
    )

    output = result.stdout + result.stderr
    assert result.returncode == 0, output
    message = (
        "ColliderComponent: ConvexHull MeshComponent source requires "
        "MeshComponent on the same entity"
    )
    assert output.count(message) == 1, output
    assert "failed to create collider" not in output
    assert "requires a valid entity" not in output


def test_inactive_world_raycast_prepares_only_collision_geometry() -> None:
    result = _run_isolated(
        r"""
        from pathlib import Path
        from tempfile import TemporaryDirectory

        from termin.bootstrap import bootstrap_player, shutdown_player
        from termin.colliders.collider_component import ColliderComponent
        from termin.collision import CollisionWorld
        from termin.default_assets.resource_manager import DefaultResourceManager
        from termin.engine import scene as engine_scene, scene_ext_attached_names
        from termin.geombase import Ray3, Vec3
        from termin.mesh import TcMesh, tc_mesh_is_loaded
        from termin.scene import TcScene
        from termin_assets import PreLoadResult, set_resource_manager_factory

        bootstrap_player()
        manager = DefaultResourceManager()
        set_resource_manager_factory(lambda: manager)
        scene = TcScene.create("cold collision queries")
        try:
            with TemporaryDirectory() as directory:
                mesh_path = Path(directory) / "tetrahedron.obj"
                mesh_path.write_text(
                    "v -1 -1 -1\nv 1 1 -1\nv 1 -1 1\nv -1 1 1\n"
                    "f 1 3 2\nf 1 2 4\nf 1 4 3\nf 2 3 4\n"
                )
                uuid = "cold-collider-tetrahedron"
                manager.register_file(PreLoadResult(
                    resource_type="mesh", path=str(mesh_path), content=None,
                    uuid=uuid, spec_data={"uuid": uuid},
                ))
                mesh = TcMesh.from_uuid(uuid)
                scene.load_from_data({
                    "extensions": {"collision_world": {}},
                    "entities": [{"uuid": "body", "name": "Body", "components": [
                        {"type": "MeshComponent", "data": {"mesh": {"type": "uuid", "uuid": uuid}}},
                        {"type": "ColliderComponent", "data": {"collider_type": "Box"}},
                    ]}],
                })
                entity = scene.find_entity_by_name("Body")
                collider = entity.get_component(ColliderComponent)
                collider.box_size = (2.0, 2.0, 2.0)
                saved = scene.serialize()
                assert "collision_world" not in scene_ext_attached_names(scene)
                assert collider.collider_revision == 0
                assert not tc_mesh_is_loaded(mesh)
                world = CollisionWorld.from_scene(scene)
                assert collider.collider_revision == 0
                ray = Ray3(Vec3(0, 0, 4), Vec3(0, 0, -1))
                assert world.raycast_closest(ray).hit()
                assert not tc_mesh_is_loaded(mesh)
                assert scene.serialize() == saved

                collider.collider_type = "ConvexHull"
                collider.convex_hull_mesh_source = "MeshComponent"
                assert not tc_mesh_is_loaded(mesh)
                assert world.raycast_closest(ray).hit()
                assert tc_mesh_is_loaded(mesh)
                built = collider.collider_revision
                assert world.raycast_closest(ray).hit()
                assert collider.collider_revision == built

                parent = scene.create_entity("Parent")
                entity.set_parent(parent)
                parent.transform.set_local_position(Vec3(10, 0, 0))
                assert not world.raycast_closest(ray).hit()
                entity.set_parent(None)
                assert world.raycast_closest(ray).hit()
                assert collider.collider_revision == built
                entity.remove_component(collider)
                fresh = scene.create_entity("Replacement")
                late = ColliderComponent()
                fresh.add_component(late)
                assert late.collider_revision == 0
                assert world.raycast_closest(ray).hit()
                assert late.collider_revision > 0

                queried_revision = late.collider_revision
                scene.set_mode(engine_scene.SceneMode.STOP)
                assert late.collider_revision == queried_revision
                assert world.size() == 1
                fresh.remove_component(late)
                active = ColliderComponent()
                fresh.add_component(active)
                assert active.collider_revision == 1
                scene.set_mode(engine_scene.SceneMode.PLAY)
                assert active.collider_revision == 1
                assert world.size() == 1
                assert world.raycast_closest(ray).hit()
                scene.set_mode(engine_scene.SceneMode.INACTIVE)
                fresh.remove_component(active)
                assert not world.raycast_closest(ray).hit()
                del active, collider, late
        finally:
            scene.destroy()
            set_resource_manager_factory(None)
            manager.clear_runtime_state()
            shutdown_player()
        """
    )
    output = result.stdout + result.stderr
    assert result.returncode == 0, output
    assert "[ERROR]" not in output
