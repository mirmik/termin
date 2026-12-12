# termin-voxels

Библиотека `termin_voxels` хранит [сетки и чанки](https://mirmik.github.io/termin/geometry/grid/),
выполняет пересечение треугольников с ячейками, заливку и разметку
поверхности. Ей же принадлежит нативный реестр ресурсов.
`termin.voxels._voxels_native` открывает эти интерфейсы в Python.

* В [ячейках и блоках](https://mirmik.github.io/termin/geometry/grid/) описаны индексация,
  границы и стоимость хранения `VoxelGrid`.
* [Вокселизация](https://mirmik.github.io/termin/geometry/voxelize/) сопоставляет методы сетки
  с функциями Python и режимами инспектора. На [срезах куба](https://mirmik.github.io/termin/geometry/slice/)
  видно отличие касания треугольника от границы залитого тела.
* [Файлы и ссылки](https://mirmik.github.io/termin/geometry/voxel-file/) описывают `VoxelPersistence`,
  `TcVoxelGrid` и срок жизни данных при повторной публикации. Имя
  `VoxelGridHandle` оставлено как синоним `TcVoxelGrid`.

Пакет устанавливает `termin.voxels`. Операции над готовыми массивами
вершин не зависят от редактора. Обход сущностей через `voxelize_scene`
дополнительно использует [поставщика треугольников](../../termin-components/termin-components-mesh/python/termin/mesh/components/triangle_source.py)
из `termin-components-mesh` в полном SDK.

Адаптер формата и загрузка по UUID находятся в
[termin.default_assets.voxels](../../termin-default-assets/python/termin/default_assets/voxels/asset_plugin.py).
Классы компонентов принадлежат [termin-components-voxels](../../termin-components/termin-components-voxels/docs/index.md).
Имена этих классов в `termin.voxels` разрешаются отложенно.
