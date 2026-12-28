# UnknownPass lifecycle contract

`UnknownPass` is the degraded representation of a frame pass whose runtime type
is temporarily unavailable during module unload or pipeline deserialization.
It occupies the original pipeline slot.

## Preserved state

The placeholder keeps the following state.

- the original runtime type and inspect payload;
- the exact pipeline index and pass name;
- `enabled`, `passthrough`, viewport and debug-symbol state;
- reads, writes, in-place aliases, resource specs and internal symbols.

Execution is a no-op. The graph interface retains topology and diagnostics.
Consumers cannot rely on pixels from the missing pass.

## Module unload and restore

The frame-pass runtime facet has a prepare-unload callback. The engine replaces
all pipeline-owned instances with `UnknownPass` before unregistering the type.
If any original instances remain alive through external references, unload is
rejected. A live vtable may never outlive its module.

After a successful module load, placeholders whose `original_type` belongs to
that module are restored on unattached candidates using
`tc_inspect_deserialize_checked`. The pipeline slot is swapped only after the
entire payload is accepted. Schema drift or setter/conversion failure keeps the
placeholder and its original payload intact.

Frame-pass types are published through `FramePassTypeDescriptorBuilder`. The
runtime type, parent, pass factory and inspect schema become visible together;
a rejected descriptor leaves none of those facets registered. Bootstrap owns
the ordering. It registers the abstract `CxxFramePass` root before
`UnknownPass` and all concrete built-ins. Module unload removes the complete
runtime descriptor, while the prepare-unload callback performs the placeholder
conversion described above.

## Persistence and editor behavior

Pipeline serialization writes the original pass envelope.
The private `_unknown_graph` section carries the preserved graph contract so a
save/load cycle remains useful even while the module is absent. Deserializing an
unregistered pass type creates a placeholder instead of dropping the node or
failing the whole pipeline.

Python `TcPassRef` exposes `is_placeholder` and `original_type`. Framegraph
debugger output reports both the actual placeholder type and the unavailable
original type. The registry viewer labels degraded nodes explicitly.

[Replacement and restoration](../src/unknown_pass_ops.cpp) ·
[Lifecycle tests](../tests/test_unknown_pass.cpp) ·
[Python pipeline reader](../../../engine/termin-render/python/render_pipeline_bindings.cpp) ·
[TcPassRef](../../../engine/termin-render/python/tc_pass_bindings.cpp)
