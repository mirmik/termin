"""The inspector addresses component rows of the complete derived document."""

import pytest

from termin.bootstrap import bootstrap_player, shutdown_player
from termin.editor_core.entity_inspector_model import EntityInspectorController
from termin.editor_core.scene_document_view import DocumentEntity
from termin.editor_core.scene_editing_session import SceneEditingSession
from termin.editor_core.undo_stack import UndoStack
from termin.scene import TcScene
from termin.scene.scene_document import SceneDocument, new_derived_document


@pytest.fixture(scope="module", autouse=True)
def player():
    bootstrap_player()
    yield
    shutdown_player()


@pytest.fixture
def lamp(tmp_path):
    data = {"uuid": "city", "entities": [{"uuid": "lamp", "name": "Lamp", "components": [
        {"type": "MeshComponent", "source_id": "mesh", "data": {}},
        {"type": "LightComponent", "source_id": "light", "data": {"intensity": 2}},
    ]}]}
    base = SceneDocument(tmp_path / "City.scene", {"scene": data}, data)
    derived = new_derived_document(tmp_path, "Night.scene", base)
    session = SceneEditingSession((base, derived))
    scene = TcScene.create("night", derived.uuid)
    stack = UndoStack()
    try:
        scene.load_from_data(session.project())
        session.attach(scene)
        inspector = EntityInspectorController(undo_handler=lambda cmd, merge: stack.push(session.wrap(cmd), merge))
        inspector.set_scene(scene)
        inspector.set_document_provider(lambda scene: session)
        inspector.set_target(scene.get_entity("lamp"))
        yield session, stack, inspector
        session.check_projection()
    finally:
        scene.destroy()


def test_remove_inherited_and_local_components_in_visible_and_hidden_rows(lamp):
    session, stack, inspector = lamp
    inspector.select_component(1)
    snapshot = inspector.remove_selected_component()
    assert snapshot.components[1].suppression.own
    assert not snapshot.components[1].local_addition
    assert session.layer.local == {"entities": {"lamp": {"components": {
        "LightComponent": {"source_id": "light", "suppressed": True},
    }}}}
    inspector.suppress_selected_component(None)
    assert not session.dirty

    snapshot = inspector.add_component("MeshRenderer")
    assert snapshot.components[2].local_addition
    added = session.layer.local
    assert inspector.remove_selected_component().selected_component == -1
    assert not session.dirty
    stack.undo()
    assert session.layer.local == added

    stack.push(session.suppression_action("lamp", None, True))
    inspector.set_target(DocumentEntity(session, "lamp"))
    inspector.select_component(2)
    inspector.suppress_selected_component(True)
    hidden = session.layer.local
    assert len(inspector.remove_selected_component().components) == 2
    assert session.layer.local == {"entities": {"lamp": {"suppressed": True}}}
    stack.undo()
    assert session.layer.local == hidden
    assert inspector.refresh().components[2].suppression.own
    stack.redo()
    assert len(inspector.refresh().components) == 2


def test_component_order_counts_hidden_rows_and_keeps_selection_through_history(lamp):
    session, stack, inspector = lamp
    inspector.select_component(1)
    inspector.suppress_selected_component(True)
    selected_id = inspector.add_component("MeshRenderer").components[2].stable_id

    def check(index):
        snapshot = inspector.refresh()
        assert snapshot.selected_component == index
        assert snapshot.components[index].stable_id == selected_id
        assert inspector.fields.targets[0].source_type == "MeshRenderer"
        expected = ["MeshComponent", "LightComponent"]
        expected.insert(index, "MeshRenderer")
        assert [row.type_name for row in snapshot.components] == expected
        expected.remove("LightComponent")
        assert [ref.source_type for ref in snapshot.entity.tc_components] == expected
        session.check_projection()

    inspector.move_selected_component(-1)
    check(1)
    inspector.move_selected_component(-1)
    check(0)
    stack.undo()
    check(1)
    stack.undo()
    check(2)
    stack.redo()
    check(1)
    inspector.move_selected_component(1)
    check(2)


def test_reorder_suppressed_component_then_restore_it_at_its_new_position(lamp):
    session, stack, inspector = lamp
    inspector.select_component(1)
    inspector.suppress_selected_component(True)
    previous = session.scene.serialize()
    snapshot = inspector.move_selected_component(-1)
    assert snapshot.selected_component == 0 and snapshot.components[0].suppression.own
    assert session.scene.serialize() == previous
    snapshot = inspector.suppress_selected_component(None)
    assert [ref.source_id for ref in snapshot.entity.tc_components] == ["light", "mesh"]
    stack.undo()
    stack.undo()
    assert inspector.refresh().selected_component == 1
    assert session.scene.serialize() == previous


def test_native_component_menu_offers_remove_for_additions_and_orders_document_rows(lamp):
    from termin.editor_native.entity_inspector import build_native_entity_inspector
    from termin.editor_native.ui_host import resolve_native_ui_font
    from termin.gui_native import (
        DrawListRenderer, KeyCode, KeyEvent, KeyEventType, PresentationMetrics, Rect, Size,
        tc_ui_document_create, tc_ui_document_destroy,
    )

    session, _stack, inspector = lamp
    inspector.add_component("MeshRenderer")
    document = tc_ui_document_create()
    renderer = DrawListRenderer()
    try:
        document.presentation_metrics = PresentationMetrics.identity(Size(420, 640))
        assert renderer.set_default_font_path(str(resolve_native_ui_font()), 15)
        renderer.bind_text_measurer(document)
        panel = build_native_entity_inspector(
            document, inspector, request_render=lambda: None, viewport=lambda: Rect(0, 0, 420, 640),
        )
        assert document.add_root(panel.root.handle)
        document.layout_roots(Rect(0, 0, 420, 640))

        def commands(index, activate=None):
            panel.show_component_context_menu(index, 20, 20)
            model = panel.component_context_model
            menu = panel.component_context_menu
            items = {cmd.data.stable_id: cmd.data.enabled for cmd in model.commands}
            if activate is None:
                menu.dismiss()
                return items
            key = KeyEvent()
            key.type = KeyEventType.Down
            key.key = KeyCode.Down
            for _ in range(model.command_count):
                assert document.dispatch_key_event(key)
                if model.command_at(menu.current_index).data.stable_id == activate:
                    break
            else:
                pytest.fail(f"Cannot select {activate}")
            key.key = KeyCode.Enter
            assert document.dispatch_key_event(key)
            assert not menu.open
            return items

        mesh = commands(0)
        assert mesh["suppress"] and "remove-component" not in mesh
        assert not mesh["move-component-up"] and mesh["move-component-down"]
        renderer_actions = commands(2, "move-component-up")
        assert renderer_actions["remove-component"] and renderer_actions["suppress"]
        assert renderer_actions["move-component-up"] and not renderer_actions["move-component-down"]
        assert inspector.snapshot.selected_component == 1
        commands(1, "suppress")
        hidden_actions = commands(1, "remove-component")
        assert hidden_actions["restore"] and hidden_actions["reset-suppression"]
        assert hidden_actions["remove-component"]
        assert not session.dirty and inspector.snapshot.selected_component == -1
    finally:
        inspector.set_snapshot_changed_handler(None)
        inspector.set_overrides_changed_handler(None)
        renderer.release_gpu()
        tc_ui_document_destroy(document)
