# Deferred Prototype Showcase

The scene uses the built-in `DeferredPrototype` pipeline on `Main Target`.
The orange cube on the left uses `CookTorrancePBR` and is lit through the
G-buffer. The cyan cube on the right uses `BlinnPhong` and is drawn by
`Forward Opaque`.

A warm directional light casts both cubes' shadows onto the matte PBR stage.
A cool point light and scene ambient light fill the shadows. The skybox is a
blue-gray gradient.

## Open in the editor

Run from the repository root with an SDK built from this checkout.

```bash
./sdk/bin/termin_editor \
  test-projects/deferred-prototype-showcase/DeferredPrototypeShowcase.terminproj
```

In the framegraph debugger, `gbuffer_base_ao` contains the orange cube and
stage. The final scene color contains both cubes and their shadows.

## Build and run the Linux desktop bundle

```bash
./sdk/bin/termin_builder build linux-dev \
  --project test-projects/deferred-prototype-showcase

test-projects/deferred-prototype-showcase/dist/linux/DeferredPrototypeShowcase
```

Copy the entire `dist/linux` directory to another Linux x86-64 machine with
Vulkan support and run the launcher from that directory.
