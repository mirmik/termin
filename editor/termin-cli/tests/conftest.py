import os
from pathlib import Path
import shutil
import venv

import pytest


@pytest.fixture
def tracking_project(tmp_path: Path) -> Path:
    source = Path(__file__).resolve().parents[3] / "test-projects" / "kinematic-point-tracking"
    project = tmp_path / "source project"
    shutil.copytree(
        source, project, ignore=shutil.ignore_patterns(".venv", ".termin", "__pycache__", "stdlib"),
    )
    # These commands load real project modules, but the SDK supplies all dependencies.
    venv.create(project / ".venv", with_pip=False, symlinks=os.name != "nt")
    return project
