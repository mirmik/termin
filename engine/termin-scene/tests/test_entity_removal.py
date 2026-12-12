import subprocess
import sys
import textwrap


def _run_python(code: str) -> None:
    subprocess.run([sys.executable, "-c", textwrap.dedent(code)], check=True)


def test_only_the_owning_scene_can_remove_a_live_entity():
    _run_python(
        """
        import termin.bootstrap
        from termin.scene import TcScene

        termin.bootstrap.bootstrap_player()
        owner = TcScene.create("owner")
        other = TcScene.create("other")
        entity = owner.create_entity("owned")
        peer = other.create_entity("peer")

        for destroyed in (False, True):
            if destroyed:
                other.destroy()
            for remove in (other.remove, other.remove_entity):
                try:
                    remove(entity)
                except RuntimeError as error:
                    assert "remove" in str(error)
                else:
                    raise AssertionError("foreign removal was accepted")
                assert entity.valid() and owner.root_entities == [entity]
                if not destroyed:
                    assert peer.valid() and other.root_entities == [peer]

        owner.remove_entity(entity)
        assert not entity.valid() and owner.entity_count() == 0
        owner.remove(entity)  # repeated removal is harmless
        owner.destroy()
        termin.bootstrap.shutdown_player()
        """
    )


def test_removing_parent_updates_world_positions_with_and_without_cached_transforms():
    _run_python(
        """
        import termin.bootstrap
        from termin.geombase import Vec3
        from termin.scene import TcScene

        termin.bootstrap.bootstrap_player()
        for warm in (False, True):
            scene = TcScene.create("orphaned-children")
            root = scene.create_entity("root")
            child = root.create_child("child")
            leaf = child.create_child("leaf")
            sibling = root.create_child("sibling")
            for entity, x in ((root, 3), (child, 1), (leaf, 2), (sibling, 5)):
                entity.transform.set_local_position(Vec3(x, 0, 0))
            if warm:
                assert child.transform.global_position.x == 4
                assert leaf.transform.global_position.x == 6
                assert sibling.transform.global_position.x == 8
            scene.remove(root)
            assert scene.root_entities == [child, sibling]
            assert child.parent is None and leaf.parent == child
            assert leaf.transform.global_position.x == 3
            assert child.transform.global_position.x == 1
            assert sibling.transform.global_position.x == 5
            scene.destroy()
        termin.bootstrap.shutdown_player()
        """
    )
