# termin-stdlib

Termin standard library resources and deployment helpers.

[Синхронизация проекта и источники ресурсов](../../../docs/assets/import.md) ·
[Интерфейс пакета](../python/termin/stdlib/__init__.py)

This package owns the SDK stdlib resource tree distributed into projects under
`<project>/stdlib`. The tree includes standard materials, shader descriptors,
Slang modules, UI scripts, and render pipeline graphs.

Runtime/editor code should use `termin.stdlib.stdlib_root()` to locate the
installed resource root and `termin.stdlib.sync_stdlib()` to deploy resources
into a project. Other packages should not derive this path from the root
`termin` namespace package.

`pipelines/DeferredPrototype.pipeline` is synchronized with its UUID sidecar
into the project's stdlib directory. The editor and source player discover it
through the pipeline asset loader. Package export uses the project copy when
present and can read the SDK stdlib source when building a clean checkout.
The graph combines single-sample deferred lighting with forward opaque and
transparent passes that share the G-buffer depth.
