# termin-prefab

[Префаб и его экземпляры](../../../docs/assets/prefabs.md) ·
[Переопределения и обновление](../../../docs/assets/overrides.md) ·
[Рецепты сцены](../../../docs/assets/recipes.md)

`termin-prefab` owns Termin's prefab runtime and `.prefab` asset integration.

The package contains:

- `termin.prefab.asset.PrefabAsset` for serialized entity hierarchy documents.
- `termin.prefab.asset_plugin` import/runtime plugins for asset discovery and hot reload.
- native `PrefabDocument` v3 for strict source parsing, validation and capture.
- native `PrefabInstanceState` for serialized source-to-runtime identity on an
  instantiated root and its typed property override set.
- native `PrefabOverrideValue`, a strict versioned tagged tree over `tc_value`.
  It preserves scalar types, list/tuple identity, dictionaries, dense-array
  dtype/shape, registered inspect kinds and typed UUID resource references.
  Ordinary numeric lists are never guessed to be vectors or arrays.
- scene-owned live-instance queries backed by the scene's exact component-type
  index; no Python registry or wrapper retention is involved.
- checked native override clearing against the current `PrefabDocument`.
  Successful fields are restored before metadata is erased; failed batch
  entries remain present with structured diagnostics.
- native structural and property reconciliation for existing instances. Stable
  source mappings distinguish source-owned structure from unrelated local
  additions. The transaction creates/removes/reparents/reorders source-owned
  entities and components, applies tombstone/placement intent, refreshes
  non-overridden fields, reapplies typed overrides, and advances the source
  revision only after a completely successful pass. `PrefabAsset` hot reload is
  a thin caller of this native transaction.
- editor undo commands capture typed property changes, source tombstones and
  source placements atomically with their live mutations. Undo/Redo restores
  both metadata and live state, including mapping rebind after refresh. The
  entity inspector reports prefab ownership, override counts and invalid state.
- `termin.prefab.property_path.PropertyPath` for slash-separated live hierarchy paths.
  Stored overrides use source identity and a field path such as `transform.position`.

For scripted generation, pass `placement_key` to `PrefabAsset.instantiate` or
set `PrefabInstantiateOptions::placement_key` when instantiating a
`PrefabDocument`. By default the target scene's persistent UUID scopes the key.
Callers with a persistent namespace can supply `placement_namespace` together
with the key, including for a scene without a UUID. The selected scope and key
determine the instance root UUID. Each key must be unique within its scope
across prefab assets and parents in the same scene. Descendant UUIDs also use the prefab asset
and source entity UUIDs. Renaming, moving, and reordering placement calls
preserve these identities. The same mapping resolves internal references when
the instance is created and after the scene is reloaded. Omitting the key
generates fresh entity UUIDs.

Current boundary note: `Entity` is imported from `termin.scene`. Resource
reference capture in Python uses registered inspect-kind serializers. Native
callers applying a tagged resource `PrefabOverrideValue` supply an explicit
`PrefabOverrideResourceResolver`; the Python binding supplies a canonical
UUID-payload adapter and leaves actual resolution to the registered target
kind. Restoring a source value during clear uses the registered native handle
kind and rejects unresolved non-empty UUIDs;
UUID names are diagnostic only and are never a lookup fallback. The application
`ResourceManager` still provides concrete editor-side lookup methods until
those facades move to a non-editor package.

Mapped entities/components are source-owned; unmapped entities/components are
local and survive reconciliation. Tombstones suppress source targets while
retaining dormant property intent. Placement records override canonical source
parent/order. Source removal splices local children into a surviving parent and
demotes an entity carrying local components to a local shell. Structural
operations are checked, deterministic best effort: a failure retains the old
revision and the next pass continues from a coherent partial mapping.
