# termin-render-passes

В справочнике движка — [граф проходов](../../../docs/render/frame-graph.md),
[цвет на выходе конвейера](../../../docs/render/pipelines.md)
и [промежуточные кадры DeferredPrototype](../../../docs/render/deferred.md).

Concrete render pass implementations built on top of `termin-render`.

This module owns reusable pass classes such as presentation, fullscreen effects,
ground grid rendering, and diagnostic passes. Application/editor code should
consume these passes through the public C++ headers under `<termin/render/...>`
or Python package `termin.render_passes`, not compile pass sources from
`termin-app`.

## Camera grading

Attach `ColorGradingComponent` to a camera entity to override the scalar
and RGB settings of one named `ColorGradingPass` for that camera. Set
`pass_name` to the graph node name and use `target_name` when more than
one matching target exists. The pass owns the LUT. The component controls
its weight. A disabled or detached component leaves the authored values
in effect. See the [camera example](https://github.com/mirmik/termin/blob/master/examples/color_grading/README.md).

## Color pipeline contract

`ColorPass` loads the existing color and depth from its shared input/output
target. Set the pass's `clear_depth` flag to clear the depth attachment to
`1.0` when the pass begins. Color stays loaded in either case.

The pipeline owns the resource specifications. It can set `clear_color` and
`clear_depth` on the input's `ResourceSpec` for initial attachment values,
or pass through contents produced earlier.

The built-in default and editor pipelines keep every internal scene and
post-processing color resource in linear `RGBA16F`. Their terminal path is:

```text
linear HDR scene -> bloom -> ColorGradingPass -> linear UI -> PipelineColorExport(DisplayLinear)
                                                                      |
                                                                      v
                                                             physical ColorTarget
```

`BloomPass` records the entire pyramid in one frame. Each fullscreen draw
binds its own `u_params` snapshot via `bind_uniform_data`. The sampling step
depends on the level and the blur direction. Rewriting a shared buffer
between draws would give earlier draws the final step on Vulkan, where
device uploads run before the draw commands.

`ColorGradingPass` owns color grading, exposure in EV and the selected tone
curve (ACES by default). It emits linear color for composition with the UI.
The render executor binds the semantic pipeline export to the caller-owned
physical target. In a graph that renders into the viewport, connect
`RenderTargetInput.color → ColorPass.input_res` and
`ColorPass.output_res → PipelineOutput.color`. To supply a separate depth
texture, split the input FBO and join its color with the chosen depth before
`ColorPass`. The export resolves the color attachment in its viewport. When
it already occupies the target with compatible encoding, the export is complete.
Matching internal resources can also be bound directly. Format, extent or
sample-count mismatches receive a copy/resolve epilogue. A single-sample 2D
display export receives a programmable output operation whenever its transfer
function differs from the target or an unquantized image enters an 8-bit
target. That operation applies the IEC sRGB transfer required by the physical
target and stable spatial dithering immediately before quantization. Scene-linear
exports are not implicitly tonemapped into SDR targets.

The default pipeline ends in a `PipelineColorExport`. The executor derives
the physical operation from the export semantic and the caller-owned
target. It has no separate output-transform pass.

`DebugTrianglePass()` writes `triangle_color`. `PresentToScreenPass()` copies
`color` into `present_color`. Both names refer to ordinary graph resources.
When migrating a graph that relied on a no-argument pass to write `OUTPUT`,
connect its output to `PipelineOutput` or declare a color export. Serialized
graphs with an explicit destination keep that destination.

```python
triangle = DebugTrianglePass()
pipeline = RenderPipeline(name="Triangle", _init_passes=[triangle])
pipeline.set_color_export(triangle.output_res, "display_linear")
```

For an internal copy, choose an explicit destination with
`PresentToScreenPass(input_res="triangle_color", output_res="preview")`.

Scene UI is composited before the pipeline export so scene and UI receive
exactly one encoding step at the eventual display target. UI color literals
therefore participate in the linear compositing contract; wide-gamut and
HDR-display transforms remain separate future work.

## Standard deferred lighting

`StandardDeferredLightingPass` reads the three color planes and `scene_depth`
from `StandardGBufferPass`. Both passes use the same camera. Connect a separate
`background_color` texture and the `shadow_maps` resource from `ShadowPass`.
An empty `shadow_res` disables shadow sampling from scene resources.

The pass preserves the background at clear-depth pixels. For geometry, it
reconstructs the world position, evaluates the shared standard PBR direct
lighting, and adds scene ambient with occlusion and independent emission.
The G-buffer and linear `RGBA16F` output `color_hdr` share the same extent
and sample count (1 or 4). Standard forward, transparent and deferred surfaces
share a per-view light list. Vulkan uses a 12 × 8 × 12 grid for more than
eight lights in a single view, up to 64 lights. Other backends select eight.
A local light requesting shadows contributes only with a complete map set.
Connect `shadow_maps` to the transparent pass as well.

## Image-based lighting

Standard Forward and Deferred share split-sum image-based lighting.
Connect `EnvironmentLightingPass.output_res` to `environment_res` on
`ColorPass` and `StandardDeferredLightingPass`. The typed
`environment_lighting` resource owns two sampled `RGBA16F` textures.

- `ibl_prefiltered_specular` stores the GGX convolution of the sky at 129
  elevations and 17 perceptual roughness values. A vertical gradient is
  rotationally symmetric. Each row therefore retains the full elevation
  range, including the horizon and both poles. The final row gives diffuse
  irradiance divided by pi.
- `ibl_brdf_lut` stores the integrated BRDF in the first two channels of a
  128 × 128 texture. It is independent of the scene.

Use the `termin_ibl` sampling functions for both textures. Lightmapped
receivers keep the view-dependent reflection and take diffuse light from
their lightmap. With the optional environment input disconnected, the
standard passes use the scene ambient term.

At present the pass prefilters the scene's solid or vertical-gradient sky on
the CPU and uploads it only when sky or ambient settings change. It reuses
the convolution weights when only the colours or intensity change. Ambient color
and intensity act as the environment tint and exposure. `TC_SKYBOX_NONE`
hides the visual background but retains solid ambient illumination. An HDR or
EXR image source should be added through the same typed resource after the
texture asset pipeline supports float source data. Such a source needs
both angular coordinates and can share the PBR lighting functions.

`DebugGeometryPass`, `ImmediateDepthPass`, and `UnifiedGizmoPass` live here as
debug/editor render passes. Debug-producing components publish backend-neutral
primitives through the scene render lifecycle; the pass library does not depend
on component packages merely to discover debug geometry.

Shadow camera helpers (`ShadowCameraParams`, `build_shadow_view_matrix`,
`build_shadow_projection_matrix`, `compute_light_space_matrix`,
`compute_frustum_corners`, `fit_shadow_frustum_to_camera`) are part of the
public `termin.render_passes` Python API. The legacy `termin._native.render`
surface has been removed; use the canonical package directly.

Модуль владеет `ShadowMapArrayResource` и регистрирует `shadow_map_array` как
расширение общего non-texture framegraph resource registry. `ShadowPass` и
`ColorPass` получают typed resource через нейтральную таблицу
`ExecuteContext::frame_graph_resources`; generic executor не включает shadow
headers и использует только зарегистрированный depth sampled preview (дальний
каскад, дающий полный обзор shadow distance) для обычных
texture/debugger consumers.

`UIWidgetPass` is one native C++ pass on desktop, Android, OpenXR, and the web. It
collects the `scene_ui_document` component capability, applies component,
entity, layer, and optional internal-hierarchy filtering, then submits the
documents in stable `(priority, identity)` order to
`NativeDocumentPainter`. The pass owns painter GPU resources; UI components
and their document assets remain CPU-only.

Set `body_font_path`, `small_font_path`, `title_font_path`, or
`monospace_font_path` on `UIWidgetPass` to assign a font file to a native UI
font role. Empty role paths use `font_path` or the runtime's default UI font.
In UiScript, set `font_role: title` on a `termin.gui.Label` or
`termin.gui.Button`. The available role names are `body`, `small`, `title`,
and `monospace`. The selected font supplies the metrics used to wrap labels
and center button text.

`include_scene_entities` and `include_internal_entities` independently select
documents owned by the rendered scene and by the render host's internal entity
hierarchy. Runtime passes include scene documents by default; editor pipelines
can therefore suppress runtime overlays without changing scene layers while
still retaining editor-owned documents.

If a document already carries host-published presentation metrics,
`UIWidgetPass` preserves its density scale, font scale, and physical safe
insets. The pass always binds the physical extent to its current render target,
because that extent belongs to the active presentation and may change when an
editor viewport or window is resized. Documents without a platform source
receive identity density/font policy and the same current render extent.
Android publishes density, normalized font scale, safe insets, and the latest
surface extent through its Activity/bootstrap bridge before scene rendering;
the frame pass verifies that the preserved safe-area policy is valid for the
actual target extent.
The web host derives density from the framebuffer width and the canvas width
in CSS pixels on package load and resize. The default web pipeline draws
scene documents over the tone-mapped image before the canvas output transform.

For distinct framegraph resources the pass copies input scene color to the
output before opening the UI pass with load semantics. For an inplace alias it
opens the existing target with load semantics directly. Python exposes the
native type directly from `termin.render_passes`; there is no separate Python
pass implementation or compatibility module.
