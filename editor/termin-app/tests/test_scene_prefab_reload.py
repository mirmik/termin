"""Asset reload must rebuild the document from placement layers, never patch its projection."""

import json
from types import SimpleNamespace

import pytest

from termin.bootstrap import bootstrap_player, shutdown_player
from termin.editor_core.editor_commands import AddEntityCommand
from termin.editor_core.scene_hierarchy_model import SceneHierarchyController
from termin.engine import SceneManager
from termin.prefab import (
    PrefabAsset, PrefabInstanceState, PrefabOverrideValue,
    create_import_plugin, create_runtime_plugin, subscribe_prefab_reloads,
)
from termin.prefab.persistence import document_from_data
from termin.scene import TcScene
from termin.scene.scene_document import new_derived_document, read_scene_chain, write_scene_document
from termin.scene.scene_overrides import FieldAddress, SceneOverrides
from termin_assets import AssetRuntimeManager, FileReloadStatus

from test_scene_file_controller_load import _authoring_key, _build_controller


@pytest.fixture(scope="module", autouse=True)
def player():
    bootstrap_player()
    yield
    shutdown_player()


def _light(scene, uid):
    return scene.get_entity(uid).get_tc_component("LightComponent")


def _intensity(scene, uid):
    return _light(scene, uid).require_field("intensity")


@pytest.fixture
def houses(tmp_path, monkeypatch):
    source = TcScene.create("source")
    plain = TcScene.create("plain", "base")
    manager = SceneManager()
    manager.create_scene(_authoring_key("old"))
    assets = AssetRuntimeManager()
    registry = assets.ensure_runtime_asset_registry("prefab", PrefabAsset, lambda asset: asset)
    assets.asset_type_plugins.register_runtime(create_runtime_plugin())
    calls = []
    controller, _, active = _build_controller(
        monkeypatch, calls, project_root=tmp_path, manager=manager,
        get_prefab_by_uuid=lambda uuid: assets.get_runtime_asset_by_uuid("prefab", uuid),
    )
    scope = []
    subscription = subscribe_prefab_reloads(assets, lambda: tuple(scope))
    try:
        root = source.create_entity("House")
        lamp = root.create_child("Lamp")
        lamp.add_component_by_name("LightComponent")
        _light(source, lamp.uuid).set_field_checked("intensity", 10.)
        door = root.create_child("Door")
        window = root.create_child("Window")
        path = tmp_path / "House.prefab"
        assert PrefabAsset.from_entity(root).save_to_file(path)
        asset = PrefabAsset.from_file(path)
        registry.register(asset.name, asset)
        first, second = [asset.instantiate(scene=plain).get_component(PrefabInstanceState) for _ in range(2)]
        a, b = [state.entity_for_source(lamp.uuid).uuid for state in (first, second)]
        sid = _light(plain, a).source_id
        _light(plain, a).set_field_checked("intensity", 15.)
        first.set_property_override(lamp.uuid, sid, "intensity", "double", PrefabOverrideValue.from_python(15., "double"))
        base = tmp_path / "Generated.scene"
        base.write_text(json.dumps({"scene": plain.serialize()}))
        generated, = read_scene_chain(tmp_path, base)
        address = FieldAddress(a, "LightComponent", "intensity")
        door_id = first.entity_for_source(door.uuid).uuid
        city = new_derived_document(tmp_path, "City.scene", generated)
        patch = SceneOverrides(str(city.path)).set(address, 20., source_id=sid, kind="double")
        city = city.with_overrides(patch.set(FieldAddress(door_id, None, "suppressed"), True).local)
        write_scene_document(city)
        night = new_derived_document(tmp_path, "Night.scene", city)
        patch = SceneOverrides(str(night.path)).set(address, 40., source_id=sid, kind="double")
        write_scene_document(night.with_overrides(patch.local))

        def update(value, *, notify=False, add_child=False):
            data = json.loads(path.read_text())
            children = data["root"]["children"]
            child = next(item for item in children if item["uuid"] == lamp.uuid)
            child["components"][0]["data"]["intensity"] = value
            if add_child:
                template = next(n for n in children if n["uuid"] == door.uuid)
                children.append({**template, "name": "Balcony", "uuid": "balcony"})
            path.write_text(json.dumps(data))
            if notify:
                result = create_import_plugin().preload(str(path))
                assert assets.reload_file_status(result) == FileReloadStatus.RELOADED
            else:
                asset.update_from(PrefabAsset.from_file(path))

        yield SimpleNamespace(
            controller=controller, active=active, asset=asset, scope=scope, update=update, calls=calls,
            address=address, first=first.entity.uuid, second=second.entity.uuid, a=a, b=b, door=door_id,
            window=first.entity_for_source(window.uuid).uuid, other=second.entity_for_source(window.uuid).uuid,
            base=base, city=city.path, night=night.path, plain=plain, lamp=lamp.uuid, sid=sid,
        )
    finally:
        subscription.close()
        for entry in manager.scene_entries():
            manager.close_scene(entry.key)
        source.destroy()
        plain.destroy()


@pytest.mark.parametrize("route", ["open", "explicit", "notification"])
def test_refresh_then_save_reopen_and_reset_each_layer(houses, route):
    h = houses
    c = h.controller
    before = [path.read_bytes() for path in (h.base, h.city, h.night)]
    if route == "open":
        h.update(11.)
    assert c.load_scene_from_file(str(h.night)), h.calls[-3:]
    old = c.editing
    assert _intensity(old.scene, h.a) == 40
    assert _intensity(old.scene, h.b) == (11 if route == "open" else 10)
    old.edit_fields({h.address: 50., FieldAddress(h.window, None, "name"): "West"}, "Night").do()
    with pytest.raises(ValueError, match="apply_to_scenes"):
        h.asset.apply_to_instance(old.scene.get_entity(h.first))
    if route != "open":
        h.scope.extend([old.scene, old.scene])
        if route == "explicit":
            h.update(11.)
            h.asset.apply_to_scenes(h.scope)
        else:
            h.update(11., notify=True)
        assert not old.scene.is_alive(), h.calls[-3:]
    assert c.editing.dirty
    assert [path.read_bytes() for path in (h.base, h.city, h.night)] == before

    def check():
        session = c.editing
        scene = session.scene
        assert [_intensity(scene, uid) for uid in (h.a, h.b)] == [50, 11]
        assert scene.get_entity(h.window).name == "West"
        assert scene.get_entity(h.other).name == "Window"
        assert scene.get_entity(h.door) is None
        state = scene.get_entity(h.first).get_component(PrefabInstanceState)
        assert state.mapping_valid and state.property_override_count == 1
        assert state.get_property_override(h.lamp, h.sid, "intensity").to_python() == 15
        assert set(session.layer.local["entities"]) == {h.a, h.window}
        assert not session.diagnostics
        session.check_projection()

    check()
    assert c.save_scene_to_file(str(h.night))
    assert c.load_scene_from_file(str(h.night))
    assert not c.editing.dirty
    check()
    c.editing.field_action(h.a, "LightComponent", "intensity", reset=True).do()
    assert _intensity(c.editing.scene, h.a) == 20
    assert c.load_scene_from_file(str(h.city))
    c.editing.field_action(h.a, "LightComponent", "intensity", reset=True).do()
    assert _intensity(c.editing.scene, h.a) == 15
    assert [path.read_bytes() for path in (h.base, h.city)] == before[:2]
    assert _intensity(h.plain, h.b) == 10
    h.asset.apply_to_scenes([h.plain])
    assert [_intensity(h.plain, uid) for uid in (h.a, h.b)] == [15, 11]


def test_runtime_keeps_layered_prefabs_until_next_load(houses, monkeypatch):
    import termin_assets
    from termin.engine import EngineCore, SceneKey, SceneResourcePolicy, SceneRole, world_context
    from termin.project_modules.runtime_scene import copy_initial_scene, install_project_scene_provider

    h = houses
    original = {p: p.read_bytes() for p in (h.base, h.city, h.night)}
    assert h.controller.load_scene_from_file(str(h.night))
    editing = h.controller.editing
    editing.edit_fields({h.address: 50.}, "Unsaved").do()
    engine = EngineCore()
    try:
        assert engine.begin_session()
        provider = install_project_scene_provider(engine, h.base.parent)
        play = copy_initial_scene(engine, editing.scene, h.night.name, provider=provider)
        assert play is not None
        # The catalogue is populated after provider installation in source Player.
        assets = SimpleNamespace(get_prefab_by_uuid=lambda uid: h.asset if uid == h.asset.uuid else None)
        monkeypatch.setattr(termin_assets, "get_resource_manager", lambda: assets)
        assert world_context(play).preload_scene(h.city.name, resources=SceneResourcePolicy.skip())
        engine.tick(0)
        city = engine.scene_manager.get_scene(SceneKey(h.city.name, SceneRole.RUNTIME))
        assert city is not None
        h.scope.extend((play, city, h.plain))
        h.update(11., notify=True, add_child=True)
        for scene, value in ((play, 50.), (city, 20.)):
            assert _intensity(scene, h.a) == value and _intensity(scene, h.b) == 10.
            assert scene.get_entity(h.door) is None
            assert scene.find_entity_by_name("Balcony") is None
            with pytest.raises(ValueError, match="scene projection"):
                h.asset.apply_to_instance(scene.get_entity(h.first))
        assert _intensity(h.plain, h.b) == 11.
        assert h.plain.find_entity_by_name("Balcony") is not None
        h.scope.clear()
        assert engine.end_session()
        assert engine.begin_session()
        install_project_scene_provider(engine, h.base.parent)
        reopened = engine.load_initial_scene(h.night.name)
        assert reopened is not None
        assert _intensity(reopened, h.a) == 40. and _intensity(reopened, h.b) == 11.
        assert reopened.get_entity(h.door) is None
        assert reopened.find_entity_by_name("Balcony") is not None
        assert _intensity(editing.scene, h.a) == 50. and editing.dirty
        assert {p: p.read_bytes() for p in original} == original
    finally:
        engine.shutdown()


def test_local_placement_refresh_and_new_child_survive_reopening(houses):
    h = houses
    c = h.controller
    assert c.load_scene_from_file(str(h.city))
    session = c.editing
    root = h.asset.instantiate(scene=session.scene, parent=session.scene.get_entity(h.other).transform)
    session.wrap(AddEntityCommand(session.scene, root)).do()
    uid = root.uuid
    light = root.get_component(PrefabInstanceState).entity_for_source(h.lamp).uuid
    session.edit_fields({FieldAddress(light, "LightComponent", "intensity"): 17.}, "Lamp").do()
    h.update(11., add_child=True)
    h.asset.apply_to_scenes([session.scene])
    assert c.editing is not session, h.calls[-3:]
    refreshed = c.editing
    assert _intensity(refreshed.scene, light) == 17
    assert refreshed.scene.get_entity(uid).parent.uuid == h.other
    assert light not in refreshed.layer.local["entities"]
    state = refreshed.scene.get_entity(h.first).get_component(PrefabInstanceState)
    balcony = state.entity_for_source("balcony").uuid
    refreshed.edit_fields({FieldAddress(balcony, None, "name"): "South"}, "Rename").do()
    assert c.save_scene_to_file(str(h.city))
    assert c.load_scene_from_file(str(h.city))
    assert c.editing.scene.get_entity(balcony).name == "South"
    assert not c.editing.diagnostics
    h.update(12.)
    assert c.load_scene_from_file(str(h.night))
    assert _intensity(c.editing.scene, light) == 17
    assert _intensity(c.editing.scene, h.b) == 12
    assert c.editing.scene.get_entity(balcony).name == "South"
    assert c.editing.scene.get_entity(uid).parent.uuid == h.other
    c.editing.check_projection()


def test_defer_while_inactive_and_reject_unrecorded_changes(houses):
    h = houses
    c = h.controller
    assert c.load_scene_from_file(str(h.night))
    original = c.editing
    original.edit_fields({h.address: 50.}, "Night").do()
    h.active[0] = None
    h.scope.append(original.scene)
    h.update(11., notify=True)
    assert _intensity(original.scene, h.a) == 50 and _intensity(original.scene, h.b) == 10
    h.active[0] = h.night.name
    original.scene.get_entity(h.other).name = "External"
    assert not c.flush_prefab_reloads()
    assert c.editing is original and original.scene.get_entity(h.other).name == "External"
    original.scene.get_entity(h.other).name = "Window"
    h.base.write_text("changed independently")
    assert c.flush_prefab_reloads()
    assert _intensity(c.editing.scene, h.a) == 50 and _intensity(c.editing.scene, h.b) == 11


def test_direct_state_calls_and_failed_updates_leave_open_document_intact(houses):
    h = houses
    c = h.controller
    assert c.load_scene_from_file(str(h.night))
    session = c.editing
    session.edit_fields({h.address: 50.}, "Night").do()
    state = session.scene.get_entity(h.first).get_component(PrefabInstanceState)
    for apply in (state.reconcile, state.reconcile_properties):
        with pytest.raises(ValueError, match="apply_to_scenes"):
            apply(document_from_data(h.asset.cached_data))
    # Unchanged revision. Keep the scene handles and undo commands.
    h.asset.apply_to_scenes([session.scene])
    assert c.editing is session
    data = document_from_data(h.asset.cached_data).data
    children = data["root"]["children"]
    children[:] = [node for node in children if node["uuid"] != h.lamp]
    broken = PrefabAsset(data=data, uuid=h.asset.uuid)
    broken.apply_to_scenes([session.scene])
    assert any("cannot reconcile prefab" in str(call) for call in h.calls)
    assert c.editing is session and session.dirty and session.scene.is_alive()
    assert _intensity(session.scene, h.a) == 50 and _intensity(session.scene, h.b) == 10
    session.check_projection()
    h.update(12.)
    h.asset.apply_to_scenes([session.scene])
    assert _intensity(c.editing.scene, h.a) == 50 and _intensity(c.editing.scene, h.b) == 12


def test_refresh_when_both_instances_are_hidden(houses, monkeypatch):
    h = houses
    c = h.controller
    assert c.load_scene_from_file(str(h.night))
    s = c.editing
    for root in (h.first, h.second):
        s.suppression_action(root, None, True).do()
    assert not s.scene.root_entities
    selected = []
    tree = SceneHierarchyController(
        s.scene, undo_handler=lambda *args: None, dialog_service=None, on_object_selected=selected.append,
    )
    tree.set_document_provider(c.editing_for)
    tree.rebuild()
    tree.select_id(h.door)
    monkeypatch.setattr(c, "_get_scene_tree_controller", lambda: tree)
    h.scope.append(s.scene)
    h.update(11., notify=True)
    assert c.editing is not s and not c.editing.scene.root_entities
    assert tree.snapshot().selected_id == h.door and selected[-1].session is c.editing
    c.editing.suppression_action(h.second, None, None).do()
    assert _intensity(c.editing.scene, h.b) == 11
    c.editing.check_projection()
    assert c.refresh_base()
    assert tree.snapshot().selected_id == h.door and selected[-1].session is c.editing


def test_missing_parent_preserves_local_instance_until_reload_base(houses, tmp_path):
    h = houses
    c = h.controller
    base, city = read_scene_chain(tmp_path, h.city)
    root = h.asset.instantiate(scene=h.plain)
    light = root.get_component(PrefabInstanceState).entity_for_source(h.lamp).uuid
    patch = SceneOverrides(str(city.path), city.overrides).add_entity(root.serialize_hierarchy(), "future")
    write_scene_document(city.with_overrides(patch.local))
    h.update(11.)
    assert c.load_scene_from_file(str(h.city)), h.calls[-3:]
    assert not c.editing.dirty and c.editing.scene.get_entity(root.uuid) is None
    assert any(issue.address.entity == root.uuid for issue in c.editing.diagnostics)
    base.scene["entities"].append({"uuid": "future", "name": "Future"})
    h.base.write_text(json.dumps(base.data))
    assert c.refresh_base()
    assert not c.editing.diagnostics
    assert _intensity(c.editing.scene, light) == 11
    assert c.editing.scene.get_entity(root.uuid).parent.uuid == "future"
