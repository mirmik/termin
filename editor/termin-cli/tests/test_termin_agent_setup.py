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


def test_doctor_finds_handbook_and_capture_guides_from_installed_plugin(project, tmp_path):
    # A cached launcher lives outside the engine. Resolve docs in the selected checkout.
    launcher = tmp_path / "plugin" / "scripts" / LAUNCHER.name
    launcher.parent.mkdir(parents=True)
    launcher.write_bytes(LAUNCHER.read_bytes())
    result = subprocess.run(
        [PYTHON, launcher, "doctor", "--engine-root", ROOT],
        cwd=project, text=True, capture_output=True, check=True,
    )
    paths = json.loads(result.stdout)
    assert Path(paths["project_file"]) == project / "Demo.terminproj"
    assert Path(paths["docs_index"]) == ROOT / "docs.md"
    assert paths["docs_search_command"] == ["task", "--dir", str(ROOT), "docs:search", "--"]
    for key in ("docs_index", "player_guide", "capture_guide", "capture_example"):
        path = Path(paths[key])
        assert path.is_relative_to(ROOT) and path.is_file()
    assert Path(paths["capture_example"]) == ROOT / "docs" / "diagnostics" / "player_series.py"


@pytest.mark.full(reason="generate and inspect the complete agent example with the installed SDK")
def test_agent_example_from_unrelated_project_produces_stable_linked_spans(project, monkeypatch):
    monkeypatch.delenv("TERMIN_AGENT_ENGINE", raising=False)

    def launch(*args):
        return subprocess.run(
            [PYTHON, LAUNCHER, *args], cwd=project, text=True, capture_output=True, timeout=60,
        )

    doctor = launch("doctor")
    assert doctor.returncode == 0, doctor.stderr
    paths = json.loads(doctor.stdout)
    assert Path(paths["engine_root"]) == ROOT
    for key in ("scene_guide", "scene_example", "lighting_guide", "lighting_example", "indirect_example",
                "room_example", "lightmap_guide", "editor_guide"):
        assert Path(paths[key]).is_file()

    def inspect(path, *args):
        result = subprocess.run(
            [paths["termin"], "inspect", path, *args], cwd=project,
            text=True, capture_output=True, timeout=30, check=True,
        )
        return json.loads(result.stdout)

    trial = project / "trial output"
    result = launch("example", trial, "--no-preview")
    assert result.returncode == 0, result.stderr
    assert json.loads(result.stdout.splitlines()[-1])["ok"]
    scene = trial / "Bridge.scene"
    source = inspect(trial / "Span.prefab", "--search", "Deck")
    assert source["entities"][0]["path"] == "Span/Deck"
    graph = inspect(scene, "--details")
    nodes = {e["path"]: e for e in graph["entities"]}
    assert graph["render_targets"][0]["camera_uuid"] == nodes["Camera"]["uuid"]
    assert graph["viewports"][0]["render_target"]["name"] == graph["render_targets"][0]["name"]
    for name in ("West", "Centre", "East"):
        state, = nodes[name]["components"]
        assert state["data"]["prefab_asset_uuid"] == source["uuid"]
        assert "ColliderComponent" in {c["type"] for c in nodes[name + "/Deck"]["components"]}
    assert "Span" not in nodes

    original = scene.read_bytes()
    assert launch("example", trial, "--no-preview").returncode != 0
    assert scene.read_bytes() == original
    other = project / "another"
    assert launch("example", other, "--no-preview").returncode == 0
    assert inspect(other / "Bridge.scene", "--details")["entities"] == graph["entities"]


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
