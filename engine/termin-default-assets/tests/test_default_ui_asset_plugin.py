from pathlib import Path

import pytest

from termin_assets import AssetContext, PreLoadResult
from termin.default_assets.ui.asset_plugin import UIImportPlugin, create_import_plugin, create_runtime_plugin
from termin.default_assets.ui.document_asset import UiDocumentSourceAsset
from termin.gui_native import UiDocumentAsset


@pytest.fixture
def document(tmp_path, plugin_manager):
    UiDocumentAsset.clear_registry_for_tests()
    path = tmp_path / "main.uiscript"
    context = AssetContext(resource_manager=plugin_manager, name="main", uuid="ui-uuid")
    result = PreLoadResult("ui", str(path), uuid=context.uuid, spec_data={"uuid": context.uuid})
    plugin = create_runtime_plugin()
    plugin.register(context, result)
    return path, plugin, context, result


def _source(text: str = "Hello") -> str:
    return f"""uiscript: 2
root:
  type: termin.gui.IconButton
  name: root
  icon: "+"
  tooltip: "{text}"
"""


def test_ui_runtime_plugin_registers_native_document(document, plugin_manager) -> None:
    path, _, context, _ = document
    asset = plugin_manager.get_runtime_asset("ui", context.name)
    assert isinstance(asset, UiDocumentSourceAsset)
    assert asset.uuid == "ui-uuid"
    assert asset.source_path == path
    assert asset.resource.valid
    assert asset.resource.source_identity == str(path)
    assert not asset.is_loaded and not asset.resource.is_loaded
    assert asset.resource.revision == 0
    path.write_text(_source(), encoding="utf-8")
    assert "IconButton" in asset.resource.compiled_json()
    assert asset.is_loaded and asset.resource.is_loaded
    assert asset.resource.revision == 1


def test_ui_reload_is_transactional(document) -> None:
    path, plugin, context, result = document
    path.write_text(_source("before"), encoding="utf-8")
    before = UiDocumentAsset.from_uuid("ui-uuid")
    assert plugin.reload(context, result)
    assert not before.is_loaded
    before_json = before.compiled_json()

    path.write_text("uiscript: 999\n", encoding="utf-8")
    assert plugin.reload(context, result) is False
    preserved = UiDocumentAsset.from_uuid("ui-uuid")
    assert preserved.valid
    assert preserved.revision == 1
    assert preserved.compiled_json() == before_json

    path.write_text(_source("after"), encoding="utf-8")
    assert plugin.reload(context, result) is True
    reloaded = UiDocumentAsset.from_uuid("ui-uuid")
    assert reloaded.revision == 2
    assert reloaded.handle.index == before.handle.index
    assert reloaded.handle.generation == before.handle.generation


def test_ui_import_plugin_creates_native_v2_source(tmp_path: Path) -> None:
    plugin = create_import_plugin()
    assert type(plugin) is UIImportPlugin
    result = plugin.create_asset(str(tmp_path), "HUD")

    path = Path(result.path)
    assert path == tmp_path / "Assets" / "UI" / "HUD.uiscript"
    assert "uiscript: 2" in path.read_text(encoding="utf-8")
    assert result.uuid
    assert path.with_name(path.name + ".meta").exists()


def test_ui_package_exports_only_native_document_adapters() -> None:
    import termin.default_assets.ui as ui_assets

    assert {"UiDocumentSourceAsset", "UIImportPlugin", "UIRuntimePlugin", "create_import_plugin",
            "create_runtime_plugin", "register_ui_import_plugin", "register_ui_runtime_plugin"} == set(ui_assets.__all__)
    assert "UIAsset" not in vars(ui_assets)
    assert "UIHandle" not in vars(ui_assets)
