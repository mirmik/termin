---
name: termin-player-capture
description: Capture reproducible gameplay screenshots from saved Termin scenes. Use for preview --play, controlled Player steps, camera series, HUD widgets, HDR render stages, or PNG visual regression tests.
---

# Capture a Termin game

Read project instructions. Resolve `../../scripts/termin_agent.py` relative to this skill. Run `python3 <launcher> doctor` in the game project, optionally with `--engine-root <checkout>`. Use the returned `termin` and `termin_python` paths. Source Player executes project code and uses the saved scene. It works with the editor closed.

## Choose the image

- For geometry alone, use `termin preview Scenes/Main.scene --output-dir views`. Static preview has its own camera and pipeline.
- For the game camera, lighting, postprocessing and HUD, run the command below from the project. Set the scene, size and output path for the task. Use a fresh directory to protect reference images.
- For unsaved edits or the current editor Play session, capture the live editor through its MCP tools.

```sh
termin preview Scenes/Main.scene --play --frames 60 --size 1280x720 -o game.png
```

Player needs a display. On Linux, prefix the command or Python script with `xvfb-run -a` for a separate virtual display. `--frames 0` captures the activated scene. Later steps default to 1/60 s. Camera overrides, `--debug` and `--output-dir` belong to static preview.

## Control the game from SDK Python

For input, custom readiness conditions or several shots, read `player_guide` from `doctor` and adapt `capture_example`. The example runs from `engine_root` against a bundled test project. For a game, use its project directory and project-relative scene path. Run scripts with `termin_python -I script.py`.

`preview --play` syncs standard assets automatically. In a direct Python script, use `from termin.stdlib import sync_stdlib` and call `sync_stdlib(root)` before opening Player, where `root` is the game directory. This writes to the project's `stdlib`. Use a disposable project copy when the checkout should stay untouched.

- Use one `PlayerRuntime.controlled(...)` context and `wait_for_resources()` for declared assets. Wait separately for a dynamic HUD or game event with a bounded loop. Check the completed step count and `player.running`.
- `step(dt, count=n)` advances the game. With `render=False` it skips intermediate draws. `step(0)` still runs game logic. `render()` and `capture(path)` redraw without advancing. For multiple angles save `player.camera.entity.transform.global_pose`, use `transform.set_global_pose(Pose3.looking_at(eye, target))` before capture and restore the pose in `finally`.
- For a portrait or button, call `player.capture_widget(name, path)` after a draw. It crops the last display, including occluders. To save that same full frame, use `termin.player.screenshot.capture_player_screenshot(player, output_path=...)`.
- For blown highlights or a missing pass, inspect `player.capture_targets()` first. Choose the actual target and request all outputs together with `player.capture_stages(..., target=target)`. This draws once. Use `termin.image.write_exr_file` for linear HDR.

`capture_guide` links to examples for widgets, render stages and comparison. For a regression, match scene state, size and backend, then run `termin image-diff reference.png game.png -o diff.png`. Report the measured change and any tolerance or mask used. `--mask` excludes nonblack, nontransparent pixels. Exit 1 means a regression, 2 a usage error and 125 an unavailable comparison.
