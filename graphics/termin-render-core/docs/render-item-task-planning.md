# RenderItem task planning contract

`RenderItem` discovery, pass planning, and backend submission have separate
ownership boundaries:

- an item producer publishes a typed `tc_render_item`;
- the package that owns the item kind registers its encoder, coarse discovery
  capabilities, and shader-planning hook;
- a render pass owns `RenderItemTaskPlanningContract` and asks
  `plan_render_item_task` to append an owned `RenderTask`;
- `submit_render_item_draw` executes an accepted task and does not decide pass
  membership.

## Discovery versus planning

`RenderItemEncoderCapabilities` is immutable, coarse metadata. Its phase,
vertex-transform, and task-input masks allow tooling and passes to discover an
encoder's broad shape, but a matching bit is not an acceptance decision.

`RenderItemTaskPlanningContract` is the authoritative per-pass request. It
defines:

- the requested single-bit render phase;
- whether a material phase is required, optional, or forbidden;
- pass-provided and pass-required task inputs, including draw context and
  override color;
- accepted vertex-transform kinds;
- the borrowed `MaterialPipelinePassContract` used by shader planning.

`plan_render_item_task` validates the complete request, invokes the registered
shader planner, and appends a `RenderTask` only after every check succeeds. The
task owns both the final draw shader and the deduplicated set of shader usages
required to package or precompile that draw. A rejected request leaves the task
list unchanged, returns a stable `RenderItemTaskRejection` code, and emits a
diagnostic containing the pass, item kind, encoder, reason, and detail.

The result identifies an accepted task by list index rather than a pointer;
task-vector growth therefore cannot invalidate the planning result.

## Shader lifetime

`RenderItemCollection::retain_material` pins the material phase and its shader
as separate versions. Material uniform values remain live within a version.
Finish uniform writes before the renderer reads them.
A producer can supply `item.material_shader`
while it still owns a read. Otherwise the collection reads the phase's shader
at emission. Sources that append handle-only items directly select their
versions in `finish_collection`. Repeated items share one retained read per
distinct publication.

During planning, `request.selected_shader()` returns the captured candidate.
Encoders pass the selected shader to `set_final_shader`. A task keeps every
usage pinned, including the final shader. To submit, keep the result of
`task.final_shader_read()` alive and pass its pointer as `request.shader` with
the matching handle. To cache or export a selection, copy
`task.final_shader_owner()` or the corresponding `owned_shader_usages` entry.
Looking up the handle again could select a later import.

The public variant UUID stays stable across source revisions. A variant
assembled for a superseded source receives a separate runtime identity so
that a delayed frame cannot replace the current publication. Device-specific
resource bindings live in `MaterialPipelineShaderBinding::resolved_shader`
and remain owned by the render context while it uses the layout.

## Texture lifetime

The material phase owns texture records. At emission the collection selects
the current texture publication for each bound slot, resolving any cold
declaration before accepting the item. Repeated slots for the same handle
select one version. If a producer supplies an existing capture, the receiving
collection retains the supplied versions and stores its own table.

`item.material_textures` indexes the same slots as `item.material_phase`.
Keep the collection alive through submission. The encoder receives this
table in its draw request. Image upload and sampler creation both read the
selected publication, even after reimport. A sampler-only edit can reuse
the device image. Static batching still separates draws with different
sample states, while geometry can be reused across frames. Cache entries
for GUI canvas draws own their texture reads until the draw list expires.

Direct passes use `MaterialPhaseTextureReads` and pass its `captured()`
table to `prepare_material_pipeline_resources`. Keep that owner alive until
the last draw using the phase has been recorded. A surface bake uses one
selection for all batches. If a required image or sampler cannot be bound,
preparation fails and the caller skips the draw.

World quads similarly capture `payload.world_quad.texture`. A tile cache
stores only a weak handle and the sink selects the image for each frame.
Render target sources use the device images selected by the render target
context. Retaining those images preserves allocation identity. Their pixels
continue to change in render pass order.

## Shader planning migration boundary

Every encoder registration provides `plan_task_shader` explicitly. The
passthrough hook is reserved for item kinds whose draw shader is exactly the
pass candidate. Mesh selects static or skinned transforms, foliage assembles
its instanced variant, and line batches select their mode-specific variant and
enumerate auxiliary shaders such as tube caps.

The planner is the sole shader-selection boundary. It selects or assembles the
final shader and enumerates all shader usages from the typed item and the
pass-owned material-pipeline contract. `Drawable` only reports phase
participation and collects typed items; its C ABI has no shader override or
shader-usage callbacks. Backend draw behavior remains exclusively in the
encoder's `encode` callback.

Passes that build `RenderTask` records must not replace planning with item-kind
switches or a separate pass-semantic check. Color, shadow, geometry, normal, ID,
and depth-only paths all use the shared planner. Unsupported combinations
belong in the structured planning result; new compatibility dimensions belong
in the pass contract or an item-kind planner, not in per-pass boolean matrices.
