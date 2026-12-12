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
