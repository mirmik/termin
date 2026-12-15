import shutil
import subprocess
from types import SimpleNamespace

import pytest


@pytest.fixture
def fake_shader_compiler(tmp_path, monkeypatch):
    """Exercise the CLI once per target and stage, then reuse the same fake in process."""
    import fake_termin_shaderc
    from termin.project_build.runtime_package import shaders

    compiler = tmp_path / "fake_termin_shaderc.py"
    shutil.copyfile(fake_termin_shaderc.__file__, compiler)
    compiler.chmod(0o755)
    prefix = [*shaders.executable_command(compiler), str(compiler), "compile"]
    exercised = set()

    def run(cmd, **kwargs):
        if cmd[:len(prefix)] != prefix:
            return subprocess.run(cmd, **kwargs)
        key = cmd[cmd.index("--target") + 1], cmd[cmd.index("--stage") + 1]
        if key not in exercised:
            exercised.add(key)
            return subprocess.run(cmd, **kwargs)
        fake_termin_shaderc.compile_stage(cmd)
        return subprocess.CompletedProcess(cmd, 0, stdout="", stderr="")

    # Limit interception to the exporter. Never patch the process-wide subprocess module.
    monkeypatch.setattr(shaders, "subprocess", SimpleNamespace(run=run))
    return compiler
