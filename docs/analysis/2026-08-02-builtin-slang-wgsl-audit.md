# Built-in Slang → WGSL audit

Generated on 2026-12-20 with Slang 2026.5.2 and Naga CLI 30.0.0.

## Result

**PASSED** · 115/115 stages passed WGSL generation, Naga validation and binding checks.

The audit classified 79/79 shaders and excluded 10. The table below gives the reason for each exclusion.

Run this command from the repository root.

```bash
task check:webgpu-shaders -- --setup
```

## WebGPU capability profile

- WebGPU supports vertex, fragment and compute stages.
- Every WGSL resource must have an explicit, unique `@group`/`@binding` pair per stage.
- Naga validates the layout of `var<uniform>` buffers and the generated matrix storage and reconstruction code.
- Textures and samplers use separate WGSL bindings.

The passing stages contain 109 uniform-buffer declarations, 51 texture declarations and 40 sampler declarations. 69 stages use matrices.

## Catalog classification

| UUID | Language | Stages | Classification |
|---|---|---|---|
| `termin-engine-fsq` | slang | vertex | passed |
| `termin-runtime-default-color` | slang | vertex, fragment | passed |
| `termin-engine-shadow` | slang | vertex, fragment | passed |
| `termin-engine-debug-triangle` | slang | vertex, fragment | passed |
| `termin-engine-present-blit` | slang | vertex, fragment | passed |
| `termin-engine-immediate` | slang | vertex, fragment | passed |
| `termin-engine-static-mesh` | slang | vertex, fragment | passed |
| `termin-engine-static-mesh-textured` | slang | vertex, fragment | passed |
| `termin-engine-static-mesh-smooth` | slang | vertex, fragment | passed |
| `termin-engine-static-mesh-textured-smooth` | slang | vertex, fragment | passed |
| `termin-engine-point-cloud` | slang | vertex, fragment | passed |
| `termin-engine-tcplot-3d` | slang | vertex, fragment | passed |
| `termin-engine-tcplot-2d-line` | slang | vertex, fragment | passed |
| `termin-engine-tcplot-2d-styled-line` | slang | vertex, fragment | passed |
| `termin-engine-tcplot-2d-scatter` | slang | vertex, fragment | passed |
| `termin-engine-tcplot-2d-heatmap` | slang | vertex, fragment | passed |
| `termin-engine-canvas2d-solid` | slang | vertex, fragment | passed |
| `termin-engine-canvas2d-texture` | slang | vertex, fragment | passed |
| `termin-engine-world2d` | slang | vertex, fragment | passed |
| `termin-engine-text2d` | slang | vertex, fragment | passed |
| `termin-engine-text2d-sdf` | slang | vertex, fragment | passed |
| `termin-engine-text3d` | slang | vertex, fragment | passed |
| `termin-engine-screen-line` | slang | vertex, fragment | passed |
| `termin-engine-screen-line-cap` | slang | vertex, fragment | passed |
| `termin-engine-screen-line-join` | slang | vertex, fragment | passed |
| `termin-engine-screen-line-round-join` | slang | vertex, fragment | passed |
| `termin-engine-world-line` | slang | vertex, fragment | passed |
| `termin-engine-world-line-cap` | slang | vertex, fragment | passed |
| `termin-engine-world-line-join` | slang | vertex, fragment | passed |
| `termin-engine-world-line-round-join` | slang | vertex, fragment | passed |
| `termin-engine-world-line-lit` | slang | fragment | passed |
| `termin-engine-line-default` | slang | vertex, fragment | passed |
| `termin-engine-navmesh-debug` | slang | vertex, fragment | passed |
| `termin-engine-off-mesh-link-debug` | slang | vertex, fragment | passed |
| `termin-engine-voxel-display` | slang | vertex, fragment | passed |
| `termin-engine-voxelizer-line` | slang | vertex, fragment | passed |
| `termin-engine-pick-material` | slang | vertex, fragment | passed |
| `termin-engine-shadow-material` | slang | vertex, fragment | passed |
| `termin-engine-depth-material` | slang | vertex, fragment | passed |
| `termin-engine-id-batched` | slang | vertex, fragment | passed |
| `termin-engine-id` | slang | vertex, fragment | passed |
| `termin-engine-normal` | slang | vertex, fragment | passed |
| `termin-engine-depth` | slang | vertex, fragment | passed |
| `termin-engine-depth-only` | slang | vertex, fragment | passed |
| `termin-engine-depth-to-color` | slang | fragment | passed |
| `termin-engine-standard-deferred-lighting` | slang | fragment | passed |
| `termin-engine-standard-deferred-lighting-msaa4` | slang | — | excluded — catalog targets omit webgpu |
| `termin-engine-frame-graph-presenter` | slang | fragment | passed |
| `termin-engine-color-to-depth` | slang | fragment | passed |
| `termin-engine-skybox` | shader → slang | vertex, fragment | passed |
| `termin-engine-bloom-bright` | slang | fragment | passed |
| `termin-engine-highlight` | slang | fragment | passed |
| `termin-engine-gizmo-mask` | slang | vertex, fragment | passed |
| `termin-engine-ground-grid` | slang | vertex, fragment | passed |
| `termin-engine-solid-primitive` | slang | vertex, fragment | passed |
| `termin-engine-atmosphere-reconstruct` | slang | — | excluded — catalog targets omit webgpu |
| `termin-engine-atmosphere-reconstruct-clouds` | slang | — | excluded — catalog targets omit webgpu |
| `termin-engine-cloud-shadow` | slang | — | excluded — catalog targets omit webgpu |
| `termin-engine-sunlit-atmosphere-clouds` | slang | — | excluded — catalog targets omit webgpu |
| `termin-engine-sunlit-atmosphere-scene` | slang | — | excluded — catalog targets omit webgpu |
| `termin-engine-sunlit-atmosphere-scene-msaa4` | slang | — | excluded — catalog targets omit webgpu |
| `termin-engine-standard-deferred-lighting-clouds` | slang | — | excluded — catalog targets omit webgpu |
| `termin-engine-standard-deferred-lighting-msaa4-clouds` | slang | — | excluded — catalog targets omit webgpu |
| `termin-engine-sunlit-atmosphere` | slang | fragment | passed |
| `termin-engine-atmosphere` | slang | fragment | passed |
| `termin-engine-homogeneous-fog-scene` | slang | fragment | passed |
| `termin-engine-homogeneous-fog-scene-msaa4` | slang | — | excluded — catalog targets omit webgpu |
| `termin-engine-homogeneous-fog` | slang | fragment | passed |
| `termin-engine-grayscale` | slang | fragment | passed |
| `termin-engine-bloom-downsample` | slang | fragment | passed |
| `termin-engine-bloom-blur-vertical` | slang | fragment | passed |
| `termin-engine-bloom-upsample` | slang | fragment | passed |
| `termin-engine-bloom-composite` | slang | fragment | passed |
| `termin-engine-tonemap` | slang | fragment | passed |
| `termin-engine-color-grading` | slang | fragment | passed |
| `termin-engine-output-transform` | slang | fragment | passed |
| `termin-engine-multiview-tonemap` | slang | fragment | passed |
| `termin-engine-multiview-color-grading` | slang | fragment | passed |
| `termin-engine-multiview-output-transform` | slang | fragment | passed |

## Interpretation

The audit covers Slang stages that target WebGPU. Pipeline creation on a real WebGPU device, bind-group compatibility with tgfx2 and visual parity require separate runtime checks.
