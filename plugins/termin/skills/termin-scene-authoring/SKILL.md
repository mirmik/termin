---
name: termin-scene-authoring
description: Build or edit Termin levels and prefabs, discover project assets and component fields, place objects, bake sky visibility and diffuse indirect light, validate scenes and render headless previews. Use for .terminproj, .scene, .prefab and Termin scene generation tasks.
---

# Build a Termin scene

## Orient yourself

Read project instructions. Resolve `../../scripts/termin_agent.py` from **this skill directory**. Run `python3 <launcher> doctor` in the project or add `--project <path>`. The JSON gives absolute paths to the project file, SDK tools, example and guides. Use `--engine-root <checkout>` if discovery fails. For a new project, run `<checkout>/sdk/bin/termin init` in its new directory first.

Below, `termin` and `termin_python` mean the executables from doctor. Run from the project or pass `--project <file.terminproj>` to CLI scene commands. Project catalog queries load its modules. File inspection alone does not.

| Need | Command |
| --- | --- |
| Scene paths, asset counts, named layers, flags and render phases | `termin inspect` |
| Saved hierarchy, local transforms, camera and viewport links | `termin inspect Scenes/Main.scene` |
| One branch or component, with serialized values | `termin inspect Scenes/Main.scene --search Deck --details --limit 5` |
| Prefab contents | `termin inspect Prefabs/Span.prefab` |
| Exact asset names, UUIDs and paths | `termin inspect --assets material` or `termin inspect --assets --search stone` |
| Registered types, including project modules | `termin inspect --components --search light` |
| Required components, field paths, kinds, ranges and choices | `termin inspect --component MeshRenderer --component LightComponent` |
| A few relevant fields | `termin inspect --component LightComponent --search shadow --limit 3` |

Read JSON from stdout, keep stderr for diagnostics. Use UUIDs for ambiguous names. Search is case-insensitive. `matched` counts all matches before `--limit`.

If a file is missing from the catalog, check `diagnostics` in the overview or asset query. Restore lost metadata for existing assets to preserve references. For a **new** OBJ with `missing_asset_uuid`, call `from termin_assets import ensure_uuid_in_spec` and check that `ensure_uuid_in_spec("Models/Tower.obj")` succeeds before opening the project. This writes the sidecar. Inspection alone never assigns UUIDs.

## Choose how to author

- **New scene** — use the short generator below or adapt [generate_bridge.py](scripts/generate_bridge.py). To run the complete example with validation and two PNGs, use `python3 <launcher> example <empty-trial-dir> --project <file.terminproj>`. Pick an external trial directory to keep the project clean. Add `--no-preview` if rendering is unavailable. For a minimal graph without project resources see [generate_section.py](scripts/generate_section.py).
- **Existing work** — inspect first. Use `project.scene_manager.load_scene(key, path)` and `save_scene(key, output)` with a `SceneKey(identity, SceneRole.AUTHORING)`. Save a trial copy for review. A new builder starts from an empty graph. For unsaved editor work, use the Termin Editor skill and undo-aware `scene_edit`.
- **Prefabs** — build the prototype in `source = SceneBuilder(project, scene_uuid=prefab_uuid)` without an output path to keep it out of the level. In the same session as the scene, use `path = gen.output("Prefabs/Span.prefab")` and `PrefabPersistence().save(root, path, uuid=prefab_uuid)`. Before commit, use `PrefabAsset.from_file(path).instantiate(scene=b.scene, placement_key="west", position=(-3, 0, 0))`. Keep the scene UUID, prefab UUID and placement keys stable.
- **Mixed manual and generated placements** — use `termin_python -m termin.scene_recipe plan <recipe.json> --session <file> --project <project>` before `sync` in an open editor. Resolve conflicts first. Sync is one Undo operation, Save is separate.

Run a generator in its own SDK process with `termin_python generate.py <file.terminproj>`. Insert `--termin-site <script-dir>` before the script for local imports.

```python
import sys
from termin.player import GenerationSession, open_authoring_project
from termin.player.scene_builder import SceneBuilder

with open_authoring_project(sys.argv[1]) as project, GenerationSession(project, "demo") as gen:
    b = SceneBuilder(project, gen.output("Scenes/Demo.scene"), scene_uuid="368f61b0-22ce-4b9d-ada1-55302db758ba")
    deck = b.mesh("deck", name="Deck", position=(0, 0, 0.1), scale=(4, 2, 0.2), color=(0.2, 0.5, 0.6))
    b.component(deck, "ColliderComponent", collider_type="Box", box_size=[1, 1, 1])
    b.mesh("marker", "Sphere", position=(0, 0, 0.7), color=(1, 0.4, 0.1))
    b.sun()
    b.camera("Camera", eye=(4, -6, 4), target=(0, 0, 0.4))
    b.save()
    print(gen.commit())
```

- Pick a fresh UUID **once** for a new scene. Entity keys are unique across the graph and independent of display names. Keep the keys when changing positions or reordering. Use `b.entity("group")` and `parent=group` for local transforms. +X right, +Y forward, +Z up. Use `Quat` for rotation, serialized as x,y,z,w. Colors above are sRGB floats in [0,1].
- `b.mesh` accepts a mesh and `material=` by name or UUID. Use `b.asset("material", selector)` for the runtime asset. `b.component` returns a checked component reference. Add required components first. For specialized APIs use the native entity and `b.scene` directly.
- The unit Cube and its unit Box collider both inherit scale. Sphere has diameter 1. Plane is 1×1 in XY. **Cylinder runs along local Y**, with diameter and height 1. For a vertical cylinder import `pi` from `math` and `Quat, Vec3` from `termin.geombase`. Pass `rotation=Quat.from_axis_angle(Vec3(1, 0, 0), pi / 2), scale=(diameter, height, diameter)` to `b.mesh`.
- For repeatable generation, give each generator a stable name across agents and runs. Pass project-relative paths to `gen.output()`. It returns temporary paths. Save every output before one explicit `gen.commit()`. Adjacent files such as `.meta` are included. Use final project paths for validation. Keep scratch trials outside the project using direct absolute paths.
- After merging generator code, rerun it in the target checkout. Each checkout has its own ignored `.termin/generated/registry.json`. Identical files are adopted without rewriting. On `GenerationConflict`, inspect `exc.conflicts` and reconcile edits or ownership before retrying. Do not bypass a conflict with `overwrite=True` or by deleting the registry. Direct prefab saves replace existing files.

## Bake lighting

1. Mark opaque fixed geometry with `b.mesh(..., bake_static=True)` or set `MeshRenderer.bake_static` on existing meshes. Leave characters and movable props at the default. For cutaway roofs use `visible_in_camera=False`, keep the entity visible and enable `cast_shadow` on a shadow-casting material. See [generate_lighting.py](scripts/generate_lighting.py) for a complete scratch scene.
2. Save, then run `termin bake-lighting Scenes/Probe.scene --quality preview --spacing 0.5 --probe -3 0 1 --probe 3 0 1`. The two example points are under the canopy and outside. Check `probes[].inside` and compare `sky_visibility` from 0 to 1. This scales diffuse ambient or sky IBL. Keep the sun dynamic and the base colors free of baked shadows.
3. Use `termin bake-lighting <scene> --check` for a read-only check. Exit 0 means current, 1 means missing or stale, 2 means an error. Read `changed_entities`, `affected_bounds` and `diagnostics` from JSON. Re-run without `--check` to update the adjacent `.scene.lighting` file. Omitted settings persist. Use `--quality final` to increase rays, a smaller spacing to resolve thin features and `--force` to replace corrupt data intentionally.
4. Preview, the editor and source Player load the adjacent lighting file on open without comparing scene inputs. The editor watches the file. Edits leave baked light in place until you replace or remove the file. Standard Forward and Deferred support probes and mapped receivers, including on GL 3.3 and WebGL2. Packaged applications do not load this file yet.

For diffuse reflections and glowing surfaces, use `CookTorrancePBR` (the builder default) or another camera-independent opaque `@surface` with `termin.surface.standard-pbr:1` on all static participants. Keep old `NormalizedPBR` for receivers only. Set both `u_emission_color` and `u_emission_intensity` on emitters. See [generate_indirect.py](scripts/generate_indirect.py) for a runnable example.

Run `termin bake-lighting Scenes/Gallery.scene --bounces 2 --spacing 0.25 --probe -3.9 0.2 1.48 --probe 3.9 0.2 1.48`. Compare linear `indirect_rgb` in the same scene under the warm and cool panels. Use 1–4 bounces. Pass 0 for CPU-only sky visibility. New surfaces need headless Vulkan, `slangc` and `termin_shaderc`. Cache hits and checks need no GPU. Recheck after changes to static materials, imported Slang modules, sky or ambient intensity. Look for `reason` equal to `surface` and `sky_changed`.

Set `LightComponent.bake_mode` when creating point, directional or spot lights. The default `"dynamic"` keeps direct lighting fully live. Use `builder.sun(bake_mode="mixed")` to keep direct shadows and highlights live while baking diffuse reflections. Use `builder.light("Lamp", position=(1, 1, 2), bake_mode="baked", intensity=6, attenuation=(1, 0, 1), range=5)` for a fixed point light whose diffuse direct light and reflections both come from probes. Without an attached directional field all three modes give live direct light. Prefer Mixed for crisp shadows or shiny surfaces. Look for `changed_lights` when a bake becomes stale.

Run [generate_room.py](scripts/generate_room.py) in a scratch project with `termin python <room_example> Probe.terminproj`. Compare the light reaching opposite sides of its movable white sphere.

```sh
termin bake-lighting Scenes/Room.scene --bounces 2 --spacing 0.25
termin bake-lighting Scenes/Room.scene --check --probe 0.24 -0.40 0.65 --normal -1 0 0 --normal 1 0 0
```

Expect `lights` to count one Mixed and one Baked source. For `representation="sh1"`, `indirect_rgb` is the mean baked RGB, including any Baked direct light. Each `directions[].diffuse_rgb` evaluates it for one world-space normal, before receiver color. Use `surface_rgb` and `surface_sky_visibility` to include the shader's half-cell offset along the normal at a wall or floor. Old `rgb` data is isotropic. Use `--force` with positive bounces to upgrade a matching older file.

## Add lightmaps to static surfaces

Use the same `bake_static=True` flags and opaque PBR materials. Each instance gets separate generated coordinates. Preserve the source mesh and UV0. Keep moving objects on probes. Start at 16 texels per metre and estimate with `--check`. A missing or stale result returns 1 with `lightmap.size`, `charts` and `texels: null` in the report. Lower density if the atlas exceeds 4096². Increasing `--quality` reduces noise, increasing density resolves smaller shadows.

```sh
termin bake-lighting Scenes/Room.scene --check --lightmap-density 16
termin bake-lighting Scenes/Room.scene --lightmap-density 16 --bounces 2
termin bake-lighting Scenes/Room.scene --check --lightmap-probe Floor 0 2 0.25 0.40
```

Read `lightmap_probes[0].diffuse_rgb` for the linear RGB before surface color and AO. Specify an entity UUID or unique name, zero-based submesh and triangle within that submesh, then barycentric weights for corners 1 and 2. Both must be nonnegative and sum to at most one. A world-space `--probe` reads the movable-object field. To remove the map while keeping that field set `--lightmap-density 0`. See `lightmap_guide` from `doctor` for limits and how to inspect changes.

## Refine a small area in a large world

Run the room generator with `--detail` to create `Scenes/RoomDetail.scene`. Bake with `--spacing 1 --bounces 2 --lightmap-density 8`. Inspect the inner box and the end of the fade using `termin preview Scenes/RoomDetail.scene --debug lighting.probe_volumes -o bounds.png`.

- Set `lightmap_scale` on static receivers. Scale 4 gives 32 texels/m at base density 8. Scale 0 keeps a mesh in ray tracing and uses probes when it is visible. Check `lightmap.overrides` and `lightmap.occluders_only`.
- For moving objects use `builder.light_probe_volume("Interior", position=(0, 0, 2), size=(12, 8, 4), spacing=0.25, blend_distance=0.75)`. Its world-axis-aligned box receives full weight. The fade lies outside the box. All static meshes remain in the bake. Use 1–4 bounces. Up to eight volumes share the 4096² atlas with the base grid. A smaller spacing has priority in overlaps.
- Check `changed_volumes`, `volumes` and `probe_atlas`. An estimate marked `estimated_without_bsp` excludes visibility nodes. After baking check `storage` and `probes[].weights` at the doorway. A null UUID refers to the base grid.

For seams or thin trim, inspect `lightmap.sampling` after baking or a successful `--check`. The baker distributes the path budget across up to four positions per texel. `recovered_texels` counts buried centers sampled on the exposed surface. `guarded_texels` counts footprints clipped by blockers. `center_only_texels` counts footprints without usable extra positions. These are diagnostics, and can be nonzero in a valid scene. Use `recoveries[]` to locate examples by UUID, section, triangle, world `position` and atlas `pixel`. If a check reports `lightmap sampling changed`, run a normal bake to update the old atlas and reuse its layout.

## Verify the result

1. Run `termin validate <scene>`. Resolve unknown types, duplicate IDs and missing mesh/material references. Check `termin inspect <scene> --search CameraComponent` for camera-to-target wiring when Play is needed.
2. Run `termin preview <scene> --output-dir <trial-dir>/views` and inspect perspective.png and top.png. Repeat `--view front --view side` to choose other angles. For collision geometry use `termin preview <scene> --view top --debug physics.colliders -o <trial-dir>/collision.png`.
3. Static preview uses its own camera. For a saved game scene with its camera, lighting and HUD, use `termin preview <scene> --play --frames 60 -o <trial-dir>/game.png`. See `termin-player-capture` for stepping, camera series, widgets, render stages and image diffs. For unsaved editor changes use `termin-editor`.
