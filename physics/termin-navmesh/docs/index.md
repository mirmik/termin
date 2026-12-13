# Навигация

В `termin-navmesh` живут два способа представить доступную для движения
поверхность. По расширению `.navmesh` их не различить. Сначала стоит
посмотреть, чем собран ресурс и какой объект ищет путь.

| | Recast и Detour | Полигоны Python |
| --- | --- | --- |
| Источник | [`RecastNavMeshBuilderComponent`](https://mirmik.github.io/termin/navigation/bake/) | [`NavMeshBuilderComponent`, `PolygonBuilder`](https://mirmik.github.io/termin/navigation/python/) |
| Данные | [Тайл Detour в `termin.detour_navmesh`](https://mirmik.github.io/termin/navigation/asset/), ссылка `TcNavMesh` | `NavMesh` со списком `NavPolygon` |
| Точка входа | [`PathfindingWorld.ensure_scene(scene)`](https://mirmik.github.io/termin/navigation/path/) | `PathfindingWorldComponent` на сущности |
| Результат | Мировые точки, опоры и признаки полноты | Список точек для `NavMeshAgentComponent` или `None` |

## Устройство пакета

* `termin_navmesh` содержит реестр ресурсов C и дескриптор
  [`TcNavMesh`](../include/termin/navmesh/tc_navmesh_handle.hpp).
  Загрузкой файлов проекта занимается
  [`termin-default-assets`](../../../engine/termin-default-assets/python/termin/default_assets/navmesh/asset.py).
  В Python для ссылки достаточно `from termin.navmesh import TcNavMesh`.
* `termin_navmesh_components` собирает построение сетки, запросы
  и компоненты сцены. Для одной площадки есть
  [`DetourQuerySession`](https://mirmik.github.io/termin/navigation/detour/). По сцене в целом
  маршрут ищется в [графе поверхностей](https://mirmik.github.io/termin/navigation/seams/).
  Подробности численных методов и ограничений приведены в
  [технической записке о швах](stitched-surfaces.md).
* [`_navmesh_native`](../python/bindings/navmesh_module.cpp) даёт доступ
  к этим объектам из Python. Верхний [импорт `termin.navmesh`](../python/termin/navmesh/__init__.py)
  ленивый. Модули с [типами данных](../python/termin/navmesh/types.py)
  и [алгоритмами построения полигонов](../python/termin/navmesh/ALGORITHM.md)
  можно использовать независимо от запроса нативных классов.
* [`build_line_ribbon`](../python/termin/navmesh/ribbon_geometry.py)
  строит ленту вдоль отладочного контура. Компоненты вокселей могут
  использовать её без обратной зависимости навигации от этих компонентов.

[Две половины моста](https://mirmik.github.io/termin/navigation/drawbridge/) показывают, как из
одного файла получаются две поверхности, где заканчивается частичный
путь и почему на прямом отрезке иногда пять точек.

На [плане пристаней](https://mirmik.github.io/termin/districts/physics/gangway/) показано,
почему у прямого луча и маршрута между двумя точками иногда разные
ответы даже внутри одного тайла.
