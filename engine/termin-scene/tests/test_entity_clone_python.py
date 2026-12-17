import subprocess
import sys
import textwrap


def _run_python(code: str) -> None:
    subprocess.run(
        [sys.executable, "-c", textwrap.dedent(code)],
        check=True,
    )


def test_entity_clone_preserves_python_component_data_and_parent():
    _run_python(
        """
        import termin.bootstrap
        from termin.inspect import InspectField
        from termin.scene import Entity, PythonComponent, TcScene, publish_python_component

        termin.bootstrap.bootstrap_player()

        class ProbeClonePythonComponent(PythonComponent):
            inspect_fields = {
                "value": InspectField(path="value", label="Value", kind="int"),
                "offset": InspectField(path="offset", kind="double"),
                "samples": InspectField(path="samples", kind="list[double]"),
            }

            def __init__(self):
                super().__init__()
                self.value = 0
                self.offset = 0.0
                self.samples = []

        publish_python_component(ProbeClonePythonComponent, owner="termin-scene-test")

        scene = TcScene.create("python-clone-test")
        parent = scene.create_entity("parent")
        root = scene.create_entity("root")
        root.set_parent(parent)

        component = ProbeClonePythonComponent()
        component.value = 37
        component.offset = 1.0000000000000002
        component.samples = [1.125, 7.625]
        root.add_component(component)
        assert component.source_id

        # The Python inspection path must preserve doubles, including nested values.
        fields = component.serialize_data()
        assert fields["offset"] == component.offset, fields
        assert fields["samples"] == component.samples, fields

        source_data = root.serialize_hierarchy()
        assert source_data["uuid"] == root.uuid
        assert source_data["name"] == "root"
        assert source_data["components"][0]["type"] == "ProbeClonePythonComponent"
        assert source_data["components"][0]["source_id"] == component.source_id
        assert source_data["components"][0]["data"]["value"] == 37
        assert source_data["components"][0]["data"]["offset"] == component.offset
        assert source_data["components"][0]["data"]["samples"] == component.samples

        clone_data, uuid_remap = Entity.make_clone_payload(source_data, "_copy")
        assert clone_data["name"] == "root_copy"
        assert clone_data["uuid"] != root.uuid
        assert clone_data["components"][0]["type"] == "ProbeClonePythonComponent"
        assert clone_data["components"][0]["data"]["value"] == 37
        clone_data = Entity.remap_entity_refs(clone_data, uuid_remap)

        clone_from_data = Entity.deserialize_hierarchy(clone_data, scene, parent)
        assert clone_from_data is not None
        assert clone_from_data.valid()
        assert clone_from_data.name == "root_copy"
        assert clone_from_data.parent == parent
        cloned_from_data_component = clone_from_data.get_python_component("ProbeClonePythonComponent")
        assert cloned_from_data_component is not None
        assert cloned_from_data_component.value == 37
        assert cloned_from_data_component.offset == component.offset
        assert cloned_from_data_component.samples == component.samples
        assert cloned_from_data_component.source_id == component.source_id

        clone = root.clone("_copy")
        assert clone is not None
        assert clone.valid()
        assert clone.name == "root_copy"
        assert clone.parent == parent

        cloned_component = clone.get_python_component("ProbeClonePythonComponent")
        assert cloned_component is not None
        assert cloned_component.value == 37
        assert cloned_component is not component

        scene.destroy()
        termin.bootstrap.shutdown_player()
        """
    )


def test_nullable_entity_references_roundtrip_and_clone():
    _run_python(
        """
        import termin.bootstrap
        from termin.inspect import InspectField
        from termin.inspect.kind import KindRegistry
        from termin.scene import PythonComponent, TcScene, publish_python_component

        termin.bootstrap.bootstrap_player()

        class NullableLinks(PythonComponent):
            inspect_fields = {
                "target": InspectField(path="target", kind="entity"),
                "targets": InspectField(path="targets", kind="list[entity]"),
            }

            def __init__(self):
                super().__init__()
                self.target = None
                self.targets = []

        publish_python_component(NullableLinks, owner="termin-scene-test")
        scene = TcScene.create("nullable-links")
        root = scene.create_entity("root")
        links = NullableLinks()
        root.add_component(links)
        assert root.serialize()["components"][0]["data"]["target"] == {}

        links.target = root
        links.targets = [None, root]
        ref = {"uuid": root.uuid, "name": root.name}
        data = scene.serialize()["entities"][0]["components"][0]["data"]
        assert data["target"] == ref
        assert data["targets"] == [{}, ref]

        links.deserialize_data({"target": {}})
        assert links.target is None
        saved = scene.serialize()
        fields = saved["entities"][0]["components"][0]["data"]
        assert fields["target"] == {}
        clone = root.clone("_copy")
        copied = clone.get_python_component("NullableLinks")
        assert copied.target is None
        assert copied.targets == [None, clone]

        # Also accept bare UUIDs and null list entries in older data.
        fields["target"] = root.uuid
        fields["targets"] = [None, {"uuid": root.uuid}]
        restored = TcScene.create("restored")
        restored.load_from_data(saved)
        owner = restored.get_entity(root.uuid)
        loaded = owner.get_python_component("NullableLinks")
        assert loaded.target == owner
        assert loaded.targets == [None, owner]

        assert KindRegistry.serialize("entity", None) == {}
        assert KindRegistry.deserialize("entity", {}) is None
        assert KindRegistry.deserialize("entity", None) is None
        try:
            KindRegistry.serialize("entity", 42)
        except TypeError as error:
            assert "Entity" in str(error)
        else:
            raise AssertionError("Invalid entity reference accepted")
        restored.destroy()
        scene.destroy()
        termin.bootstrap.shutdown_player()
        """
    )


def test_migration_checks_the_whole_branch_before_transferring_ownership():
    _run_python(
        """
        import termin.bootstrap
        from termin.scene import PythonComponent, TcScene

        termin.bootstrap.bootstrap_player()
        source = TcScene.create("source")
        target = TcScene.create("target")
        parent = source.create_entity("parent")
        root = parent.create_child("root")
        first = root.create_child("first")
        second = root.create_child("second")
        leaf = second.create_child("leaf")
        sentinel = target.create_entity("sentinel")

        class MigrationProbe(PythonComponent):
            pass

        probe = MigrationProbe()
        root.add_component(probe)
        branch = [root, first, second, leaf]
        uuids = [node.uuid for node in branch]
        for conflict in (root, second, leaf):
            assert target.load_from_data({"entities": [{"name": "duplicate", "uuid": conflict.uuid}]}) == 1
            duplicate = target.get_entity(conflict.uuid)
            assert not target.migrate_entity(root).valid()
            assert source.entity_count() == 5 and target.entity_count() == 2
            assert [source.get_entity(uuid) for uuid in uuids] == branch
            assert parent.children() == [root] and root.children() == [first, second]
            assert second.children() == [leaf]
            assert probe.entity == root and root.get_python_component("MigrationProbe") is probe
            assert target.root_entities == [sentinel, duplicate]
            assert target.get_entity(conflict.uuid) == duplicate
            target.remove(duplicate)

        moved = target.migrate_entity(root)
        assert moved.valid() and probe.entity == moved
        assert not any(node.valid() for node in branch)
        assert source.entity_count() == 1 and parent.children() == []
        assert target.entity_count() == 5 and target.root_entities == [sentinel, moved]
        assert [node.uuid for node in moved.children()] == uuids[1:3]
        assert target.get_entity(uuids[3]).parent == target.get_entity(uuids[2])
        target.destroy()
        source.destroy()
        termin.bootstrap.shutdown_player()
        """
    )


def test_python_entity_constructor_and_scene_migration_preserve_explicit_uuid():
    _run_python(
        """
        import termin.bootstrap
        from termin.scene import Entity, TcScene

        termin.bootstrap.bootstrap_player()

        uuid = "python-entity-stable-uuid"
        standalone = Entity("standalone", uuid)
        assert standalone.uuid == uuid

        scene = TcScene.create("python-entity-migration")
        migrated = scene.migrate_entity(standalone)
        assert migrated.valid()
        assert migrated.uuid == uuid
        assert scene.get_entity(uuid) == migrated

        duplicate = Entity("duplicate", uuid)
        assert duplicate.uuid == uuid
        rejected = scene.migrate_entity(duplicate)
        assert not rejected.valid()
        assert duplicate.valid()
        assert scene.get_entity(uuid) == migrated
        """
    )
