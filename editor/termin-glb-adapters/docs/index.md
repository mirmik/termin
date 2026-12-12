# termin-glb-adapters

[Регистрация модели, создание экземпляров и ограничения повторного импорта](../../../docs/assets/glb.md)

Termin-owned integration for the portable `termin-glb` domain.

The distribution owns:

- `GLBAsset` and asset discovery/runtime plugins;
- `Entity`, render-component and material instantiation;
- serialized scene animation repair.

It depends on `termin-assets`, scene/ECS and component packages. None of these
dependencies are part of the portable `termin-glb` wheel.

GLB mesh names are read as Unicode. If an older `.glb.meta` contains both the
decoded name and its escaped spelling, Termin keeps the UUID of the decoded
entry and saves the older UUID in `resources.mesh_aliases`. Both UUIDs resolve
to the same mesh, so saved scenes continue to load and new references use the
canonical UUID.
