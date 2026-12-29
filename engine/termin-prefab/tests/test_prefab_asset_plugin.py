import json
import os
from pathlib import Path
import subprocess
import sys
import textwrap

import pytest

from termin.prefab.asset import PrefabAsset
from termin.prefab.asset_plugin import PrefabImportPlugin, create_import_plugin, create_runtime_plugin
from termin_assets import AssetContext, PreLoadResult


_OVERLAY = Path(os.environ["TERMIN_PYTHON_OVERLAY"])


class FakeResourceManager:
    def __init__(self) -> None:
        self.prefabs = {}
        self.by_uuid = {}

    def get_prefab_asset(self, name: str):
        return self.prefabs.get(name)

    def get_prefab_by_uuid(self, uuid: str):
        return self.by_uuid.get(uuid)

    def register_prefab(self, name: str, asset, source_path: str | None = None) -> None:
        self.prefabs[name] = asset
        self.by_uuid[asset.uuid] = asset
        if source_path is not None:
            asset.source_path = source_path


def _empty_entity_data(uuid: str, name: str) -> dict[str, object]:
    return {
        "uuid": uuid,
        "name": name,
        "priority": 0,
        "visible": True,
        "enabled": True,
        "pickable": True,
        "selectable": True,
        "layer": 0,
        "flags": 0,
        "pose": {
            "position": [0.0, 0.0, 0.0],
            "rotation": [0.0, 0.0, 0.0, 1.0],
        },
        "scale": [1.0, 1.0, 1.0],
        "components": [],
        "children": [],
    }


def _run_python(code: str) -> None:
    subprocess.run(
        [sys.executable, "--termin-overlay", str(_OVERLAY), "-c", textwrap.dedent(code)],
        check=True,
    )


def test_prefab_runtime_plugin_registers_lazy_asset() -> None:
    resource_manager = FakeResourceManager()
    result = PreLoadResult(
        resource_type="prefab",
        path="/tmp/Enemy.prefab",
        uuid="prefab-uuid",
    )

    create_runtime_plugin().register(
        AssetContext(resource_manager=resource_manager, name="Enemy", uuid="prefab-uuid"),
        result,
    )

    asset = resource_manager.get_prefab_asset("Enemy")
    assert isinstance(asset, PrefabAsset)
    assert asset.uuid == "prefab-uuid"
    assert asset.source_path == Path("/tmp/Enemy.prefab")
    assert not asset.is_loaded


def test_prefab_import_plugin_extracts_uuid(tmp_path: Path) -> None:
    prefab_path = tmp_path / "Enemy.prefab"
    prefab_path.write_text(
        '{"version": "3.0", "uuid": "prefab-uuid", "root": {"uuid": "enemy-root", "name": "Enemy", "components": [], "children": []}}',
        encoding="utf-8",
    )

    result = create_import_plugin().preload(str(prefab_path))

    assert result is not None
    assert result.resource_type == "prefab"
    assert result.uuid == "prefab-uuid"
    assert result.content is not None


def test_prefab_asset_file_helpers(tmp_path: Path) -> None:
    prefab_path = tmp_path / "Enemy.prefab"
    root_data = _empty_entity_data("enemy-root", "Enemy")
    prefab_path.write_text(
        json.dumps({"version": "3.0", "uuid": "prefab-uuid", "root": root_data}),
        encoding="utf-8",
    )

    asset = PrefabAsset.from_file(prefab_path)

    assert asset.name == "Enemy"
    assert asset.uuid == "prefab-uuid"
    assert asset.root_data == root_data
    assert asset.get_entity_count() == 1


def test_prefab_entry_point_factories() -> None:
    importer = create_import_plugin()
    assert type(importer) is PrefabImportPlugin
    assert importer.type_id == "prefab"
    assert create_runtime_plugin().type_id == "prefab"


def test_prefab_asset_instantiates_complete_hierarchy_in_target_scene() -> None:
    _run_python(
        """
        import termin.bootstrap
        from termin.prefab.asset import PrefabAsset
        from termin.scene import TcScene

        termin.bootstrap.bootstrap_player()

        source_scene = TcScene.create("prefab-source")
        source_root = source_scene.create_entity("Root")
        source_child = source_root.create_child("Child")
        source_child.create_child("Grandchild")
        asset = PrefabAsset.from_entity(source_root, name="Nested")

        assert asset.get_entity_count() == 3
        assert len(asset.root_data["children"]) == 1
        assert len(asset.root_data["children"][0]["children"]) == 1

        target_scene = TcScene.create("prefab-target")
        parent = target_scene.create_entity("Parent")
        first = asset.instantiate(scene=target_scene, parent=parent.transform)
        second = asset.instantiate(scene=target_scene, parent=parent.transform)

        assert first.scene.equal(target_scene)
        assert second.scene.equal(target_scene)
        assert first.parent == parent
        assert second.parent == parent
        assert first.uuid != second.uuid
        assert first.uuid != source_root.uuid

        first_child = first.find_child("Child")
        second_child = second.find_child("Child")
        assert first_child is not None and first_child.valid()
        assert second_child is not None and second_child.valid()
        assert first_child.uuid != second_child.uuid
        assert first_child.find_child("Grandchild").valid()

        target_scene.destroy()
        source_scene.destroy()
        termin.bootstrap.shutdown_player()
        """
    )


def test_prefab_state_registration_survives_rebootstrap() -> None:
    script = """
        from termin.bootstrap import bootstrap_player, shutdown_player
        from termin.inspect._inspect_native import runtime_type_registry_snapshot
        from termin.prefab import PrefabInstanceState
        from termin.prefab.asset import PrefabAsset
        from termin.scene import ComponentRegistry, TcScene

        def prefab_state_record():
            return next(record for record in runtime_type_registry_snapshot()
                        if record["name"] == "PrefabInstanceState")

        def instantiate_pair():
            source = TcScene.create("prefab-source")
            target = TcScene.create("prefab-target")
            try:
                root = source.create_entity("Root")
                child = root.create_child("Child")
                asset = PrefabAsset.from_entity(root)
                for _ in range(2):
                    instance = asset.instantiate(scene=target)
                    state = instance.get_component(PrefabInstanceState)
                    assert state.mapping_valid
                    assert state.entity_for_source(root.uuid) == instance
                    assert state.entity_for_source(child.uuid) == instance.find_child("Child")
                manual = target.create_entity("Manual")
                manual.add_component(PrefabInstanceState("manual-prefab"))
                assert manual.get_component(PrefabInstanceState).prefab_asset_uuid == "manual-prefab"
            finally:
                target.destroy()
                source.destroy()

        for _ in range(2):
            bootstrap_player()
            try:
                record = prefab_state_record()
                assert record["owner"] == "termin-prefab"
                instantiate_pair()
                assert prefab_state_record()["generation"] == record["generation"]
            finally:
                shutdown_player()
            assert not ComponentRegistry.instance().has("PrefabInstanceState")
    """
    completed = subprocess.run(
        [sys.executable, "-I", "-c", textwrap.dedent(script)],
        capture_output=True, text=True, timeout=30, check=False,
    )
    output = completed.stdout + completed.stderr
    assert completed.returncode == 0, output
    assert "active descriptor replacement rejected" not in output
    assert "failed to commit PrefabInstanceState" not in output


def test_prefab_placement_key_reproduces_saved_scene_in_fresh_processes(tmp_path: Path) -> None:
    script = """
        import sys
        from pathlib import Path

        from termin.bootstrap import bootstrap_player, shutdown_player
        from termin.engine import SceneKey, SceneManager, SceneRole
        from termin.inspect import InspectField
        from termin.prefab import PrefabInstanceState
        from termin.prefab.asset import PrefabAsset
        from termin.prefab.persistence import PrefabPersistence
        from termin.scene import Entity, PythonComponent, TcScene, publish_python_component

        class PlacementProbe(PythonComponent):
            inspect_fields = {
                "target": InspectField(path="target", label="Target", kind="entity"),
            }

            def __init__(self):
                super().__init__()
                self.target = None

        path = Path(sys.argv[1])
        variant = sys.argv[2] == "reorder"
        bootstrap_player()
        publish_python_component(PlacementProbe, owner="termin-prefab-placement-test")
        manager = SceneManager()
        source = TcScene.create("Bridge section source")
        key = SceneKey("Bridge", SceneRole.AUTHORING)
        try:
            section = source.add(Entity("Section", uuid="section-source"))
            deck = source.add(Entity("Walkway" if variant else "Deck", uuid="deck-source"))
            deck.set_parent(section)
            probe = PlacementProbe()
            probe.target = deck
            section.add_component(probe).source_id = "section-probe"
            prefab_path = path.with_suffix(".prefab")
            PrefabPersistence().save(section, prefab_path, uuid="bridge-section")
            asset = PrefabAsset.from_file(prefab_path)

            scene = manager.create_scene(key, [])
            scene.uuid = "bridge-scene"
            placed = {}
            for label in (("west", "east") if variant else ("east", "west")):
                root = asset.instantiate(
                    scene=scene,
                    placement_key=label,
                    name=("Renamed " if variant else "") + label,
                    position=(6 if label == "east" else -6, 0, 0),
                )
                placed[label] = (root.uuid, root.children()[0].uuid)
            assert len({uuid for pair in placed.values() for uuid in pair}) == 4
            observer = scene.add(Entity("Observer", uuid="bridge-observer"))
            observer_probe = PlacementProbe()
            observer_probe.target = scene.get_entity(placed["east"][1])
            observer.add_component(observer_probe).source_id = "observer-probe"

            assert manager.save_scene(key, str(path))
            assert manager.close_scene(key)
            scene = manager.load_scene(key, str(path))
            for root_uuid, child_uuid in placed.values():
                root = scene.get_entity(root_uuid)
                child = scene.get_entity(child_uuid)
                assert root.children() == [child]
                assert root.get_python_component("PlacementProbe").target == child
                state = root.get_component(PrefabInstanceState)
                assert state.mapping_valid
                assert state.entity_for_source("deck-source") == child
                assert state.component_owner_for_source("section-probe") == root
            observer = scene.get_entity("bridge-observer")
            assert observer.get_python_component("PlacementProbe").target.uuid == placed["east"][1]

            before = scene.serialize()
            try:
                asset.instantiate(scene=scene, placement_key="east", name="Duplicate")
            except RuntimeError as error:
                assert "placement_key 'east'" in str(error) and "bridge-scene" in str(error)
            else:
                raise AssertionError("duplicate key was accepted after loading the scene")
            assert scene.serialize() == before
        finally:
            manager.close_all_scenes()
            source.destroy()
            shutdown_player()
    """
    first, second, reordered = (tmp_path / f"{stem}.scene" for stem in ("first", "second", "reordered"))
    for path, variant in ((first, "original"), (second, "original"), (reordered, "reorder")):
        completed = subprocess.run(
            [sys.executable, "-I", "-c", textwrap.dedent(script), str(path), variant],
            capture_output=True, text=True, timeout=30, check=False,
        )
        assert completed.returncode == 0, completed.stdout + completed.stderr
    assert first.read_bytes() == second.read_bytes()

    def placement_ids(path):
        data = json.loads(path.read_bytes())
        return {
            entity["name"].removeprefix("Renamed "): (
                entity["uuid"],
                entity["children"][0]["uuid"],
                next(c["source_id"] for c in entity["components"] if c["type"] == "PrefabInstanceState"),
            )
            for entity in data["scene"]["entities"]
            if entity["name"] != "Observer"
        }

    identities = placement_ids(first)
    assert identities == placement_ids(reordered)
    assert identities["east"] == (
        "a8cd0ed4-5305-833d-afe7-1b25dd0ddd49",
        "fe929a23-b454-8c26-bce1-68f51d24a96e",
        "05cc0af0-c624-8842-8be2-798059d1222e",
    )


def test_prefab_reconcile_reproduces_new_child_ids_without_overwriting_collisions() -> None:
    _run_python(
        """
        from termin.bootstrap import bootstrap_player, shutdown_player
        from termin.prefab import PrefabAsset, PrefabDocument, PrefabInstanceState
        from termin.scene import Entity, TcScene

        bootstrap_player()
        source = TcScene.create("source")
        base = TcScene.create("base", "city")
        restored = TcScene.create("restored")
        fresh = TcScene.create("fresh")
        try:
            house = source.create_entity("House")
            house.create_child("Door")
            original = PrefabAsset.from_entity(house)
            first = original.instantiate(scene=base, placement_key="first")
            second = original.instantiate(scene=base)
            door_id = first.find_child("Door").uuid
            restored.load_from_data(base.serialize())

            house.create_child("Lamp")
            window = house.create_child("Window")
            data = PrefabDocument.capture(original.uuid, house).data
            updated = PrefabAsset(data=data, uuid=original.uuid)
            updated.apply_to_scenes((base,))
            assert first.find_child("Door").uuid == door_id
            window_id = first.find_child("Window").uuid
            assert second.find_child("Window").uuid != window_id
            fresh.uuid = base.uuid
            generated = updated.instantiate(scene=fresh, placement_key="first")
            assert generated.find_child("Window").uuid == window_id

            occupant = restored.add(Entity("Local", uuid=window_id))
            root = restored.get_entity(first.uuid)
            state = root.get_component(PrefabInstanceState)
            before = state.source_revision
            conflict = updated.apply_to_instance(root)
            assert not conflict.ok and window_id in conflict.failures[0].message
            assert restored.get_entity(window_id) == occupant
            assert state.source_revision == before
            assert not state.entity_for_source(window.uuid).valid()
            assert not root.find_child("Lamp").valid()

            restored.remove_entity(occupant)
            updated.apply_to_scenes((restored,))
            for placed in (first, second):
                copy = restored.get_entity(placed.uuid)
                assert copy.find_child("Window").uuid == placed.find_child("Window").uuid
        finally:
            for scene in (fresh, restored, base, source):
                scene.destroy()
            shutdown_player()
        """
    )


def test_prefab_hot_reload_reaches_only_live_native_instances() -> None:
    _run_python(
        """
        import copy

        import termin.bootstrap
        from termin.inspect import InspectField
        from termin.prefab import (
            PrefabInstanceState,
            PrefabOverrideValue,
            PrefabReconcilePhase,
            count_live_instances,
            find_live_instances,
        )
        from termin.prefab.asset import PrefabAsset
        from termin.prefab.persistence import document_from_data
        from termin.scene import PythonComponent, TcScene, publish_python_component

        termin.bootstrap.bootstrap_player()

        class PrefabHotReloadProbe(PythonComponent):
            inspect_fields = {
                "value": InspectField(path="value", label="Value", kind="int"),
            }

            def __init__(self):
                super().__init__()
                self.value = 0

        publish_python_component(PrefabHotReloadProbe)
        source_scene = TcScene.create("prefab-hot-reload-source")
        source_root = source_scene.create_entity("Root")
        source_component = PrefabHotReloadProbe()
        source_component.value = 1
        source_root.add_component(source_component)
        asset = PrefabAsset.from_entity(source_root, name="HotReload")

        first_scene = TcScene.create("prefab-hot-reload-first")
        second_scene = TcScene.create("prefab-hot-reload-second")
        unrelated_scene = TcScene.create("prefab-unrelated")
        unrelated = asset.instantiate(scene=unrelated_scene)
        first = asset.instantiate(scene=first_scene)
        doomed = asset.instantiate(scene=first_scene)
        second = asset.instantiate(scene=second_scene)
        assert count_live_instances(first_scene, asset.uuid) == 2
        assert find_live_instances(second_scene, asset.uuid) == [second]

        doomed_state = doomed.get_component(PrefabInstanceState)
        assert doomed_state is not None
        assert doomed_state.prefab_asset_uuid == asset.uuid
        first_scene.remove_entity(doomed)
        assert not doomed.valid()
        assert count_live_instances(first_scene, asset.uuid) == 1

        updated_data = copy.deepcopy(asset.data)
        updated_data["root"]["components"][0]["data"]["value"] = 9
        updated = PrefabAsset(
            data=updated_data,
            name="HotReload",
            uuid=asset.uuid,
        )
        asset.update_from(updated)
        assert first.get_python_component("PrefabHotReloadProbe").value == 1
        asset.apply_to_scenes((first_scene, second_scene))

        assert first.get_python_component("PrefabHotReloadProbe").value == 9
        assert second.get_python_component("PrefabHotReloadProbe").value == 9
        assert unrelated.get_python_component("PrefabHotReloadProbe").value == 1
        expected_revision = document_from_data(updated_data).source_revision
        assert first.get_component(PrefabInstanceState).source_revision == expected_revision
        assert second.get_component(PrefabInstanceState).source_revision == expected_revision

        structural_data = copy.deepcopy(updated_data)
        added_child = copy.deepcopy(structural_data["root"])
        added_child.update({
            "uuid": "hot-reload-added-child",
            "name": "AddedChild",
            "components": [],
            "children": [],
        })
        structural_data["root"]["children"].append(added_child)
        structural = PrefabAsset(
            data=structural_data,
            name="HotReload",
            uuid=asset.uuid,
        )
        structural_result = structural.apply_to_instance(first)
        assert structural_result.ok
        assert structural_result.structure_operation_count >= 1
        assert (
            structural_result.structure_operations_applied
            == structural_result.structure_operation_count
        )
        assert first.find_child("AddedChild").valid()
        removal_result = updated.apply_to_instance(first)
        assert removal_result.ok
        assert not first.find_child("AddedChild").valid()

        first_state = first.get_component(PrefabInstanceState)
        first_probe = first.get_python_component("PrefabHotReloadProbe")
        first_probe.value = 42
        first_state.set_property_override(
            updated_data["root"]["uuid"],
            updated_data["root"]["components"][0]["source_id"],
            "value",
            "int",
            PrefabOverrideValue.from_python(42, kind="int"),
        )
        overridden_data = copy.deepcopy(updated_data)
        overridden_data["root"]["components"][0]["data"]["value"] = 11
        overridden = PrefabAsset(
            data=overridden_data,
            name="HotReload",
            uuid=asset.uuid,
        )
        overridden_result = overridden.apply_to_instance(first)
        assert overridden_result.ok
        assert overridden_result.revision_updated
        assert overridden_result.override_count == 1
        assert overridden_result.overrides_applied == 1
        assert first_probe.value == 42
        assert first_state.property_override_count == 1
        overridden.apply_to_scenes((first_scene, second_scene))
        assert first_probe.value == 42
        assert second.get_python_component("PrefabHotReloadProbe").value == 11
        assert unrelated.get_python_component("PrefabHotReloadProbe").value == 1

        broken_data = copy.deepcopy(overridden_data)
        broken_data["root"]["components"][0]["data"]["unknown_field"] = 5
        broken = PrefabAsset(data=broken_data, name="HotReload", uuid=asset.uuid)
        completed_revision = first_state.source_revision
        broken_result = broken.apply_to_instance(first)
        assert not broken_result.ok
        assert not broken_result.revision_updated
        assert first_state.source_revision == completed_revision
        assert len(broken_result.failures) == 1
        assert broken_result.failures[0].phase == PrefabReconcilePhase.SOURCE_VALUE
        assert broken_result.failures[0].field_path == "unknown_field"
        assert first_state.property_override_count == 1
        assert first_probe.value == 42

        stale = TcScene(first_scene.scene_handle())
        first_scene.destroy()
        assert count_live_instances(stale, asset.uuid) == 0
        assert count_live_instances(second_scene, asset.uuid) == 1
        second_scene.destroy()
        assert count_live_instances(unrelated_scene, asset.uuid) == 1
        unrelated_scene.destroy()
        source_scene.destroy()
        termin.bootstrap.shutdown_player()
        """
    )


def test_saved_scene_refreshes_changed_prefab_fields_and_keeps_overrides() -> None:
    _run_python(
        """
        from pathlib import Path
        from tempfile import TemporaryDirectory

        from termin.bootstrap import bootstrap_player, shutdown_player
        from termin.engine import SceneKey, SceneManager, SceneRole
        from termin.prefab import (
            PrefabAsset, PrefabInstanceState, PrefabOverrideValue, find_live_instances,
        )
        from termin.prefab.persistence import PrefabPersistence, load_document
        from termin.render_components import MeshRenderer
        from termin.scene import TcScene

        bootstrap_player()
        manager = SceneManager()
        source = TcScene.create("Paving source")
        key = SceneKey("Yard", SceneRole.AUTHORING)
        try:
            with TemporaryDirectory() as directory:
                prefab_path = Path(directory) / "Paving.prefab"
                scene_path = str(Path(directory) / "Yard.scene")
                paving = source.create_entity("Paving")
                renderer = MeshRenderer(cast_shadow=True)
                paving.add_component(renderer)
                asset = PrefabAsset.from_entity(paving)
                component = next(c for c in asset.root_data["components"] if c["type"] == "MeshRenderer")
                # The original asset predates the static_batching field.
                del component["data"]["static_batching"]
                assert asset.save_to_file(prefab_path)
                original = PrefabAsset.from_file(prefab_path)
                scene = manager.create_scene(key, [])
                standard = original.instantiate(scene=scene)
                custom = original.instantiate(scene=scene)
                state = custom.get_component(PrefabInstanceState)
                state.set_property_override(
                    paving.uuid, component["source_id"], "static_batching", "bool",
                    PrefabOverrideValue.from_python(False, kind="bool"),
                )
                old_revision = state.source_revision
                standard_id, custom_id = standard.uuid, custom.uuid
                assert manager.save_scene(key, scene_path)
                assert manager.close_scene(key)

                renderer.static_batching = True
                renderer.cast_shadow = False
                PrefabPersistence().save(paving, prefab_path)
                updated = PrefabAsset.from_file(prefab_path)
                new_revision = load_document(prefab_path).source_revision
                assert updated.uuid == original.uuid
                assert new_revision != old_revision

                def check(scene, revision, batching, shadow):
                    for uuid, expected_batching, overrides in (
                        (standard_id, batching, 0), (custom_id, False, 1),
                    ):
                        root = scene.get_entity(uuid)
                        state = root.get_component(PrefabInstanceState)
                        assert state.mapping_valid and state.source_revision == revision
                        assert state.property_override_count == overrides
                        renderer = root.get_component(MeshRenderer)
                        assert renderer.static_batching is expected_batching
                        assert renderer.cast_shadow is shadow

                scene = manager.load_scene(key, scene_path)
                check(scene, old_revision, batching=False, shadow=True)
                for root in find_live_instances(scene, updated.uuid):
                    result = updated.apply_to_instance(root)
                    assert result.ok and result.revision_updated
                    assert result.overrides_applied == (1 if root.uuid == custom_id else 0)
                check(scene, new_revision, batching=True, shadow=False)
                assert manager.save_scene(key, scene_path)
                assert manager.close_scene(key)
                scene = manager.load_scene(key, scene_path)
                check(scene, new_revision, batching=True, shadow=False)
        finally:
            manager.close_all_scenes()
            source.destroy()
            shutdown_player()
        """
    )


def test_prefab_file_reload_uses_subscribers_current_scenes() -> None:
    _run_python(
        """
        import json
        from pathlib import Path
        from tempfile import TemporaryDirectory

        import termin.bootstrap
        from termin.prefab import (
            PrefabAsset, PrefabInstanceState, create_import_plugin,
            create_runtime_plugin, subscribe_prefab_reloads,
        )
        from termin.prefab.persistence import document_from_data
        from termin.scene import TcScene
        from termin_assets import AssetRuntimeManager, FileReloadStatus

        termin.bootstrap.bootstrap_player()
        manager = AssetRuntimeManager()
        registry = manager.ensure_runtime_asset_registry("prefab", PrefabAsset, lambda asset: asset)
        manager.asset_type_plugins.register_runtime(create_runtime_plugin())
        source = TcScene.create("prefab-source")
        first = TcScene.create("prefab-first")
        other = TcScene.create("prefab-other")
        with TemporaryDirectory() as directory:
            path = Path(directory) / "Scoped.prefab"
            original = PrefabAsset.from_entity(source.create_entity("Root"))
            assert original.save_to_file(path)
            asset = PrefabAsset.from_file(path)
            registry.register(asset.name, asset)
            a = asset.instantiate(scene=first).get_component(PrefabInstanceState)
            b = asset.instantiate(scene=other).get_component(PrefabInstanceState)
            original_revision = a.source_revision
            assert b.source_revision == original_revision
            scope = [first]
            subscription = subscribe_prefab_reloads(manager, lambda: tuple(scope))

            def reload(priority):
                data = json.loads(path.read_text(encoding="utf-8"))
                data["root"]["priority"] = priority
                path.write_text(json.dumps(data), encoding="utf-8")
                result = create_import_plugin().preload(str(path))
                before = asset.version
                assert manager.reload_file_status(result) == FileReloadStatus.RELOADED
                assert asset.version == before + 1
                assert asset.format_version == "3.0"
                return document_from_data(data).source_revision

            first_revision = reload(1)
            assert first_revision != original_revision
            assert a.source_revision == first_revision
            assert b.source_revision == original_revision
            scope[:] = [other]
            other_revision = reload(2)
            assert other_revision != first_revision
            assert a.source_revision == first_revision
            assert b.source_revision == other_revision
            subscription.close()
            reload(3)
            assert a.source_revision == first_revision
            assert b.source_revision == other_revision
        first.destroy()
        other.destroy()
        source.destroy()
        termin.bootstrap.shutdown_player()
        """
    )


def test_prefab_asset_reports_invalid_source_without_partial_scene_changes() -> None:
    _run_python(
        """
        import termin.bootstrap
        from termin.prefab.asset import PrefabAsset
        from termin.scene import TcScene

        termin.bootstrap.bootstrap_player()
        scene = TcScene.create("prefab-invalid-source")
        initial_count = scene.entity_count()
        base = {
            "priority": 0,
            "visible": True,
            "enabled": True,
            "pickable": True,
            "selectable": True,
            "layer": 0,
            "flags": 0,
            "pose": {
                "position": [0.0, 0.0, 0.0],
                "rotation": [0.0, 0.0, 0.0, 1.0],
            },
            "scale": [1.0, 1.0, 1.0],
            "components": [],
            "children": [],
        }
        asset = PrefabAsset(
            name="Broken",
            uuid="broken-prefab",
            data={
                "version": "3.0",
                "uuid": "broken-prefab",
                "root": {
                    **base,
                    "uuid": "duplicate-source-id",
                    "name": "Root",
                    "children": [{
                        **base,
                        "uuid": "duplicate-source-id",
                        "name": "Child",
                    }],
                },
            },
        )

        try:
            asset.instantiate(scene=scene)
        except RuntimeError as exc:
            assert "duplicates entity source identity" in str(exc)
        else:
            raise AssertionError("invalid prefab must fail")

        assert scene.entity_count() == initial_count
        scene.destroy()
        termin.bootstrap.shutdown_player()
        """
    )


def test_prefab_v3_persistence_rejects_legacy_and_saves_atomically(
    tmp_path: Path,
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    from termin.prefab._prefab_native import PrefabDocument
    from termin.prefab.persistence import atomic_write_document, load_document

    legacy_path = tmp_path / "Legacy.prefab"
    legacy_path.write_text(
        '{"version":"2.0","uuid":"legacy","root":{}}',
        encoding="utf-8",
    )
    with pytest.raises(ValueError, match="unsupported prefab version"):
        load_document(legacy_path)
    assert legacy_path.read_text(encoding="utf-8").startswith('{"version":"2.0"')

    target = tmp_path / "Atomic.prefab"
    target.write_text("original", encoding="utf-8")
    document = PrefabDocument.empty("asset-id", "root-id", "[Root]")

    def fail_replace(source: Path, destination: Path) -> None:
        raise OSError(f"replace failed: {source} -> {destination}")

    monkeypatch.setattr("termin.prefab.persistence.os.replace", fail_replace)
    with pytest.raises(OSError, match="replace failed"):
        atomic_write_document(document, target)

    assert target.read_text(encoding="utf-8") == "original"
    assert list(tmp_path.glob("*.tmp")) == []
