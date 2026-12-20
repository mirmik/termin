"""TextureAsset - Asset for texture data."""

from __future__ import annotations

from collections.abc import Callable
from pathlib import Path
from threading import RLock
from typing import TYPE_CHECKING

from termin.base import log
from termin.graphics import TcTexture, TextureAddress, TextureEncoding, TextureFilter, tc_texture_is_loaded

from termin.default_assets.render import resource_loading
from termin.default_assets.render.catalog_asset import CatalogRenderAsset
from termin.default_assets.render.texture_spec import TextureSpec, validate_texture_encoding

if TYPE_CHECKING:
    import numpy as np


class TextureAsset(CatalogRenderAsset[TcTexture]):
    """
    Asset for texture image data.

    IMPORTANT: Create through ResourceManager, not directly.
    This ensures proper registration and avoids duplicates.

    Stores TcTexture (handle to tc_texture in C registry). Renderer/device-specific
    upload and cache invalidation are handled outside the asset layer.
    """

    _uses_binary = True  # PNG/JPG binary format

    def __init__(
        self,
        texture_data: TcTexture | None = None,
        name: str = "texture",
        source_path: Path | str | None = None,
        uuid: str | None = None,
        encoding: str | None = None,
    ):
        if texture_data is not None:
            if not texture_data.is_valid or texture_data.is_pinned:
                raise ValueError("A texture asset must own a live record")
            if uuid is None:
                uuid = texture_data.uuid
        super().__init__(data=texture_data, name=name, source_path=source_path, uuid=uuid)
        if texture_data is not None:
            self._loaded = tc_texture_is_loaded(texture_data)
        self._publication_lock = RLock()
        if encoding is None and texture_data is not None and texture_data.is_valid:
            encoding = (
                "srgb"
                if texture_data.encoding == TextureEncoding.SRGB
                else "linear"
            )
        self._spec = TextureSpec(encoding=encoding or "srgb")

    def declare_runtime_texture(self) -> TcTexture:
        """Retain the same generation through lazy loading and reimport."""
        from termin.graphics import tc_texture_declare

        with self._publication_lock:
            if self._unpublished:
                raise RuntimeError(f"Cannot redeclare an unpublished texture asset '{self.uuid}'")
            if self._data is None:
                texture = tc_texture_declare(self.uuid, self.name)
                if not texture.is_valid:
                    raise RuntimeError(f"Cannot declare texture '{self.uuid}'")
                self._data = texture
                self._loaded = tc_texture_is_loaded(texture)
            if not self._data.is_valid or self._data.is_pinned or self._data.uuid != self.uuid:
                raise ValueError(f"Invalid record for texture asset '{self.uuid}'")
            return self._data

    def unpublish(self) -> None:
        """Release catalog ownership. Other owners may still use this generation."""
        with self._publication_lock:
            self._unpublished = True
            texture = self._data
            if texture is not None and texture.is_valid and not texture.is_builtin and not texture._unpublish():
                log.warn(f"[TextureAsset] Already unpublished texture '{self.uuid}'")
            self.unload()

    @property
    def texture_data(self) -> TcTexture | None:
        """Texture data (lazy-loaded)."""
        return self.data

    @texture_data.setter
    def texture_data(self, value: TcTexture | None) -> None:
        """Set texture data and bump version."""
        with self._publication_lock:
            if self._unpublished:
                raise RuntimeError(f"Cannot update an unpublished texture asset '{self.uuid}'")
            if value is not None and (not value.is_valid or value.is_pinned or value.uuid != self.uuid):
                raise ValueError(f"Invalid record for texture asset '{self.uuid}'")
            if value is not None and self._data is not None and not value._same_record(self._data):
                raise ValueError(f"Cannot replace the record of texture asset '{self.uuid}'")
            self.set_runtime_data(value, loaded=value is not None and tc_texture_is_loaded(value))

    @property
    def width(self) -> int:
        """Texture width in pixels."""
        data = self.data
        return data.width if data and data.is_valid else 0

    @property
    def height(self) -> int:
        """Texture height in pixels."""
        data = self.data
        return data.height if data and data.is_valid else 0

    @property
    def channels(self) -> int:
        """Number of color channels."""
        data = self.data
        return data.channels if data and data.is_valid else 0

    @property
    def flip_x(self) -> bool:
        """Texture horizontal flip import flag."""
        return self._spec.flip_x

    @property
    def flip_y(self) -> bool:
        """Texture vertical flip import flag."""
        return self._spec.flip_y

    @property
    def transpose(self) -> bool:
        """Texture transpose import flag."""
        return self._spec.transpose

    @property
    def filter(self) -> str:
        return self._spec.filter

    @property
    def mipmaps(self) -> bool:
        return self._spec.mipmaps

    @property
    def wrap(self) -> str:
        return self._spec.wrap

    @property
    def encoding(self) -> str:
        return self._spec.encoding

    @property
    def alpha_mode(self) -> str:
        return self._spec.alpha_mode

    # --- Spec parsing ---

    def parse_spec(self, spec_data: dict | None) -> None:
        settings = TextureSpec.from_mapping({} if spec_data is None else spec_data)
        with self._publication_lock:
            if spec_data is not None and spec_data.get("uuid") is not None:
                self._accept_spec_uuid(spec_data["uuid"])
                self._has_uuid_in_spec = True
            self._spec = settings

    def _accept_spec_uuid(self, uuid: str) -> None:
        if self._data is not None and self.uuid != uuid:
            raise ValueError(f"Cannot change texture UUID '{self.uuid}' once declared")
        self._adopt_uuid(uuid)

    def reload_with_spec(self, spec_data: dict | None) -> bool:
        """Publish the new settings only if this particular import wins."""
        data = {} if spec_data is None else spec_data
        candidate = TextureSpec.from_mapping(data)
        if data.get("uuid", self.uuid) != self.uuid:
            raise ValueError(f"Cannot change texture UUID '{self.uuid}' during reload")
        if candidate == self._spec and ("uuid" not in data or self._has_uuid_in_spec):
            return self.reload()
        # An explicit settings edit cannot join a load with different options.
        # Keep its revision and settings checks independent of ordinary reloads.
        if not self._load_from_file(candidate, has_uuid="uuid" in data):
            return False
        self._bump_version()
        return True

    def _build_spec_data(self) -> dict:
        """Build spec data with texture settings."""
        spec = super()._build_spec_data()
        settings = self._spec
        # Only save non-default values
        if settings.flip_x:
            spec["flip_x"] = True
        if not settings.flip_y:  # Default is True
            spec["flip_y"] = False
        if settings.transpose:
            spec["transpose"] = True
        spec["filter"] = settings.filter
        spec["mipmaps"] = settings.mipmaps
        spec["wrap"] = settings.wrap
        spec["encoding"] = settings.encoding
        spec["alpha_mode"] = settings.alpha_mode
        return spec

    # --- Content parsing ---

    def _prepare_decoded(
        self, decoded, source_path: str, destination: TcTexture, expected_revision: int, settings: TextureSpec,
    ):
        native_filter = TextureFilter.NEAREST if settings.filter == "nearest" else TextureFilter.LINEAR
        address = TextureAddress.CLAMP_TO_EDGE if settings.wrap == "clamp" else TextureAddress.REPEAT
        data = decoded.to_numpy(copy=False)
        return destination.prepare(
            expected_revision, data,
            width=decoded.width,
            height=decoded.height,
            channels=decoded.channels,
            flip_x=settings.flip_x,
            flip_y=settings.flip_y,
            transpose=settings.transpose,
            name=self._name,
            source_path=source_path,
            encoding=TextureEncoding.SRGB if settings.encoding == "srgb" else TextureEncoding.LINEAR,
            mipmap=settings.mipmaps,
            filters=(native_filter,) * 3,
            wraps=(address,) * 3,
        )

    def _load_from_file(self, settings: TextureSpec | None = None, *, has_uuid: bool = False) -> bool:
        """Select the destination before file I/O, including the first lazy load."""
        if self._source_path is None or self._unpublished:
            return False
        return self._load_image(None, settings, has_uuid)

    def load_from_content(self, content: bytes | None, spec_data: dict | None = None) -> bool:
        """Do not install import settings until the new bytes are ready."""
        if content is None or self._unpublished:
            return False
        settings = TextureSpec.from_mapping(spec_data) if spec_data is not None else None
        uuid = spec_data.get("uuid") if spec_data is not None else None
        if uuid is not None:
            with self._publication_lock:
                self._accept_spec_uuid(uuid)
        return self._load_image(content, settings, uuid is not None)

    def _load_image(self, content: bytes | None, settings: TextureSpec | None, has_uuid: bool) -> bool:
        try:
            publish = self._prepare_image(content, settings, accept=True, has_uuid=has_uuid)
            return publish() is not None
        except Exception:
            log.error(f"[TextureAsset] Failed to load {self._source_path or self.name}", exc_info=True)
            return False

    def _parse_content(self, content: bytes) -> TcTexture | None:
        return self._prepare_image(content, None)()

    def prepare_load(self, context, manager) -> Callable[[], bool]:
        """Decode privately. The coordinator decides whether publication may start."""
        if self._parent_asset is not None:
            parent = self._parent_asset
            destination = self._data
            draft = parent.prepare_child_texture(self._parent_key, self, context)

            def publish_child() -> bool:
                with self._publication_lock:
                    if self._parent_asset is not parent or self._data is not destination or not draft.commit():
                        raise RuntimeError(f"Rejected stale embedded texture '{self.uuid}'")
                    return self._accept_loaded_data(destination)

            return publish_child
        publish = self._prepare_image(None, None, accept=True, expected_revision=context.expected_version)
        return lambda: publish() is not None

    def _prepare_image(
        self, content: bytes | None, settings: TextureSpec | None, *, accept: bool = False, has_uuid: bool = False,
        expected_revision: int | None = None,
    ) -> Callable[[], TcTexture | None]:
        from termin.image import decode_rgba8, decode_rgba8_file

        with self._publication_lock:
            # A provider may only prepare the record matched by the request.
            # Standalone imports can allocate their destination on first use.
            destination = self.declare_runtime_texture() if expected_revision is None else self._data
            if destination is None:
                raise RuntimeError(f"No declaration for texture '{self.uuid}'")
            expected = destination.revision if expected_revision is None else expected_revision
            path = self._source_path
            previous = self._spec
        if content is None and path is None:
            raise ValueError(f"No source file for texture '{self.uuid}'")
        source = str(path) if path else ""
        decoded = decode_rgba8_file(path) if content is None else decode_rgba8(content, source or self._name)

        selected = settings or previous
        draft = self._prepare_decoded(decoded, source, destination, expected, selected)

        def publish() -> TcTexture | None:
            with self._publication_lock:
                if self._spec is not previous or self._source_path != path:
                    raise RuntimeError(f"Texture import settings changed during decode for '{self.uuid}'")
                if self._data is not destination or not draft.commit():
                    raise RuntimeError(f"Rejected stale or invalid publication for texture '{self.uuid}'")
                self._spec = selected
                if accept:
                    self._has_uuid_in_spec |= has_uuid
                    if not self._accept_loaded_data(destination):
                        return None
                return destination

        return publish

    # --- Factory methods ---

    @classmethod
    def from_file(
        cls,
        path: str | Path,
        name: str | None = None,
        uuid: str | None = None,
    ) -> "TextureAsset":
        """Create TextureAsset from image file."""
        path = Path(path)
        texture_name = name or path.stem
        asset = cls(
            texture_data=None,
            name=texture_name,
            source_path=path,
            uuid=uuid,
        )
        publish = asset._prepare_image(None, TextureSpec.for_texture_file(path))
        asset.texture_data = publish()
        return asset

    @classmethod
    def from_data(
        cls,
        data: "np.ndarray",
        *,
        encoding: str,
        name: str = "texture",
        flip_x: bool = False,
        flip_y: bool = True,
        transpose: bool = False,
        uuid: str = "",
        content_uuid: bool = False,
    ) -> "TextureAsset":
        """Create an independent texture, or reimport by explicit or pixel-derived UUID."""
        height, width = data.shape[:2]
        channels = data.shape[2] if data.ndim == 3 else 1

        texture_data = TcTexture.from_data(
            data=data,
            width=width,
            height=height,
            channels=channels,
            flip_x=flip_x,
            flip_y=flip_y,
            transpose=transpose,
            name=name,
            uuid=uuid,
            content_uuid=content_uuid,
            wraps=(TextureAddress.CLAMP_TO_EDGE,) * 3,
            encoding=(
                TextureEncoding.SRGB
                if validate_texture_encoding(encoding) == "srgb"
                else TextureEncoding.LINEAR
            ),
        )
        asset = cls(
            texture_data=texture_data,
            name=name,
            uuid=texture_data.uuid,
            encoding=encoding,
        )
        asset._spec = TextureSpec(flip_x=flip_x, flip_y=flip_y, transpose=transpose, encoding=encoding)
        return asset

    @classmethod
    def white_1x1(cls) -> "TextureAsset":
        """Create 1x1 white pixel texture asset."""
        return cls(
            texture_data=TcTexture.white_1x1(),
            name="__white_1x1__",
            encoding="linear",
        )


resource_loading.register_loader("texture", TextureAsset)
