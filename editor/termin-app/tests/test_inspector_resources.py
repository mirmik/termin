import pytest

from termin.default_assets.render.texture_asset import TextureAsset
from termin.editor_core.inspector_resources import InspectorResourceCatalog
from termin_assets import AssetRecord


def test_texture_choices_disambiguate_by_uuid_even_when_the_name_is_stale(resource_manager):
    for uuid in ("uuid-first-1111", "uuid-second-2222"):
        resource_manager.register_texture_asset("shared", TextureAsset(name="shared", uuid=uuid))
    catalog = InspectorResourceCatalog(resource_manager)
    choices = catalog.choices("tc_texture")

    assert [item.label for item in choices.items] == ["(None)", "shared — uuid-fir", "shared — uuid-sec"]
    assert choices.index_for_value(None) == 0
    assert choices.index_for_value({"uuid": "uuid-second-2222", "name": "stale"}) == 2
    assert choices.items[2].value == {"uuid": "uuid-second-2222", "name": "shared"}
    for uuid in (None, "stale"):
        assert choices.index_for_value({"uuid": uuid, "name": "shared"}) == -1
    assert not choices.can_create
    assert catalog.create("tc_texture") is None


def test_inspector_resource_catalog_rejects_unknown_create_kind(resource_manager):
    catalog = InspectorResourceCatalog(resource_manager)
    assert catalog.choices("missing") is None
    with pytest.raises(ValueError, match="unknown"):
        catalog.create("missing")


def test_native_sprite_and_tile_fields_use_bare_uuids(resource_manager):
    catalog = InspectorResourceCatalog(resource_manager)
    for kind in ("sprite_asset", "sprite_animation_clip", "tile_map_asset"):
        uuid = f"{kind}-uuid"
        resource_manager.external_assets.upsert(AssetRecord(kind, "Flame", f"flame.{kind}", uuid))
        choices = catalog.choices(kind)
        assert [item.value for item in choices.items] == ["", uuid]
        assert choices.index_for_value("") == 0
        assert choices.index_for_value(uuid) == 1
        assert not choices.can_create
