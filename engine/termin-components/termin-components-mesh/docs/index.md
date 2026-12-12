# termin-components-mesh

`MeshComponent` связывает геометрию с сущностью. Режимы публикации
и запросы в координатах сцены разобраны в
[статье о мешах](../../../../docs/assets/meshes.md).

## Основные области

* [Нативный компонент](../components/mesh_component.cpp) и [биндинг](../components/mesh_component_bindings.cpp).
* [Поставщики геометрии и поиск края](../python/termin/mesh/components/).
* [Геометрия](../../../../graphics/termin-mesh/docs/index.md) и [сцена](../../../termin-scene/docs/index.md).

## Публичный API

Импорт в Python — `from termin.mesh.components import MeshComponent`.
Процедурный и программный поставщики называются `ProceduralMeshComponent`
и `ScriptMeshComponent`. Для них описаны [структура документа](../../../../docs/geometry/procedural.md),
[выбор эскиза](../../../../docs/geometry/document.md) и [генерация при активации](../../../../docs/geometry/generators.md).

## Mesh publication contract

`MeshComponent` различает asset-backed и generated geometry:

- `set_mesh()` публикует обычную сериализуемую asset-ссылку;
- `set_generated_mesh()` публикует derived mesh, чей transient handle не
  сериализуется и должен быть восстановлен компонентом-провайдером;
- после изменения данных существующего `TcMesh` in-place провайдер обязан
  вызвать `notify_mesh_changed()`.

Явный вызов этих методов увеличивает `mesh_revision` и отправляет scene-local событие
`termin.mesh_component.changed`. Потребители CPU geometry, включая
`ColliderComponent`, должны перестраивать производные данные по этому событию,
а не полагаться на порядок `on_added()` или опрашивать mesh каждый кадр.
