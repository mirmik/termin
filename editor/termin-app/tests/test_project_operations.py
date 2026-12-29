from unittest.mock import Mock

import pytest

from termin.editor_core.dialog_service import DialogService
from termin.editor_core.project_operations import ProjectOperations
from termin.materials import parse_shader_text


def _submit(operation, path, name, *, error=None):
    dialog, refresh = Mock(spec=DialogService), Mock(name="refresh")
    dialog.show_input.side_effect = lambda title, message, default, on_result: on_result(name)
    operation(ProjectOperations(dialog), path, refresh)
    if error is None:
        dialog.show_error.assert_not_called()
        refresh.assert_called_once_with()
    else:
        refresh.assert_not_called()
        dialog.show_error.assert_called_once()
        assert error in dialog.show_error.call_args.args[1]


def _files(directory):
    return {path.name: path.read_bytes() for path in directory.iterdir()}


def test_rename_moves_asset_and_companion_meta_together(tmp_path):
    asset = tmp_path / "source.png"
    asset.write_bytes(b"image")
    meta = b'{"uuid":"texture-uuid"}'
    (tmp_path / "source.png.meta").write_bytes(meta)
    _submit(ProjectOperations.rename_item, asset, "new.png")
    assert _files(tmp_path) == {"new.png": b"image", "new.png.meta": meta}


@pytest.mark.parametrize("with_meta", [True, False])
def test_rename_preserves_all_files_when_target_meta_exists(tmp_path, with_meta):
    asset = tmp_path / "source.png"
    asset.write_bytes(b"image")
    if with_meta:
        (tmp_path / "source.png.meta").write_bytes(b"source-meta")
    (tmp_path / "new.png.meta").write_bytes(b"unrelated-meta")
    before = _files(tmp_path)
    _submit(ProjectOperations.rename_item, asset, "new.png", error="new.png.meta")
    assert _files(tmp_path) == before


def test_create_file_starts_empty_and_never_truncates_existing_content(tmp_path):
    _submit(ProjectOperations.create_file, tmp_path, "notes.txt")
    assert _files(tmp_path) == {"notes.txt": b""}
    (tmp_path / "notes.txt").write_bytes(b"keep")
    _submit(ProjectOperations.create_file, tmp_path, "notes.txt", error="already exists")
    assert _files(tmp_path) == {"notes.txt": b"keep"}


@pytest.mark.parametrize("create", [
    ProjectOperations.create_file, ProjectOperations.create_directory,
    ProjectOperations.create_shader, ProjectOperations.create_prefab,
])
def test_creation_accepts_only_a_name_in_the_selected_directory(tmp_path, create):
    nested = tmp_path / "nested"
    nested.mkdir()
    _submit(create, tmp_path, "nested/other", error="path separators")
    assert list(tmp_path.rglob("*")) == [nested]


def test_new_shader_is_a_parseable_slang_program(tmp_path):
    _submit(ProjectOperations.create_shader, tmp_path, "Surface")
    source = (tmp_path / "Surface.shader").read_text(encoding="utf-8")
    parsed = parse_shader_text(source)
    assert parsed.language == "slang" and "#version" not in source
    assert parsed.program == "NewShader"
    assert all(parsed.phases[0].stages[stage].source for stage in ("vertex", "fragment"))
