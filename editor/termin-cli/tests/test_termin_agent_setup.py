import codecs
import json
import os
from pathlib import Path
import subprocess
import tomllib

import pytest


ROOT = Path(__file__).resolve().parents[3]
PYTHON = ROOT / "sdk" / "bin" / ("termin_python.exe" if os.name == "nt" else "termin_python")
LAUNCHER = ROOT / "plugins" / "termin" / "scripts" / "termin_agent.py"
CODEX = Path(".codex/config.toml")
QWEN = Path(".qwen/settings.json")
SERVER = "termin_agent_editor"


@pytest.fixture
def project(tmp_path):
    (tmp_path / "Demo.terminproj").write_text("{}", encoding="utf-8")
    return tmp_path


def setup_mcp(project):
    return subprocess.run(
        [str(PYTHON), str(LAUNCHER), "setup-mcp", "--engine-root", str(ROOT)],
        cwd=project, text=True, capture_output=True,
    )


def write_config(path, content):
    path.parent.mkdir(exist_ok=True)
    path.write_bytes(content)


def test_setup_creates_matching_server_configs(project):
    result = setup_mcp(project)
    assert result.returncode == 0, result.stderr
    expected_args = [str(ROOT / "scripts" / "termin-editor-mcp"), "--project", str(project), "--strict-project", "serve"]
    codex = tomllib.loads((project / CODEX).read_text(encoding="utf-8"))["mcp_servers"][SERVER]
    qwen = json.loads((project / QWEN).read_bytes())["mcpServers"][SERVER]
    assert codex["command"] == qwen["command"] == str(PYTHON)
    assert codex["args"] == qwen["args"] == expected_args


@pytest.mark.parametrize("existing_servers", [False, True])
def test_setup_preserves_commented_qwen_settings_and_is_idempotent(project, existing_servers):
    codex, qwen = project / CODEX, project / QWEN
    original_toml = b'# Keep this table\n[mcp_servers.other]\ncommand = "other"\n'
    write_config(codex, original_toml)

    url = 'https://example.test/a/*literal*/?q="quoted"'
    comment = '/* "mcpServers": { } */'
    nested = '{"mcpServers": [{"nested": true}]}'
    lines = ["{", f'  "ui": {nested},', f'  "url" : {json.dumps(url)}']
    if existing_servers:
        lines[-1] += ","
        lines.append('  "mcpServers": {"other": { "command": "other" }}')
    lines.extend(["  // keep this line", f"  {comment}", "}", ""])
    original = "\r\n".join(lines)
    write_config(qwen, codecs.BOM_UTF8 + original.encode("utf-8"))

    result = setup_mcp(project)
    assert result.returncode == 0, result.stderr
    codex_bytes, qwen_bytes = codex.read_bytes(), qwen.read_bytes()
    assert codex_bytes.startswith(original_toml)
    assert qwen_bytes.startswith(codecs.BOM_UTF8)
    text = qwen_bytes.decode("utf-8-sig")
    assert "\n" not in text.replace("\r\n", "")
    for preserved in ("// keep this line", comment, nested, f'"url" : {json.dumps(url)}'):
        assert preserved in text
    # Remove just the two known fixture comments. Comment-like text inside
    # the URL is part of the JSON value.
    settings = json.loads(text.replace("// keep this line", "").replace(comment, ""))
    servers = settings.pop("mcpServers")
    assert settings == {"ui": json.loads(nested), "url": url}
    server = servers.pop(SERVER)
    codex_server = tomllib.loads(codex_bytes.decode("utf-8"))["mcp_servers"][SERVER]
    assert (server["command"], server["args"]) == (codex_server["command"], codex_server["args"])
    assert servers == ({"other": {"command": "other"}} if existing_servers else {})

    repeated = setup_mcp(project)
    assert repeated.returncode == 0, repeated.stderr
    assert (codex.read_bytes(), qwen.read_bytes()) == (codex_bytes, qwen_bytes)


@pytest.mark.parametrize(("invalid", "content", "sibling"), [
    (QWEN, b'{"mcpServers": ["existing"]}', None),
    (QWEN, b'{"mcpServers": {"termin_agent_editor": "existing"}}', b"# existing Codex settings\n"),
    (QWEN, b'{"mcpServers": {"termin_agent_editor": {"command": "different"}}}', None),
    (QWEN, b'{"broken":', b"# existing Codex settings\n"),
    (CODEX, b'mcp_servers = "existing"\n', None),
    (CODEX, b'[mcp_servers]\ntermin_agent_editor = "existing"\n', b'{"other": true}'),
    (CODEX, b'[mcp_servers.termin_agent_editor]\ncommand = "different"\n', None),
])
def test_setup_rejects_bad_config_before_writing_either_file(project, invalid, content, sibling):
    bad = project / invalid
    other = project / (CODEX if invalid == QWEN else QWEN)
    write_config(bad, content)
    if sibling is not None:
        write_config(other, sibling)
    result = setup_mcp(project)
    assert result.returncode != 0
    assert bad.name in result.stderr
    assert "Traceback" not in result.stderr
    assert bad.read_bytes() == content
    if sibling is None:
        assert not other.exists()
    else:
        assert other.read_bytes() == sibling
