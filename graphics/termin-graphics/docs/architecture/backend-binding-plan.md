# tgfx2 Backend Binding Plan

The [shader resource contract](shader-resource-contracts.md) supplies logical
names and scopes. [RenderContext2](../../include/tgfx2/render_context.hpp)
binds values by name or by resolved resource record. The
[binding plan](../../include/tgfx2/backend_binding_plan.hpp) maps each
resource to a location for one backend.

```text
shader semantic resources
  -> BackendBindingPlan
  -> BoundResourceSetDesc
  -> backend-native command execution
```

Общими между backend-ами остаются только semantic resource facts:

- resource name;
- kind: constant buffer, texture, sampler, storage buffer, storage texture;
- scope: frame, pass, material, draw, transient, unscoped;
- stage mask;
- resource size / array count where known.

Backend placement не является одним общим numeric slot. Placement хранится в
`BackendBindingPlanEntry::placement` как backend-specific payload:

- Vulkan: descriptor set, descriptor binding, descriptor kind;
- D3D11: register class `b/t/s/u` and register index;
- OpenGL: UBO/SSBO/image binding point or texture/sampler unit.

Backend command lists must not infer placement from resource names. They consume
the placement payload selected for their backend.

## Public Types

`BackendBindingPlan` is built from shader metadata for one active backend. Each
entry contains:

- `ShaderResourceKey resource`;
- `stage_mask`;
- `array_count`;
- `size`;
- `BackendPlacement placement`.

`BoundResourceSetDesc` is the backend boundary for migrated paths. It contains:

- `resource_layout_token`: the current pipeline resource layout identity;
- `groups` plus `group_count`: a non-owning contiguous range of
  scope-preserving `BoundResourceGroupView` packets for frame/pass/material/
  draw/transient bindings.

Each `BoundResourceGroupView` contains:

- `scope`: the shader resource scope preserved to the backend boundary;
- `dirty`: whether this scope changed since the last emitted resource set for
  the current pass/pipeline;
- `bindings` plus `binding_count`: a non-owning range of resolved bindings.

Both view packet types are standard-layout and trivially-copyable. The view is
valid for `create_bound_resource_set()` only. Backends that defer consumption
(OpenGL/D3D11) copy it into backend-local storage; Vulkan resolves descriptor
writes immediately.

`BoundResourceValue` contains only values:

- buffer / texture / sampler handles;
- offset / range;
- array element.

It must not carry backend placement. Placement is always read from the matching
`BackendBindingPlanEntry`.

## Backend Responsibilities

### Vulkan

The [Vulkan pipeline implementation](../../src/tgfx2/vulkan/vulkan_pipeline_resource_sets.cpp)
merges reflected stage bindings and caches a descriptor set layout and
pipeline layout. A stage conflict in descriptor type or array size prevents
creation. A pipeline without resources can omit its descriptor set layout.

Vulkan maps `resource_layout_token` to the pipeline's descriptor set layout
internals. `VulkanRenderDevice::create_bound_resource_set()` resolves each
binding through `placement.vulkan` and writes descriptors from the corresponding
`BoundResourceValue`.

Rules:

- descriptor set is currently restricted to `0`;
- descriptor binding comes from `placement.vulkan.binding`;
- descriptor kind must match the reflected descriptor layout;
- dynamic UBO offsets are emitted through `VkResourceSetResource`, not baked into
  descriptor identity.
- Vulkan consumes all groups, including clean groups, because descriptor set
  creation still needs a complete descriptor state.

### D3D11

D3D11 has no descriptor sets. `D3D11CommandList::bind_resource_set()` applies
`placement.d3d11` directly:

- `b#`: constant buffers;
- `t#`: shader resource views;
- `s#`: samplers;
- `u#`: UAV/storage resources when supported.

For combined textures the optional sidecar field `d3d11.sampler_register_index`
sets the base `s` register independently of the base `t` register. A null
field marks a texture with a separate sampler and binds only its SRV.
Sidecars that omit the field use the texture register index for both. Array elements advance
both indices unless `scalar_sampler_for_texture_array` is set. In that case
all texture elements share the base sampler.

Stage visibility comes from the plan entry's stage mask.
Clean groups are skipped so unchanged scopes do not rebind native D3D11 slots.

### OpenGL

OpenGL has no descriptor sets. `OpenGLCommandList::bind_resource_set()` applies
`placement.opengl` directly:

- UBO/SSBO/image binding points;
- texture units;
- sampler units.

The current transitional OpenGL texture-unit ranges are scope-first and
non-overlapping: frame `0..3`, material `4..19`, pass `20..27`, draw `28..31`,
and transient `32..47`. The material range intentionally covers
`TC_MATERIAL_MAX_TEXTURES` so generated PBR-style material shaders do not
overflow into pass or transient texture units.

Image bindings currently log unsupported diagnostics unless implemented by a
specific path.
Clean groups are skipped so unchanged scopes do not rebind native OpenGL slots.

## RenderContext2 Responsibilities

`RenderContext2` resolves symbolic resources through the active shader layout:

```text
resource name -> BackendBindingPlanEntry -> BoundResourceValue
```

It then calls `IRenderDevice::create_bound_resource_set()`. Migrated symbolic
paths must not construct backend placement themselves and must not rely on
caller-authored descriptor set/binding numbers.

Pending symbolic resources are bucketed by shader scope and emitted as
`BoundResourceGroupView` entries. Backends therefore receive scope information
without inferring it from names or numeric slots.
`RenderContext2` tracks dirty scopes separately from desired binding state and
marks all scopes dirty when pass or pipeline resource layout changes.
Repeated symbolic binds with the same resolved value do not dirty the scope or
recreate the current resource set.

Numeric runtime binding has been retired. Uniforms, storage buffers, textures,
and samplers enter `RenderContext2` through semantic names or resolved
`tc_shader_resource_binding` records. `BoundResourceSetDesc` is the only public
resource-set creation contract; backend numeric placement is always supplied by
`BackendBindingPlan` rather than authored by the caller.

## Validation

`build_backend_binding_plan()` validates resource metadata before command
execution:

- empty names, invalid kinds, and empty stage masks are rejected;
- duplicate semantic names with incompatible kind/scope are rejected;
- D3D11 missing placement, register-class mismatch, and stage/register conflicts
  are rejected;
- OpenGL binding point / texture unit conflicts are rejected;
- Vulkan non-zero descriptor sets and duplicate `(set,binding)` conflicts are
  rejected.

Backends also validate at resource-set creation time where layout information is
required. For example, Vulkan rejects wrong backend placement kind,
descriptor-kind mismatch, value-kind mismatch, missing layout binding, and
unsupported descriptor sets.

[Plan validation](../../src/tgfx2/backend_binding_plan.cpp) ·
[Context tests](../../tests/test_render_context2.cpp) ·
[Shader layout tests](../../tests/tests_shader_resource_layout.cpp)
