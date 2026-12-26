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

`MeshComponent` различает геометрию из каталога и геометрию, созданную поставщиком.

- `set_mesh()` публикует сериализуемую ссылку на меш.
- `set_generated_mesh()` публикует временный меш. При загрузке сцены его
  восстанавливает компонент-поставщик.
- После публикации новой версии геометрии под прежним дескриптором
  поставщик вызывает `notify_mesh_changed()`. При ошибке публикации
  остаётся прежняя версия, и уведомлять потребителей не требуется.

Явный вызов этих методов увеличивает `mesh_revision` и отправляет scene-local событие
`termin.mesh_component.changed`. Потребители CPU geometry, включая
`ColliderComponent`, должны перестраивать производные данные по этому событию,
а не полагаться на порядок `on_added()` или опрашивать mesh каждый кадр.

## Морфы экземпляра

`morph_weights` задаёт исходные веса узла. Например, для меша с двумя
морфами можно присвоить `component.morph_weights = [0.75, 0.0]`. Вернуть
веса самого меша можно пустым списком. Веса активной дорожки доступны
в `animated_morph_weights` до [смены клипа](../../../../docs/animation/player.md#morphs).

Для рисования компонент хранит отдельную версию деформированных вершин.
Она не заменяет `component.mesh` и не увеличивает `mesh_revision` при каждом
изменении выражения лица. Коллайдер и запросы к поверхности исходного
меша продолжают использовать исходную геометрию.
