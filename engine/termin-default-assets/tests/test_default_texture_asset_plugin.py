from pathlib import Path

import pytest

from termin.default_assets.render.texture_asset import TextureAsset
from termin.default_assets.render.texture_plugin import TextureImportPlugin
from termin.image import SUPPORTED_RGBA8_EXTENSIONS


class _DecodedTextureRecorder(TextureAsset):
    def __init__(self, source_path: Path) -> None:
        super().__init__(source_path=source_path, name=source_path.stem)

    def _prepare_decoded(self, decoded, source_path, destination, expected_revision, settings):
        assert destination._same_record(self.cached_data)
        assert expected_revision == destination.revision == 0
        self.decoded_format = decoded.format
        self.source_hint = source_path
        return super()._prepare_decoded(decoded, source_path, destination, expected_revision, settings)


def test_texture_import_plugin_uses_native_decoder_capabilities() -> None:
    assert TextureImportPlugin.extensions is SUPPORTED_RGBA8_EXTENSIONS


@pytest.mark.parametrize(
    ("extension", "fixture_path", "expected_format"),
    [
        (".png", "termin-thirdparty/libjpeg-turbo/testimages/testorig.png", "png"),
        (".jpg", "termin-thirdparty/libjpeg-turbo/testimages/testorig.jpg", "jpeg"),
        (".jpeg", "termin-thirdparty/libjpeg-turbo/testimages/testorig.jpg", "jpeg"),
        (".webp", "termin-thirdparty/libwebp/examples/test.webp", "webp"),
    ],
)
def test_every_registered_texture_extension_decodes_through_asset_path(
    extension: str,
    fixture_path: str,
    expected_format: str,
) -> None:
    source = Path(__file__).resolve().parents[3] / fixture_path
    recorder = _DecodedTextureRecorder(source.with_suffix(extension))

    texture = recorder._parse_content(source.read_bytes())

    assert extension in TextureImportPlugin.extensions
    assert recorder.decoded_format == expected_format
    assert recorder.source_hint.endswith(extension)
    assert texture is not None and texture.data_size > 0
