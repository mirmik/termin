from concurrent.futures import ThreadPoolExecutor
from threading import Event, get_ident
from unittest.mock import Mock

from termin.editor_core.python_executor import EditorPythonExecutor
from termin.scene import PythonComponent


def test_queued_script_uses_current_selection_and_keeps_console_variables():
    selected = "first"
    executor = EditorPythonExecutor(lambda: {"selected_entity": selected})
    assert executor.execute_repl_line("previous = selected_entity").ok
    queued = Event()
    executor.set_wakeup(queued.set)
    with ThreadPoolExecutor(max_workers=1) as pool:
        request = pool.submit(
            executor.execute_script_from_any_thread,
            "import threading\nprint(previous, selected_entity, threading.get_ident())",
            timeout=10,
        )
        assert queued.wait(timeout=5)
        selected = "second"
        assert executor.process_pending() == 1
        result = request.result(timeout=5)
    assert result.ok, result.output
    assert result.output == f"first second {get_ident()}\n"


def test_scene_control_types_work_with_the_selected_transform(scene):
    entity = scene.create_entity("selected")
    executor = EditorPythonExecutor(lambda: {"selected_entity": entity})
    result = executor.execute_script("""
transform = selected_entity.transform
assert isinstance(transform, GeneralTransform3)
assert isinstance(transform.local_pose(), GeneralPose3)
pose = Pose3(Quat.identity(), Vec3(1, 2, 3))
transform.set_local_position(pose.lin)
""")
    assert result.ok, result.output
    assert list(entity.transform.local_pose().lin) == [1, 2, 3]


def test_refresh_helpers_follow_the_current_editor_and_explicit_callback():
    first, second = Mock(), Mock()
    context = {"editor": first}
    executor = EditorPythonExecutor(lambda: context)
    assert executor.execute_script("refresh_editor()").ok
    context["editor"] = second
    assert executor.execute_script("request_render_update()").ok
    first.request_viewport_update.assert_called_once_with()
    second.request_viewport_update.assert_called_once_with()

    update = Mock()
    context["request_render_update"] = update
    assert executor.execute_script("refresh_editor()").ok
    update.assert_called_once_with()
    context.pop("request_render_update")
    context["editor"] = None
    result = executor.execute_script("request_render_update()")
    assert not result.ok
    assert result.error == "RuntimeError: request_render_update requires an editor context"


def test_scripts_can_inspect_components_without_python_bindings(scene):
    entity = scene.create_entity("mixed")
    entity.add_component_by_name("UnknownComponent").enabled = False
    entity.add_component(PythonComponent()).enabled = True
    executor = EditorPythonExecutor(lambda: {"scene": scene})
    result = executor.execute_script("""
entity, = scene.get_all_entities()
for part in entity.tc_components:
    print(part.type_name, part.require_field("enabled"), part.to_python() is not None)
""")
    assert result.ok, result.output
    assert result.output.splitlines() == ["UnknownComponent False False", "PythonComponent True True"]

    wrappers = executor.execute_script("entity.components")
    assert not wrappers.ok and "UnknownComponent" in wrappers.error and "has no Python bindings" in wrappers.error
    missing = executor.execute_script("entity.tc_components[0].require_field('missing')")
    assert not missing.ok and "missing" in missing.error


def test_system_exit_is_reported_without_stopping_the_editor():
    executor = EditorPythonExecutor(dict)
    result = executor.execute_script("raise SystemExit('stop editor')")
    assert not result.ok
    assert result.error == "SystemExit: stop editor"
    assert result.error in result.output
    assert executor.execute_script("print('still running')").output == "still running\n"
