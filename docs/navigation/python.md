# Сетки полигонов и агент Python

`NavMeshAgentComponent` берёт маршрут у `PathfindingWorldComponent`
в собственной сцене. Этот компонент ходит по сеткам `NavMesh`,
зарегистрированным из Python. У похожего по имени
[`PathfindingWorld`](path.md) другая модель данных. Он собирает
[тайлы Detour](asset.md) и швы между ними. Если в сцене есть только
`DetourPathfindingWorldComponent`, агент Python не найдёт своего
источника маршрутов.

## Как PolygonBuilder строит сетку из вокселей {#от-вокселей-до-треугольников}

`NavMeshBuilderComponent` получает меши сущности, строит
[воксельную сетку](../geometry/voxelize.md) и передаёт её
[`PolygonBuilder`](https://github.com/mirmik/termin/blob/master/physics/termin-navmesh/python/termin/navmesh/polygon_builder.py).
Если из маршрута пропала узкая перемычка, проверьте, на каком этапе
она исчезла.

1. [Отбор и рост областей](https://github.com/mirmik/termin/blob/master/physics/termin-navmesh/python/termin/navmesh/region_growing.py).
   `max_slope_cos` ограничивает допустимый наклон. Соседние поверхностные
   воксели с близкими нормалями объединяются в области.
   Затем крупные области могут поглотить часть соседних.
2. **Расстояние до края.** При `use_watershed` построитель делит
   области по полю расстояний. Само поле вычисляется и при выключенном
   делении. При положительном `agent_radius` построитель отбрасывает
   воксели, где от центра до края меньше радиуса агента. После этого
   он уточняет общие границы и пропускает области, в которых осталось
   меньше `min_region_voxels` вокселей.
3. **Контуры.** Для триангуляции `build()` использует общую карту
   меток и строит контуры по границам ячеек. Внешний контур и отверстия
   обходятся в разных направлениях. При положительном `contour_epsilon`
   алгоритм Дугласа — Пекера упрощает каждый контур отдельно.
4. [Триангуляция](https://github.com/mirmik/termin/blob/master/physics/termin-navmesh/python/termin/navmesh/triangulation.py).
   Отверстия соединяются с внешним контуром мостиками. Построитель
   отсекает уши полигона, затем возвращает вершины в 3D и объединяет
   дубли. Опция `use_delaunay_flip` меняет диагонали при уточнении
   триангуляции.

У полученной сетки `NavMesh` есть `origin`, `cell_size`
и список `polygons`. У `NavPolygon` — свои вершины, индексы
треугольников, нормаль и сведения о связях. Треугольник, который
целиком покрывает плоский пол, уже годится как самостоятельный
пример такой сетки.

```python
import numpy as np
from termin.navmesh import NavMesh, NavPolygon
from termin.navmesh.registry import NavMeshRegistry

polygon = NavPolygon(
    vertices=np.array([[0, 0, 0], [6, 0, 0], [0, 6, 0]], dtype=np.float32),
    triangles=np.array([[0, 1, 2]], dtype=np.int32),
    normal=np.array([0, 0, 1], dtype=np.float32),
)
registry = NavMeshRegistry.for_scene(scene)
registry.register("Human", NavMesh(polygons=[polygon]), floor)
```

Здесь `floor` — сущность этой сцены. Реестр хранит сетку вместе
с сущностью, чтобы переводить точки между её координатами и миром.
Ключ составляют тип агента и UUID источника. Повторный `register`
заменяет запись и увеличивает `revision`. `get_all("Human")`
возвращает пары сетка–сущность, `unregister("Human", floor.uuid)`
снимает одну регистрацию. Для обычного источника этими записями
занимается сам компонент построения.

## Запрос и движение

`PathfindingWorldComponent` собирает граф при обращении. Он сверяет
экземпляр реестра, его ревизию и выбранное `agent_type_name`.
Появление нового источника после первого запроса приводит к перестройке
при следующем. `find_path(start, end)` принимает массивы мировых
координат и возвращает список точек либо `None`. Внутри региона
прямой проход при включённом `skip_astar_if_los` может завершить
поиск до запуска A*. Если для перехода в координаты региона нет
корректного обратного преобразования, запрос к нему пропускается
с диагностикой.

`NavMeshAgentComponent.set_destination(target)` ищет путь от текущей
мировой позиции и возвращает признак успеха. При `click_to_move`
нажатие левой кнопки даёт луч от [области вывода](../render/viewports.md).
Метод `world.raycast(ray)` возвращает точку, расстояние, номер региона
и номер треугольника либо `None`. Найденная точка становится целью.

`current_waypoint` указывает следующую точку. За одно обновление
агент проходит не более `speed · dt` и не дальше этой точки.
Если в начале обновления до неё уже меньше `stopping_distance`,
агент продвигает индекс и завершает обновление. Остаток времени
в следующий отрезок не переносится. `stop()` очищает путь и цель.

Скорость задана в мировых единицах. Сдвинем пол из примера на десять
метров по X и растянем вдоль X вдвое. Его дочерняя сущность в локальном
положении `(0.5, 1, 0)` начинает на мировой координате 11. При скорости
4 м/с за четверть секунды движения к точке `(15, 1, 0)` она окажется
на мировой координате 12. У родителя это `x = 1`. Перевод выполняет
[запись мировой позиции](https://mirmik.github.io/termin/termin-scene/transforms/).

## Что восстанавливается из файла

`NavMeshPersistence.save` и `load` из `termin.navmesh.persistence`
работают с JSON, у которого есть `polygons` и версия `"1.0"`.
Помимо основной геометрии в нём могут храниться координаты вокселей,
контур и отверстия. Методы `to_bytes` и `from_bytes` работают
с двоичным форматом `TNAV`. В нём сохраняются геометрия треугольников,
нормали и соседи, а вспомогательных контуров и воксельных координат
нет. Эту форму использует сборщик для сгенерированного артефакта.
Для [сессии Detour](detour.md) требуются байты собственного тайла.

[Области](https://github.com/mirmik/termin/blob/master/physics/termin-navmesh/python/termin/navmesh/polygon_builder.py) ·
[Реестр](https://github.com/mirmik/termin/blob/master/physics/termin-navmesh/python/termin/navmesh/registry.py) ·
[Мир](https://github.com/mirmik/termin/blob/master/physics/termin-navmesh/python/termin/navmesh/pathfinding_world_component.py) ·
[Агент](https://github.com/mirmik/termin/blob/master/physics/termin-navmesh/python/termin/navmesh/agent_component.py) ·
[Форматы](https://github.com/mirmik/termin/blob/master/physics/termin-navmesh/python/termin/navmesh/persistence.py) ·
[Проверки на сцене](https://github.com/mirmik/termin/blob/master/physics/termin-navmesh/tests/test_pathfinding_world_extension.py)
