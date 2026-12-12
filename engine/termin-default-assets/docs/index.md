# termin-default-assets

[Обнаружение файлов](../../../docs/assets/import.md) · [Меши](../../../docs/assets/meshes.md) · [Текстуры](../../../docs/assets/textures.md)

Default asset adapters for Termin SDK.

This package owns the standard `termin-assets` integrations for domain data
packages. Domain packages such as `termin-mesh` should remain usable without the
project asset runtime.

Runtime manager boundary:

- `termin_assets.AssetRuntimeManager` owns only neutral plugin dispatch,
  UUID lookup, runtime registry attachment and external asset catalog mechanics.
- `termin.default_assets.resource_manager.DefaultResourceManager` is the
  canonical runtime manager for the standard Termin SDK asset set. Missing
  material lookups return the `termin.materials.UnknownMaterial` fallback
  through the `termin.materials.material_or_unknown` policy helper.
- `termin.default_assets.resource_accessors.DefaultResourceAccessorsMixin` and
  `termin.default_assets.handle_accessors.HandleAccessors` own default handle
  selector access for standard kinds such as `tc_mesh`, `tc_texture`,
  `voxel_grid_handle`, and `navmesh_handle`.
- `termin.materials.UnknownMaterial` owns the standard missing-material visual
  fallback used by editor and runtime resource managers.
- The Termin editor uses `termin.editor_core.resource_manager.ResourceManager`
  as an editor composition alias for `DefaultResourceManager`. Runtime/player
  code should use `DefaultResourceManager` or the
  `termin_assets.get_resource_manager()` process factory directly.
- Default component/frame-pass catalogs live below the app layer:
  `CameraController`, render component/pass types and `MaterialPass` are owned
  by `termin-components-render`, `UIComponent` is owned by
  `termin-components-ui`, `UIWidgetPass`, `ImmediateDepthPass`, and
  `UnifiedGizmoPass` are owned by `termin-render-passes`, and
  `TeleportComponent` is owned by `termin-collision`.

Current adapters:

- `termin.default_assets.mesh`: `MeshAsset`, mesh import/runtime plugins,
  mesh import specs and OBJ/STL loaders.
- `termin.default_assets.navmesh`: `NavMeshAsset`, navmesh import/runtime
  plugins, and `NavMeshHandle` as a compatibility alias for `TcNavMesh`.
- `termin.default_assets.voxels`: `VoxelGridAsset`, voxel-grid import/runtime
  plugins.
- `termin.default_assets.audio`: `AudioClipAsset` plus audio-clip import/runtime
  plugins; runtime references use canonical `termin.audio.TcAudioClip` handles.
- `termin.default_assets.animation`: `AnimationClipAsset` and standalone `.tanim`
  import/runtime plugins. Project scans declare lazy `TcAnimationClip` handles
  using the sidecar metadata UUID; a UUID stored in the animation payload does
  not replace that identity. Successful reload updates the existing native
  handle, while malformed content leaves its published data unchanged and
  logs an error. GLB animation children retain their separate import path.
- `termin.default_assets.render`: texture, GLSL, material, shader, pipeline
  and scene-pipeline asset adapters/plugins plus render asset helper modules.
- `termin.default_assets.ui`: `.uiscript` project-file indexing and
  transactional reload backed by native `UiDocumentAsset` recipes. The
  `UiDocumentSourceAsset` Python object stores only project metadata; parsing,
  instances and widget trees remain native. Runtime selectors use the
  `ui_document` kind and return native `UiDocumentAsset` handles.

Compatibility paths:

- `texture_handle` remains accepted as a legacy selector kind for old
  metadata, but new texture selectors should use `tc_texture`.
