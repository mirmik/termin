# termin-components-voxels

Пакет `termin_voxel_components` связывает данные
[termin-voxels](../../../termin-voxels/docs/index.md) со сценой.

* [VoxelizerComponent](../python/termin_voxel_components/voxelizer_component.py)
  строит сетку из геометрии владельца и по выбору его потомков.
  [Координаты и режимы](https://mirmik.github.io/termin/geometry/voxelize/) определяют содержимое
  результата, [действия инспектора](../python/termin_voxel_components/voxelizer_actions.py)
  отвечают за запись `.voxels` и построение полигонов по зарегистрированной
  сетке с нормалями.
* [VoxelDisplayComponent](https://mirmik.github.io/termin/geometry/voxel-display/) рисует ресурс
  `TcVoxelGrid`. Уровень и ось сечения передаются во фрагментную
  программу. Меш меняется с версией сетки.
* [VoxelGridComponent](../python/termin_voxel_components/component.py)
  хранит временную сетку и поручает перестроение её геометрии
  `VoxelVisualizer`. Временный меш виден в фазе `editor`. При наличии
  меша на самой сущности визуализатор создаёт отдельного потомка.

Направление зависимости зафиксировано в
[тесте импорта](../tests/test_navmesh_integration_boundary.py).
Построитель полигонов и геометрия контуров `termin.navmesh.ribbon_geometry`
приходят из `termin-navmesh`. Общие параметры выбора меша, вершины
кубиков и создание меша с цветом вершины принадлежат `termin-voxels`.
[Сквозные тесты](../tests/test_voxelizer_geometry.py) проверяют готовые
файлы, системы отсчёта и регистрацию навигационной сетки.
