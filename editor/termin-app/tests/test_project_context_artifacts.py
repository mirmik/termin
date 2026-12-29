from termin.artifacts import current_artifact_store, set_artifact_store
from termin.editor_core.project_context import current_project_path, set_current_project_path


def test_project_context_owns_artifact_store_instance(tmp_path):
    previous_path, previous_store = current_project_path(), current_artifact_store()
    try:
        set_current_project_path(tmp_path)
        assert current_artifact_store().project_root == current_project_path() == tmp_path.resolve()
        set_current_project_path(None)
        assert current_artifact_store() is None
        assert current_project_path() is None
    finally:
        set_current_project_path(previous_path)
        set_artifact_store(previous_store)
