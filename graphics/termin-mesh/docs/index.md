# termin-mesh

Пакет хранит геометрию, управляет нативными ресурсами `tc_mesh`
и выполняет запросы к поверхности. Описание интерфейсов, примеры
и правила пересчёта координат приведены в статье
[Меш, поверхность и экземпляр](../../../docs/assets/meshes.md).
В Python используется `termin.mesh`. Имя `tmesh` встречается в CMake.

## Основные области

* [Публичные типы и реестры](../include/tgfx/).
* [Геометрия и обработка запросов](../src/resources/tc_mesh.c).
* [Биндинг](../python/bindings/mesh_bindings.cpp) и [пакет Python](../python/termin/mesh/).
* [Тесты](../tests/).

[Компонент сцены](../../../engine/termin-components/termin-components-mesh/docs/index.md)
и [файловые адаптеры](../../../engine/termin-default-assets/docs/index.md)
живут отдельно. Для геометрических запросов они не нужны.

## Владение записью и чтение геометрии

[Контракт реестра и пример C](../../../docs/canonical-c-layer-resource-storage.md#resource-versions)
описывают сильную ссылку, псевдонимы UUID и удержание одной версии.
Для C++ используйте `TcMesh::adopt` с результатом объявления, обычный
конструктор с результатом поиска и `TcMeshRead` для чтения буферов.
Операции `get` и `get_loaded` у `TcMesh` удалены. Замена данных происходит
через `tc_mesh_data_builder_commit` с ожидаемой версией. Указатели на поля
`tc_mesh` действительны, пока жив соответствующий `TcMeshRead`.

Без заданного UUID фабрики `from_mesh3` и `from_interleaved` учитывают
в автоматически созданном ключе байты буферов, разметку атрибутов,
режим рисования, секции, дельты и начальные веса морфов. Для постоянной
идентичности ассета передавайте UUID явно.
Функция `tc_mesh_compute_uuid` по-прежнему хеширует только сырые буферы.

Для морфов вызовите `tc_mesh_data_builder_allocate_morphs` после выделения
геометрии. Для каждой цели хранится по одной дельте позиции и нормали на
вершину. Индекс элемента равен `target * vertex_count + vertex`. Начальные
веса меша и все дельты при выделении равны нулю. Версия геометрии владеет
этими массивами. Текущие веса экземпляра в неё не записываются.

В Python фабрики `TcMesh.from_interleaved`, `TcMesh.from_interleaved_with_submeshes`
и `TcMeshDraft.from_interleaved` принимают необязательные аргументы
`morph_positions`, `morph_normals` формы `(targets, vertex_count, 3)` и
`morph_weights` формы `(targets,)` с числами `float32`. Через `mesh.mesh`
одноимённые свойства возвращают массивы NumPy только для чтения или
`None`, когда `morph_target_count == 0`.

## Публичный API

Для существующего `mesh` типа `TcMesh` в Python

```python
from termin.geombase import Ray3, Vec3

hit = mesh.raycast(
    Ray3(Vec3(0.25, 0.25, 1.0), Vec3.down()),
    min_distance=0.0,
    max_distance=100.0,
)
if hit is not None:
    print(hit.distance, hit.position, hit.normal)
```

`TcMesh.raycast(ray, min_distance=0.0, max_distance=1_000_000.0)` принимает
канонический `Ray3` и возвращает read-only `TcMeshRayHit` либо `None`. Поля
результата: `distance`, `position`, `normal`, `barycentric`,
`triangle_index` и `indices`; геометрические поля представлены `Vec3`.
Диапазон расстояний замкнутый и может включать отрицательные значения.
На packed-float границе его нижняя и верхняя границы округляются внутрь,
поэтому возвращённый hit никогда не выходит за исходный double-интервал;
интервал без представимых float-расстояний возвращает `None`.

В отличие от `RayTriangleHit.ray_parameter`, `TcMeshRayHit.distance` — это
знаковое метрическое расстояние в локальных координатах mesh вдоль
нормализованного направления. Модуль `ray.direction` не влияет на результат:
для ненормализованного направления позиция равна
`ray.origin + ray.direction.try_normalized() * hit.distance`, а не
`ray.point_at(hit.distance)`. Нефинитные, вырожденные и не представимые в
packed float boundary лучи или диапазоны отклоняются с `None`.

Прежняя плоская форма
`raycast(origin_tuple, direction_tuple, t_min, t_max)` удалена. Миграция
выполняется явно: координаты собираются в `Vec3`, пара значений — в `Ray3`, а
границы передаются как `min_distance` и `max_distance`.

Surface-edge queries также используют типизированную границу:

```python
edge = mesh.find_surface_edge(
    start_triangle=triangle_index,
    point=local_point,
    normal=local_normal,
)
if edge is not None:
    print(edge.point, edge.indices, edge.distance, edge.side)
```

`TcMesh.find_surface_edge(...)`, `TcMesh.find_surface_edge_aligned(...)` и
`TcMesh.find_nearest_surface_edge(...)` возвращают read-only
`TcMeshSurfaceEdgeHit` либо `None`. Его `point` представлен `Vec3`, `indices`
— фиксированным `tuple[int, int]`, а `distance` и `side` — соответственно
`float` и `int`. Тип доступен в `termin.mesh`.

`point` и diagonal `metric` проходят проверяемое преобразование в packed
float. Направления `normal`, `up` и `edge_direction` сначала нормализуются в
double, поэтому их исходный модуль не влияет на запрос: как очень маленькие,
так и очень большие конечные ненулевые направления пересекают float-границу
уже нормализованными. Нефинитные и непредставимые значения, вырожденные
направления, а также переполнение или underflow произведения packed value на
metric отклоняются с `None`; ошибка при этом записывается в лог. Опциональные
`up` и `metric` сохраняют defaults `Vec3.up()` и unit metric. Каждая
компонента явного metric должна быть не меньше `1e-8`, а
`max_angle_degrees` — конечным double-значением в диапазоне `[0, 90]` до
преобразования во float; само значение порога при этом никогда не округляется
вверх. Последующее вычисление косинуса и сравнение направлений выполняются уже
в packed-float арифметике. Остальные значения отклоняются с `None`.

Diagonal metric преобразует точки и касательные направления покомпонентным
умножением. Нормаль является ковектором и преобразуется inverse-transpose —
для положительной diagonal metric это покомпонентное деление. Поэтому
анизотропный metric сохраняет связность копланарных наклонных треугольников;
entity-адаптер передаёт обычную mesh-local нормаль и не кодирует поправку на
внутреннюю реализацию запроса.

Смежность геометрических рёбер строится локально для каждого запроса в dense
массиве с hash index. Индекс сравнивает обе quantized endpoint triples целиком
и сохраняет welding раздельных вершин на совпадающей геометрии. При загрузке
таблицы не больше половины её ёмкости построение и поиск имеют ожидаемую
сложность O(T); обход поверхности и поиск ближайшего треугольника также O(T).
Порядок рёбер и прежняя семантика первых двух соседей non-manifold edge
сохраняются. Версионного кэша на mesh нет; память освобождается после запроса,
а ошибки размера или выделения памяти логируются без публикации partial hit.

Прежний dict-результат удалён без fallback. Миграция выполняется прямой
заменой `edge["point"]`, `edge["indices"]`, `edge["distance"]` и
`edge["side"]` на одноимённые атрибуты.

C/C++ API публикуется через installed headers из `include/`.

В [termin-graphics](../../termin-graphics/) находятся текстуры и код передачи геометрии на конкретное устройство.

Compatibility status:
- Domain compatibility re-exports `termin.mesh.asset`,
  `termin.mesh.mesh_asset`, `termin.mesh.asset_plugin`,
  `termin.mesh.mesh_plugin`, `termin.mesh.mesh_spec`,
  `termin.mesh.obj_loader`, and `termin.mesh.stl_loader` were removed. Use
  `termin.default_assets.mesh.*` directly.
- App compatibility modules `termin.assets.mesh_asset`,
  `termin.assets.mesh_plugin`, `termin.loaders.mesh_spec`,
  `termin.loaders.obj_loader`, and `termin.loaders.stl_loader` were removed on
  2026-06-18/2026-06-19. Use
  `termin.default_assets.mesh.mesh_spec`,
  `termin.default_assets.mesh.asset_plugin`,
  `termin.default_assets.mesh.obj_loader`, and
  `termin.default_assets.mesh.stl_loader` directly.
