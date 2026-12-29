import subprocess
import sys
from pathlib import Path

from termin.editor_core.mcp_session import (
    canonical_sdk_root,
    default_editor_mcp_registry_dir,
    new_editor_mcp_session_file,
)
from termin.mcp import session


REPOSITORY_ROOT = Path(__file__).resolve().parents[3]
HELPER = REPOSITORY_ROOT / "scripts" / "termin-editor-mcp"


def test_helper_default_registry_matches_checkout_sdk_root():
    completed = subprocess.run(
        [sys.executable, str(HELPER), "registry-path"],
        check=True,
        capture_output=True,
        text=True,
        encoding="utf-8",
    )

    expected = default_editor_mcp_registry_dir(sdk_root=REPOSITORY_ROOT / "sdk")
    assert Path(completed.stdout.strip()) == expected


def test_editor_compatibility_facade_matches_shared_mcp_helpers(tmp_path: Path):
    sdk_root = tmp_path / "sdk"

    assert canonical_sdk_root(sdk_root) == session.canonical_sdk_root(sdk_root)
    assert default_editor_mcp_registry_dir(sdk_root=sdk_root, temp_dir=tmp_path) == session.sdk_session_registry_dir(
        "editor", sdk_root=sdk_root, temp_dir=tmp_path
    )
    instance = dict(sdk_root=sdk_root, temp_dir=tmp_path, instance_id="external-consumer")
    assert new_editor_mcp_session_file(**instance) == session.new_sdk_session_file("editor", **instance)
