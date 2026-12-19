# Deferred Prototype Showcase

The scene uses the stdlib `DeferredPrototype` pipeline on `Main Target`.
The orange cube on the left uses `CookTorrancePBR` and is lit through the
G-buffer. The cyan cube on the right uses `BlinnPhong` and is drawn by
`Forward Opaque`.

A warm directional light casts both cubes' shadows onto the matte PBR stage.
A cool point light and the blue-gray gradient sky fill the shadows.
The ambient tint stays neutral so that the environment pass applies the
sky colour only once. The orange material stays visible with the key off.

## Open in the editor

Run from the repository root with an SDK built from this checkout.

```bash
./sdk/bin/termin_editor \
  test-projects/deferred-prototype-showcase/DeferredPrototypeShowcase.terminproj
```

In the framegraph debugger, inspect the base-color output of **Standard
G-buffer** (`StandardGBufferPass_9_base_ao_res`) to see the orange cube and
stage. The final scene color contains both cubes and their shadows.

## Build and run the Linux desktop bundle

```bash
./sdk/bin/termin_builder build linux-dev \
  --project test-projects/deferred-prototype-showcase

test-projects/deferred-prototype-showcase/dist/linux/DeferredPrototypeShowcase
```

Copy the entire `dist/linux` directory to another Linux x86-64 machine with
Vulkan support and run the launcher from that directory.

## Verify the standalone web package

Build the SDK and Web Runtime with `task build` and `task build:web`. Then
export the scene in strict mode and run the offline Chromium smoke test.

```bash
task package:web:project -- build/DeferredPrototypeShowcase.html \
  --project test-projects/deferred-prototype-showcase --entry-scene Scenes/Main.scene
task test:web:deferred-showcase -- build/DeferredPrototypeShowcase.html
```

On WebGPU and WebGL2, the test checks the sky gradient and the two materials.
It also measures the directional light's contribution on lit and shadowed
areas of the stage.
