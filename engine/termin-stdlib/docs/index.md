# termin-stdlib

Termin standard library resources and deployment helpers.

This package owns the SDK stdlib resource tree distributed into projects under
`<project>/stdlib`. The tree includes standard materials, shader descriptors,
Slang modules, UI scripts, and render pipeline graphs.

Runtime/editor code should use `termin.stdlib.stdlib_root()` to locate the
installed resource root and `termin.stdlib.sync_stdlib()` to deploy resources
into a project. Other packages should not derive this path from the root
`termin` namespace package.

`pipelines/DeferredPrototype.pipeline` is available as `DeferredPrototype` in
the render target's pipeline selector. It combines single-sample deferred
lighting with forward opaque and transparent passes that share the G-buffer
depth.
