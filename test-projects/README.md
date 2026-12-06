# Termin test projects

This directory contains complete, editor-openable projects used for manual
product and platform verification. Unlike `tests/fixtures`, these projects are
intended to exercise the normal project workflow: authored scenes, project
settings, build profiles, packaged applications, and device runs.

Each project owns its build and run instructions in its local `README.md`.

- `android-render-showcase`: Android/Vulkan rendering, packaging, and Surface
  lifecycle coverage.
- `desktop-physics-showcase`: desktop runtime packaging with falling rigid
  bodies, collisions, lighting, and shadows.
- [Deferred Prototype Showcase](deferred-prototype-showcase/README.md) shows
  opaque deferred and forward materials in one scene.
- [Deferred Overdraw](deferred-overdraw/README.md) shows how 24 overlapping
  plates resolve to one lit surface per pixel under eight point lights.
- [Sprite Flipbook](sprite-flipbook/README.md) plays a six-frame character
  animation in the editor and in the packaged desktop player.
- `fem-double-pendulum`: native desktop QP multibody simulation with two rigid
  links, a fixed anchor, and an axial inter-body revolute joint.
- `world-controller-scene-cycle`: playable two-room portal walk for Editor
  Play, source-player, and packaged desktop verification of identity-based
  `WorldController` navigation and retained inactive scenes.
