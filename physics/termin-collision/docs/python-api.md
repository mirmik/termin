# Коллайдеры в Python

`termin.colliders` содержит формы, `termin.collision` — мир и его
результаты. Из двух модулей экспортируется имя `RayHit`, поэтому
при проверке типов удобнее указывать модуль явно.

## Создание и привязка

| Выражение | Результат |
| --- | --- |
| `BoxCollider(half_size, transform=None)` | Ящик с полуразмерами `Vec3`. `from_size` принимает полные размеры. |
| `SphereCollider(radius, transform=None)` | Сфера с заданным радиусом. |
| `CapsuleCollider(half_height, radius, transform=None)` | Капсула вдоль локальной Z. `from_total_height` принимает высоту вместе с закруглениями. |
| `AttachedCollider(primitive, transform)` | Связь геометрии с `GeneralTransform3`. Методы `collider()`, `transform()`, `world_transform()` дают примитив, привязку и рассчитанную мировую позу. |
| `UnionCollider([a, b])` | Группа форм. Есть `add`, `colliders()`, `clear()`. Список при чтении создаётся заново. |
| `CollisionWorld()` | Отдельный мир, которым владеет Python. |
| `CollisionWorld.from_scene(scene)` | Заимствованный мир сцены. При недействительном дескрипторе возможен `None`. |

У примитивов `transform` имеет тип `GeneralPose3` из `termin.geombase`.
Для повёрнутого ящика методы `get_axes_world()` и `get_corners_world()`
возвращают массивы NumPy размером 3 × 3 и 8 × 3. Изменение элементов
таких массивов не поворачивает ящик.

В `ColliderType` есть `ConvexHull`, но конструктора `ConvexHullCollider`
в этих биндингах нет. Оболочку в сцене можно получить через
`ColliderComponent` из `termin.colliders.collider_component`.
[Размеры, привязка и ограничения смешанных пар](colliders.md).

## Запросы к миру

Форму регистрируют через `add` и исключают через `remove`. Доступны
`contains(collider)`, `size()`, `update_pose(collider)` и `update_all()`.
`set_broad_phase_mode(BroadPhaseMode.Naive)` меняет отбор пар,
`broad_phase_mode()` возвращает выбранный режим.

| Вызов | Результат |
| --- | --- |
| `shape.closest_to_ray(ray)` | `termin.colliders.RayHit` с `point_on_ray`, `point_on_collider`, `normal`, `distance`. |
| `shape.closest_to_collider(other)` | `ColliderHit` с `point_on_a`, `point_on_b`, `normal`, `distance` и `colliding()`. |
| `world.query_aabb(bounds)` | Список ссылок на кандидатов по `AABB`. |
| `world.raycast(ray)` | Список `termin.collision.RayHit` с `collider`, `point`, `normal`, `distance`. |
| `world.raycast_closest(ray)` | Один результат того же типа. При промахе `hit()` ложно. Маска слоёв в этой перегрузке Python недоступна. |
| `world.detect_contacts()` | Список `ContactPatch`. В `world.diagnostics` остаются ошибки текущего поиска. |

У обеих версий `RayHit` есть метод `hit()`.
Поля `valid`, `entity` и `collider_point` не входят в ответ мира.
Если нужно исключить собственную форму, как в
[`TeleportComponent`](https://github.com/mirmik/termin/blob/master/physics/termin-collision/python/termin/colliders/teleport_component.py),
у `AttachedCollider` можно сравнить `transform()` с `entity.transform`.
[Расстояния и нормали](rays.md) зависят от вида запроса.

## Две формы под одним лучом

Центр ближней сферы в нуле, дальней в четырёх единицах справа.
Регистрация одной группы даёт одно попадание, причём в данном
порядке частей первой оказывается дальняя сфера. Регистрация обеих
сфер даёт два попадания, уже отсортированные миром.

```python
from termin.colliders import SphereCollider, UnionCollider
from termin.collision import CollisionWorld
from termin.geombase import GeneralPose3, Quat, Ray3, Vec3

near = SphereCollider(1)
far = SphereCollider(1, GeneralPose3(Quat.identity(), Vec3(4, 0, 0)))
ray = Ray3(Vec3(-3, 0, 0), Vec3(1, 0, 0))

group = UnionCollider([far, near])
world = CollisionWorld()
world.add(group)
assert world.raycast_closest(ray).distance == 6

world.remove(group)
world.add(far)
world.add(near)
assert [hit.distance for hit in world.raycast(ray)] == [2, 6]
```

## Что остаётся после запроса

Биндинг `world.add` удерживает переданный Python-объект на время
жизни оболочки мира. Вызов `remove` исключает форму из поиска,
сам по себе он эту связь `keep_alive` не снимает. У отдельно
созданного `BVH` при `insert` такого удержания нет. Для него
потребуется своя коллекция живых форм. При передаче изменяемого
списка в `UnionCollider` также нужно сохранить сами элементы.

У компонентов сцены другие владельцы. Чтение `hit.collider`,
`patch.collider_a` или списка из `query_aabb` не передаёт Python
право распоряжаться памятью формы. Если компонент перестроил
коллайдер, удалён или уничтожена сцена, за новой ссылкой
придётся обратиться заново. До этого нужно сохранить необходимые
числа и идентичность сущности.

Списки `patch.points` и `world.diagnostics` преобразуются из
нативных контейнеров. Например, `patch.points.append(candidate)`
изменит временный список. Для замены набора у своей записи нужно
присвоить список полю целиком. Изменение возвращённой площадки
не меняет геометрию мира.

## Диагностика дерева

`world.bvh` даёт доступ к индексу. `empty()`, `root()`, `node_count()`,
`compute_height()` и `validate()` полезны для проверки его структуры.
`node_count()` учитывает и внутренние узлы.

* `query_aabb(bounds)` даёт список форм по расширенным границам.
* `query_ray(ray)` даёт тройки `(collider, t_min, t_max)` для границ.
* `query_all_pairs()` даёт пары кандидатов независимо от выбранного
  режима `world.detect_contacts()`.

У самостоятельного `BVH` есть `insert(collider, aabb)`,
`update(collider, new_aabb)` и `remove(collider)`. Обновлять индекс
мира через них напрямую рискованно, у мира есть ещё собственный
список форм. В этом случае достаточно методов самого
[`CollisionWorld`](collision-world.md).

[Биндинги форм](https://github.com/mirmik/termin/blob/master/physics/termin-collision/cpp/bindings/colliders_bindings.cpp)
· [Биндинги мира](https://github.com/mirmik/termin/blob/master/physics/termin-collision/cpp/bindings/collision_bindings.cpp)
