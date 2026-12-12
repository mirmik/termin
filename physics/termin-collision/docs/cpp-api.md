# Интерфейс C++

`termin::colliders` описывает формы и парные запросы,
`termin::collision` отвечает за дерево, мир и контакты.
Для самостоятельного расчёта достаточно заголовка
`<termin/collision/collision.hpp>` и библиотеки `termin_collision`
из полного SDK.

## Две сферы без сцены

У пары из [статьи о контакте](contacts.md) зазор −0,5,
середина отрезка между поверхностями лежит на X = 0,75.
Программа выводит `-0.50 0.75`.

```cpp
#include <termin/collision/collision.hpp>
#include <cstdio>

int main() {
    using namespace termin;
    using namespace termin::colliders;
    SphereCollider left(1);
    SphereCollider right(1, GeneralPose3(Quat::identity(), Vec3(1.5, 0, 0)));
    collision::CollisionWorld world;
    world.add(&left);
    world.add(&right);

    const auto patches = world.detect_contacts();
    if (patches.size() != 1 || patches[0].points.size() != 1) {
        std::fprintf(stderr, "Expected one contact between two spheres\n");
        return 1;
    }
    const auto& point = patches[0].points[0];
    std::printf("%.2f %.2f\n", point.signed_gap, point.representative_point_world().x);
}
```

Здесь обе формы живут в стеке дольше мира. `add(Collider*)`
принимает заимствованный адрес. Если под формы отведён
`std::vector<SphereCollider>`, перераспределение памяти при росте
вектора сделает старые адреса непригодными. Один из вариантов для
такого набора — хранить в векторе `std::unique_ptr` и перед удалением
объекта вызывать `world.remove`.

Для `main.cpp` выше CMake находит зависимости через конфигурацию
установленного пакета. В `CMAKE_PREFIX_PATH` указывается корень SDK.

```cmake
cmake_minimum_required(VERSION 3.20)
project(contacts LANGUAGES CXX)
find_package(termin_collision CONFIG REQUIRED)
add_executable(contacts main.cpp)
target_compile_features(contacts PRIVATE cxx_std_20)
target_link_libraries(contacts PRIVATE termin_collision::termin_collision)
```

## Где искать операции

| Заголовок в `include/termin/` | Интерфейс |
| --- | --- |
| [`colliders/colliders.hpp`](https://github.com/mirmik/termin/blob/master/physics/termin-collision/include/termin/colliders/colliders.hpp) | Примитивы, `AttachedCollider`, `UnionCollider` и выбор алгоритма для пары. В заголовке собраны определения для взаимозависимых типов. |
| [`colliders/gjk.hpp`](https://github.com/mirmik/termin/blob/master/physics/termin-collision/include/termin/colliders/gjk.hpp) | `minkowski_support`, `gjk`, `epa`, `gjk_collide` для пары `ColliderPrimitive`. |
| [`collision/collision_world.hpp`](https://github.com/mirmik/termin/blob/master/physics/termin-collision/include/termin/collision/collision_world.hpp) | Регистрация, `update_pose`, `update_all`, выбор `BroadPhaseMode`, `query_aabb`, лучи и `detect_contacts`. |
| [`collision/contact_patch.hpp`](https://github.com/mirmik/termin/blob/master/physics/termin-collision/include/termin/collision/contact_patch.hpp) | `ContactPatch`, `ContactCandidate`, `reduce_contact_candidates`, `reduce_contact_patch`. |
| [`collision/bvh.hpp`](https://github.com/mirmik/termin/blob/master/physics/termin-collision/include/termin/collision/bvh.hpp) | `BVH` с обработчиками кандидатов, диагностикой дерева и управлением листьями. |

`world.colliders()`, `world.bvh()`, `world.diagnostics()` дают
константные ссылки на состояние мира. Для последовательной обработки
результатов `detect_contacts()`, `raycast()` и `query_aabb()` возвращают
векторы по значению. Указатели внутри них по-прежнему заимствованы.
После смены геометрии у компонента нужно заново получить форму.

## Ограничение луча по слою

`RaycastQuery{uint64_t{1} << 3}` выбирает слой с номером 3.
Пусть в мире сцены луч сначала встречает прикреплённый ящик на этом
слое, затем свободную сферу. До ящика две единицы, до сферы шесть.

| `layer_mask` | Число записей `raycast(ray, query)` | `raycast_closest(ray, query).distance` |
| --- | --- | --- |
| `0` | 1 | 6 |
| `1` | 1 | 6 |
| `8` | 2 | 2 |

Привязка `AttachedCollider(primitive, transform, entity_id)`
передаёт владельца в фильтр. Отдельная форма без владельца
проходит при любой маске. Предварительно позы должны попасть
в [индекс мира](collision-world.md).

## Геометрия и скорость

`Collider::point_velocity(p)` вычисляет
`linear_velocity + angular_velocity × (p − center())`.
Все векторы выражены в мировых осях. Это подсказка о скорости
в точке. Два поля коллайдера сами по себе не переносят его и не
добавляют инерции. У формы, центр которой не совпадает с центром
масс, важно привести линейную скорость именно к `center()`.
