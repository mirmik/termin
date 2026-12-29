"""ProjectOperations — UI-agnostic file operations for the project browser.

Wraps directory / file creation, deletion, GLB extraction, and the
set of "new asset" templates (material / shader / component / pipeline /
prefab). Dialogs go through :class:`DialogService`; the native project browser
delegates here.

``sync_stdlib`` lives at module scope because it's a pure filesystem
operation called at open-project time.
"""
from __future__ import annotations

import json
import shutil
from pathlib import Path
from typing import Callable

from termin.base import log

from termin.editor_core.dialog_service import DialogService
from termin.stdlib import sync_stdlib as _sync_stdlib


# ======================================================================
# Templates for "new ..." text assets
# ======================================================================

_MATERIAL_TEMPLATE = '''{
    "shader": "BlinnPhong",
    "uniforms": {
    },
    "textures": {
    }
}
'''

_SHADER_TEMPLATE = '''@program NewShader
@language slang

@phase opaque

@stage vertex
struct VertexOutput {
    float4 position : SV_POSITION;
};

VertexOutput main(uint vertex_id : SV_VertexID) {
    float2 positions[3] = {
        float2(-0.5, -0.5),
        float2(0.5, -0.5),
        float2(0.0, 0.5)
    };
    VertexOutput output;
    output.position = float4(positions[vertex_id], 0.0, 1.0);
    return output;
}

@stage fragment
float4 main() : SV_Target {
    return float4(1.0, 1.0, 1.0, 1.0);
}
'''

_COMPONENT_TEMPLATE = '''"""
MyComponent component.
"""

from __future__ import annotations

from termin.scene import PythonComponent


class MyComponent(PythonComponent):
    """
    Custom component.

    Attributes:
        speed: Movement speed.
    """

    def __init__(self, speed: float = 1.0):
        super().__init__()
        self.speed = speed

    def start(self) -> None:
        """Called when the component is first activated."""
        super().start()

    def update(self, dt: float) -> None:
        """Called every frame.

        Args:
            dt: Delta time in seconds.
        """
        pass
'''

_PIPELINE_TEMPLATE = '''{
  "name": "NewPipeline",
  "passes": [],
  "resource_specs": []
}
'''


# ======================================================================
# Module-level helpers
# ======================================================================

def sync_stdlib(project_root: Path) -> None:
    """Sync the built-in stdlib (materials and shaders) into
    ``project_root / stdlib``. Called on project open by both editors."""
    created = not (project_root / "stdlib").exists()
    result = _sync_stdlib(project_root)

    if created:
        log.info(f"[stdlib] deployed: {result.copied} file(s)")
    elif result.copied > 0:
        log.info(f"[stdlib] synced: {result.copied} file(s) updated")


# ======================================================================
# ProjectOperations
# ======================================================================

class ProjectOperations:
    """File operations with DialogService-backed confirm/input flows.

    Each operation accepts an ``on_refresh`` callback so the view can
    re-scan the filesystem after a mutation. ``on_navigate`` (optional)
    is used by extract_glb to jump into the extracted directory.
    """

    def __init__(self, dialog_service: DialogService):
        self._dialog = dialog_service

    def _item_name(self, name: str | None) -> str | None:
        clean = (name or "").strip()
        if not clean:
            return None
        if clean in {".", ".."} or clean != Path(clean).name or "/" in clean or "\\" in clean:
            self._dialog.show_error("Error", "Name must not contain path separators or be '.' or '..'.")
            return None
        return clean

    # ------------------------------------------------------------------
    # Directory / file mutations
    # ------------------------------------------------------------------

    def create_directory(self, base_dir: Path | None, on_refresh: Callable[[], None]) -> None:
        if base_dir is None:
            return
        self._dialog.show_input(
            title="Create Directory",
            message="Directory name:",
            default="",
            on_result=lambda name: self._apply_create_directory(base_dir, name, on_refresh),
        )

    def _apply_create_directory(
        self,
        base_dir: Path,
        name: str | None,
        on_refresh: Callable[[], None],
    ) -> None:
        clean = self._item_name(name)
        if clean is None:
            return
        target = base_dir / clean
        try:
            target.mkdir(parents=False, exist_ok=False)
        except FileExistsError:
            self._dialog.show_error("Error", f"Directory '{clean}' already exists.")
            return
        except OSError as e:
            log.error(f"[ProjectOperations] create directory failed: {e}")
            self._dialog.show_error("Error", f"Failed to create directory: {e}")
            return
        on_refresh()

    def create_file(self, base_dir: Path | None, on_refresh: Callable[[], None]) -> None:
        if base_dir is None:
            return
        self._dialog.show_input(
            title="Create File",
            message="File name:",
            default="NewFile.txt",
            on_result=lambda name: self._apply_create_file(base_dir, name, on_refresh),
        )

    def _apply_create_file(
        self,
        base_dir: Path,
        name: str | None,
        on_refresh: Callable[[], None],
    ) -> None:
        clean = self._item_name(name)
        if clean is None:
            return
        file_path = base_dir / clean
        if file_path.exists():
            self._dialog.show_error("Error", f"Path '{file_path.name}' already exists.")
            return
        try:
            file_path.write_text("", encoding="utf-8")
        except OSError as e:
            log.error(f"[ProjectOperations] create file failed: {e}")
            self._dialog.show_error("Error", f"Failed to create file: {e}")
            return
        on_refresh()

    def delete_item(self, path: Path, on_refresh: Callable[[], None]) -> None:
        if path.is_file():
            message = f"Delete file '{path.name}'?"
        else:
            message = f"Delete directory '{path.name}' and all its contents?"
        self._dialog.show_choice(
            title="Confirm Delete",
            message=message,
            choices=["Yes", "No"],
            default="No",
            cancel="No",
            on_result=lambda choice: self._apply_delete(path, choice, on_refresh),
        )

    def _apply_delete(
        self,
        path: Path,
        choice: str | None,
        on_refresh: Callable[[], None],
    ) -> None:
        if choice != "Yes":
            return
        try:
            if path.is_file():
                path.unlink()
            else:
                shutil.rmtree(path)
        except OSError as e:
            self._dialog.show_error("Error", f"Failed to delete: {e}")
            return
        on_refresh()

    def rename_item(self, path: Path, on_refresh: Callable[[], None]) -> None:
        if not path.exists():
            self._dialog.show_error("Error", f"Path '{path.name}' does not exist.")
            return
        self._dialog.show_input(
            title="Rename",
            message="New name:",
            default=path.name,
            on_result=lambda name: self._apply_rename(path, name, on_refresh),
        )

    def _apply_rename(
        self,
        path: Path,
        name: str | None,
        on_refresh: Callable[[], None],
    ) -> None:
        clean = self._item_name(name)
        if clean is None or clean == path.name:
            return

        target = path.with_name(clean)
        if target.exists():
            self._dialog.show_error("Error", f"Path '{target.name}' already exists.")
            return

        meta_path = Path(str(path) + ".meta")
        target_meta = Path(str(target) + ".meta")
        is_file = path.is_file()
        if is_file and target_meta.exists():
            self._dialog.show_error("Error", f"Meta file '{target_meta.name}' already exists.")
            return

        rename_meta = is_file and meta_path.exists()
        moved_path = False
        try:
            path.rename(target)
            moved_path = True
            if rename_meta:
                meta_path.rename(target_meta)
        except OSError as e:
            if moved_path and target.exists() and not path.exists():
                try:
                    target.rename(path)
                except OSError as rollback_error:
                    log.error(f"[ProjectOperations] rename rollback failed: {rollback_error}")
            log.error(f"[ProjectOperations] rename failed: {e}")
            self._dialog.show_error("Error", f"Failed to rename: {e}")
            return
        on_refresh()

    # ------------------------------------------------------------------
    # Extractors
    # ------------------------------------------------------------------

    def extract_glb(
        self,
        glb_path: Path,
        on_refresh: Callable[[], None],
        on_navigate: Callable[[Path], None] | None = None,
    ) -> None:
        output_dir = glb_path.parent / glb_path.stem
        if output_dir.exists():
            self._dialog.show_choice(
                title="Directory Exists",
                message=f"Directory '{output_dir.name}' already exists.\nOverwrite contents?",
                choices=["Yes", "No"],
                default="No",
                cancel="No",
                on_result=lambda c: self._do_extract_glb(glb_path, output_dir, c, on_refresh, on_navigate),
            )
        else:
            self._do_extract_glb(glb_path, output_dir, "Yes", on_refresh, on_navigate)

    def _do_extract_glb(
        self,
        glb_path: Path,
        output_dir: Path,
        choice: str | None,
        on_refresh: Callable[[], None],
        on_navigate: Callable[[Path], None] | None,
    ) -> None:
        if choice != "Yes":
            return
        from termin.glb.extractor import extract_glb
        try:
            output_dir, _created = extract_glb(glb_path, output_dir)
        except Exception as e:
            log.error(f"[ProjectOperations] extract GLB failed: {e}")
            self._dialog.show_error("Extract Failed", f"Failed to extract GLB:\n{e}")
            return
        on_refresh()
        if on_navigate is not None:
            on_navigate(output_dir)

    # ------------------------------------------------------------------
    # New asset templates
    # ------------------------------------------------------------------

    def create_text_file(
        self,
        base_dir: Path | None,
        title: str,
        message: str,
        default: str,
        suffix: str,
        template: str,
        on_refresh: Callable[[], None],
    ) -> None:
        if base_dir is None:
            return
        self._dialog.show_input(
            title=title,
            message=message,
            default=default,
            on_result=lambda name: self._apply_create_text_file(
                base_dir, name, suffix, template, on_refresh
            ),
        )

    def _apply_create_text_file(
        self,
        base_dir: Path,
        name: str | None,
        suffix: str,
        template: str,
        on_refresh: Callable[[], None],
    ) -> None:
        clean = self._item_name(name)
        if clean is None:
            return
        if clean.endswith(suffix):
            clean = clean[: -len(suffix)]
        file_path = base_dir / f"{clean}{suffix}"
        if file_path.exists():
            self._dialog.show_error("Error", f"File '{file_path.name}' already exists.")
            return
        try:
            file_path.write_text(template, encoding="utf-8")
        except OSError as e:
            log.error(f"[ProjectOperations] create text asset failed: {e}")
            self._dialog.show_error("Error", f"Failed to create file: {e}")
            return
        on_refresh()

    def create_material(self, base_dir: Path | None, on_refresh: Callable[[], None]) -> None:
        self.create_text_file(
            base_dir,
            title="Create Material",
            message="Material name:",
            default="NewMaterial",
            suffix=".material",
            template=_MATERIAL_TEMPLATE,
            on_refresh=on_refresh,
        )

    def create_shader(self, base_dir: Path | None, on_refresh: Callable[[], None]) -> None:
        self.create_text_file(
            base_dir,
            title="Create Shader",
            message="Shader name:",
            default="NewShader",
            suffix=".shader",
            template=_SHADER_TEMPLATE,
            on_refresh=on_refresh,
        )

    def create_component(self, base_dir: Path | None, on_refresh: Callable[[], None]) -> None:
        self.create_text_file(
            base_dir,
            title="Create Component",
            message="File name:",
            default="my_component",
            suffix=".py",
            template=_COMPONENT_TEMPLATE,
            on_refresh=on_refresh,
        )

    def create_pipeline(self, base_dir: Path | None, on_refresh: Callable[[], None]) -> None:
        self.create_text_file(
            base_dir,
            title="Create Render Pipeline",
            message="Pipeline name:",
            default="NewPipeline",
            suffix=".pipeline",
            template=_PIPELINE_TEMPLATE,
            on_refresh=on_refresh,
        )

    def create_tile_set(self, base_dir: Path | None, on_refresh: Callable[[], None]) -> None:
        self.create_text_file(
            base_dir,
            title="Create Tile Set",
            message="Tile set name:",
            default="NewTileSet",
            suffix=".tileset",
            template=json.dumps({"format": "termin.tileset", "version": 1, "tiles": []}, indent=2) + "\n",
            on_refresh=on_refresh,
        )

    def create_tile_map(self, base_dir: Path | None, on_refresh: Callable[[], None]) -> None:
        if base_dir is None:
            return

        def choose_tileset(path: str | None) -> None:
            if path is None:
                return
            from termin.render_components import TcTileSetAsset
            from termin_assets import get_uuid_from_spec

            uuid = get_uuid_from_spec(path)
            if uuid is None or not TcTileSetAsset.from_uuid(uuid).is_loaded:
                log.error(f"[ProjectOperations] tile set is unavailable: {path}")
                self._dialog.show_error("Create Tile Map", "Choose a tile set imported into this project.")
                return
            payload = {
                "format": "termin.tilemap",
                "version": 1,
                "tileset": {"type": "uuid", "kind": "tile_set_asset", "uuid": uuid},
                "cell_size": [1.0, 1.0],
                "layers": [{
                    "name": "Ground",
                    "sorting_layer": 0,
                    "order_in_layer": 0,
                    "visible": True,
                    "chunks": [],
                }],
            }
            self.create_text_file(
                base_dir,
                title="Create Tile Map",
                message="Tile map name:",
                default="NewTileMap",
                suffix=".tilemap",
                template=json.dumps(payload, indent=2) + "\n",
                on_refresh=on_refresh,
            )

        self._dialog.show_open_file("Choose Tile Set", str(base_dir), "Tile Sets (*.tileset)", choose_tileset)

    def create_prefab(self, base_dir: Path | None, on_refresh: Callable[[], None]) -> None:
        if base_dir is None:
            return
        self._dialog.show_input(
            title="Create Prefab",
            message="Prefab name:",
            default="NewPrefab",
            on_result=lambda name: self._apply_create_prefab(base_dir, name, on_refresh),
        )

    def _apply_create_prefab(
        self,
        base_dir: Path,
        name: str | None,
        on_refresh: Callable[[], None],
    ) -> None:
        clean = self._item_name(name)
        if clean is None:
            return
        file_path = base_dir / f"{clean}.prefab"
        if file_path.exists():
            self._dialog.show_error("Error", f"File '{file_path.name}' already exists.")
            return
        try:
            from termin.prefab.persistence import PrefabPersistence
            PrefabPersistence().create_empty(file_path, name=clean)
        except Exception as e:
            log.error(f"[ProjectOperations] create prefab failed: {e}")
            self._dialog.show_error("Error", f"Failed to create prefab: {e}")
            return
        on_refresh()
