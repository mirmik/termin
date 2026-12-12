# Build Profiles

Build profiles are project data. The default location is:

```text
project_settings/build_profiles.json
```

Current schema (v1 is deliberately rejected):

```json
{
  "version": 2,
  "profiles": {
    "dev": {
      "target": {"kind": "desktop", "os": "linux", "arch": "x86_64"},
      "configuration": "dev",
      "output_dir": "dist/dev",
      "content": {
        "entry_scene": "Scenes/Main.scene",
        "scenes": ["Scenes/Main.scene"],
        "modules": [],
        "python": {"requirements": []},
        "resources": {"policy": "strict", "include": []}
      },
      "runtime": {"backends": ["vulkan", "opengl"]}
    },
    "quest": {
      "target": {"kind": "quest_openxr", "abi": "arm64-v8a", "ndk_api": 26},
      "configuration": "debug",
      "output_dir": "dist/quest",
      "content": {
        "entry_scene": "Scenes/Main.scene",
        "scenes": ["Scenes/Main.scene"]
      }
    }
  }
}
```

Supported build targets:

- `desktop` - writes a relocatable desktop runtime bundle.
- `android` - exports the shared runtime package and assembles an Android APK.
- `quest_openxr` - exports the shared runtime package and assembles a
  Quest/OpenXR APK.

Desktop profiles must set `runtime.backends` to an ordered list of `vulkan`,
`opengl`, and `d3d11`. The list is both the set of shipped shader artifact
families and the packaged player backend priority. Linux-friendly profiles
normally use `["vulkan", "opengl"]`; Windows/D3D-first profiles can use
`["d3d11", "vulkan", "opengl"]`. D3D11 artifacts require `fxc`, so they are
opt-in instead of an implicit Linux build requirement.

`termin_builder` resolves the project and profile, then delegates to the
canonical Python backend:

```bash
python -m termin.project_build.profile_build build \
  --project-root PROJECT \
  --profiles-path project_settings/build_profiles.json \
  --profile PROFILE
```

The same typed request compiler powers `profiles`, `profile`, `build --dry-run`,
normal builds, and `termin_runner run --profile`. Unknown fields and targets
fail before build work starts. Local SDK/compiler/Gradle paths are toolchain
inputs and are never serialized into the portable profile.

Inspect the canonical local capability report without starting a build:

```bash
python -m termin.project_build.profile_build capabilities \
  --project-root PROJECT \
  --profiles-path project_settings/build_profiles.json \
  --profile PROFILE \
  --json
```

The JSON is the same `inspect_profile_capabilities()` report available to the
editor. Tool paths merge per field as installation defaults < shared user
settings < environment < invocation arguments. Shared settings are stored in
`~/.config/termin/settings.json` on Linux and
`%APPDATA%/termin/settings.json` on Windows. Supported environment overrides
are `TERMIN_SDK`, `TERMIN_ROOT`, `TERMIN_ANDROID_SDK_ROOT`, `ANDROID_HOME`
(with `ANDROID_SDK_ROOT` as the secondary standard name), `ANDROID_NDK_HOME`
(with `ANDROID_NDK_ROOT` as the secondary name), `JAVA_HOME`, `TERMIN_SHADERC`,
`TERMIN_FXC`, `TERMIN_ANDROID_BUILD_SCRIPT`,
`TERMIN_QUEST_OPENXR_BUILD_SCRIPT`, `GRADLE_BIN` and `ADB`. The `build` and
`capabilities` subcommands also accept corresponding
explicit path options; these have highest precedence.

The native editor consumes the same file through **Game > Build Profiles...**.
The adjacent Build/Run/Install/Launch commands always act on the selected
profile. Build and Run use the same normalized request and target dispatch as
the CLI; Install and Launch are enabled only for Android-family profiles when
their exact APK/ADB prerequisites are available. Action output is mirrored to
the Build Profiles Output tab and the editor console.

Workstation-specific paths are configured under
**Edit > Settings... > Build Toolchain**, not in `build_profiles.json`. The
editor stores Termin SDK/source roots, the Termin Android SDK slice, Google
Android SDK, Android NDK, JDK, `termin_shaderc`, FXC, Android/Quest build
scripts, Gradle and ADB in the shared
Termin user settings. The rest of the editor preferences use that same
canonical config file. Environment variables override these saved fallbacks
without making the project dirty. Changing the settings refreshes the selected
profile's action capabilities; the same values are used by a bare `termin build`
when no matching explicit argument is provided.

`build-sdk-android.sh` resolves the NDK independently in this order: explicit
`--ndk`, `ANDROID_NDK_HOME`, `ANDROID_NDK_ROOT`, then
`Build/androidNdkRoot` from the shared settings file.

The v2 model already reserves explicit scene, module, Python-requirement and
resource roots. Builds currently reject non-trivial roots with a structured
`profile.feature_pending` diagnostic until their dependency-closure stages are
implemented; they are never silently ignored.

The backend-only `python -m termin.project_build.profile_build desktop ...`
entrypoint also accepts repeated `--shader-target` values for direct desktop
package experiments.

Desktop builds are written as runtime bundles:

```text
dist/<app>/
  <app>
  app.json
  lib/
    libpython3.14t.so*
    libtermin_*.so*
    python3.14t/
      site-packages/
        termin/
        tgfx/
        ...
  package/
    manifest.json
    scene.json
    python/
      modules.json
      *.pymodule
      <module packages>/
    meshes/
    materials/
    shaders/
    pipelines/
  share/
    termin/
```

Windows bundles use the runtime layout expected by `termin_player.exe`:

```text
dist/<app>/
  <app>.exe
  app.json
  *.dll
  python/
    DLLs/
      _ctypes.pyd
      ...
    Lib/
      site-packages/
        termin/
        ...
```

`app.json` is the bundle entry manifest. Paths inside it are relative to …756 tokens truncated…compiled backend listed in `package/manifest.json`
`target_requirements.shader_targets`. Source-scene `play` runs without a
package manifest keep the platform compiled default. By default the player
switches the window to borderless desktop fullscreen after creating it;
`--width` and `--height` define the normal-window size used when `--windowed`
is passed and the initial size before the OS applies fullscreen mode.

Backend selection is explicit after device creation. In particular, a Vulkan
device reported as a CPU renderer (for example Mesa Lavapipe) is not silently
replaced with OpenGL or another backend. Native editor startup logs the Vulkan
device and driver and shows a warning dialog; the same information is available
from **Help → About Termin**. Select an alternative explicitly with
`TERMIN_BACKEND=<name>` and restart the editor.

By default `run` does not rebuild implicitly and expects a packaged desktop
bundle. Pass `--build-if-missing` to build when packaged output is absent, or
`--rebuild` to rebuild before every launch. Pass `--dry-run` to inspect the
resolved player command without starting a window.

The removed `build.json` format is not a fallback for `run`.

`play` is intentionally separate from build output and build profiles. It
launches a source scene directly through `termin.player`, which keeps room for
editor-like Play Mode flows:

```bash
termin play
```

The runner selects the first available scene in this order.

1. The `--scene` option.
2. A positional scene such as `termin play Scenes/Main.scene`.
3. The project-relative `entry_scene` in `project_settings/project.json`.
4. The editor’s `last_scene` in `project_settings/.editor_state.json`.
5. The first `.scene` file in alphabetical order under the project root.

An invalid explicit scene or configured entry scene produces a launch error.

Use `termin play --list-monitors` to see the available screen indices and
names. These commands manage the default for future `termin play` launches
across projects and work from any directory.

```bash
termin play --set-monitor 1
termin play --show-monitor
termin play --clear-monitor
```

The setting accepts a zero-based index or the exact monitor name. It lives in
`$XDG_CONFIG_HOME/termin/play-monitor.json` (usually under `~/.config`) on
Linux and `%APPDATA%/termin/play-monitor.json` on Windows. The monitor is
resolved when opening a window. An unavailable saved screen produces a
warning and automatic placement. An explicit `--monitor` overrides the
preference for one run. Headless playback ignores the preference.

Headless playback runs the same source scene update lifecycle without creating
a window, `RenderingManager`, display surfaces, or render passes. It is intended
for tests and simulation-only checks:

```bash
termin play --headless
termin play --headless --frames 10 --dt 0.0166667
```

In headless mode `termin.player` loads the scene without render scene
extensions and calls `scene.update(dt)` in a loop until the project requests
quit or the process is interrupted. `--frames` adds an explicit frame limit for
finite smoke checks. It attaches the collision world scene extension by default
so simulation-only physics can run without a window or `RenderingManager`. It
does not create `RenderingManager` or activate render lifecycle capabilities.
Serialized `render_mount` and `render_state` data is deliberately ignored, and
requesting either extension explicitly is an error because the headless host
does not create the services required to use them.

Drawable and other render-only components may remain in a source scene: their
serialized state is loaded, but their render lifecycle is inactive. Components
whose `start`, `update`, or `fixed_update` paths require a GPU, window, display
surface, or `RenderingManager` are not headless-compatible and must report that
missing service instead of waiting for a render callback. Run such a project
through a windowed or offscreen render host. `include_render_resources` only
controls registration of render asset/resource types; it does not create render
services. Use `--no-assets` and `--no-modules` for narrow smoke tests that do not
need project asset discovery or module loading.

`termin_runner run --mode project` remains only as a lower-level compatibility
path. The user-facing command for source project playback is `termin play`.

Useful run/play options:

```bash
termin run dev --backend opengl --width 1600 --height 900 --title Chess
termin run dev --windowed --width 1600 --height 900 --title Chess
termin play Scenes/scene2.scene
termin play --headless --frames 1 --no-assets --no-modules
```
