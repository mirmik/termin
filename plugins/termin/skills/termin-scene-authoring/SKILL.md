---
name: termin-scene-authoring
description: Create or edit Termin scenes and prefabs with bundled SDK Python, plan prefab placements, validate scene resources, or render a headless preview. Use in Termin game projects and engine test projects.
---

# Author Termin scenes and prefabs

1. Read the target project's instructions. Resolve `../../scripts/termin_agent.py` relative to this skill's directory, then run `python <resolved-launcher> doctor` from the target project. It reports the `.terminproj`, SDK and checkout. Pass `--project <path>` before `doctor` when working outside that project. Use the reported `termin_python` and `termin` paths for the rest of the workflow.
2. Read the relevant section of `docs/scene-generation.md` in the reported engine checkout. For project assets and components, use `open_authoring_project(project_file)` in a dedicated SDK Python process. Use `SceneManager.load_scene` and `save_scene` for the graph. Use `PrefabPersistence.load` and `save` for prefab definitions, and `PrefabAsset.instantiate` for placements. Keep stable scene and placement IDs when rebuilding generated content.
3. Keep trial outputs in a separate directory and preserve hand-authored changes. For recipe-managed placements in an open editor, use `termin.scene_recipe plan` against an explicit session for this project. Inspect conflicts before `sync`. The sync is one Undo operation. Save the editor scene when the intended change is ready.
4. Validate the output with `termin validate <scene> --project <project.terminproj>`. Read the JSON diagnostics and resolve component or resource errors. For visual verification, run `termin preview <scene> --project <project.terminproj> --view perspective -o <preview.png>`. Choose `--view top` for layout or `--debug physics.colliders` to check collision geometry. Use an absolute scene path when previewing a trial outside the project.

Run [generate_section.py](scripts/generate_section.py) with SDK Python and an empty output directory for a small example that writes a scene and a prefab. Validate and preview the generated scene against the selected project. For changes that require Play or inspection of the live renderer, use the Termin Editor skill.
