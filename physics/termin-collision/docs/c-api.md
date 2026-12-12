# Снимок контактов в C

У каждого мира есть последний набор контактов, рассчитанный через
интерфейс C. Его можно читать по индексу или сразу получить указатель
на весь массив. В обоих случаях память принадлежит миру. Срок её
жизни особенно важен, когда в одном процессе открыто несколько сцен.

## Что обновляет снимок

| Вызов из `<physics/tc_collision.h>` | Действие |
| --- | --- |
| `tc_scene_collision_update(scene)` | Обновляет границы зарегистрированных форм, если мир уже создан. Прежний снимок сохраняется. |
| `tc_scene_detect_collisions(scene, &count)` | Вычисляет пары, заменяет снимок, возвращает начало массива. При пустом результате возвращает `NULL`, счётчик равен нулю. |
| `tc_scene_has_collisions(scene)` | Также проводит поиск и заменяет снимок. Возвращает 1 или 0. |
| `tc_scene_collision_count(scene)` | Читает число пар в последнем снимке. До первого расчёта и для недействительной сцены возвращает 0. |
| `tc_scene_get_collision(scene, index)` | Читает одну пару. Возвращает `NULL`, если снимка или такого индекса нет. |

Пример принимает сцену с уже зарегистрированными формами и печатает
знаковый зазор и координату X середины каждого контакта.

```c
#include <physics/tc_collision.h>
#include <stdio.h>

void print_contacts(tc_scene_handle scene) {
    tc_scene_collision_update(scene);
    size_t n = 0;
    const tc_contact_manifold *pairs = tc_scene_detect_collisions(scene, &n);
    for (size_t i = 0; i < n; ++i) {
        const tc_contact_manifold *pair = &pairs[i];
        for (int j = 0; j < pair->point_count; ++j) {
            const tc_contact_point *point = &pair->points[j];
            printf("%.2f %.2f\n", point->penetration, point->position[0]);
        }
    }
}
```

При [двух сферах](contacts.md) с центрами в 0 и 1,5 печатается
одна строка `-0.50 0.75`. Для двух соприкасающихся без проникновения
сфер строк не будет.

## Два зала

В первом зале сферы пересекаются, второй пуст. Сразу после поиска
в первом зале счётчики равны 1 и 0. Вызов `tc_scene_has_collisions`
для второго зала оставит их равными 1 и 0. По указателю на первую
пару по-прежнему можно прочитать −0,5.

Если теперь раздвинуть сферы в первом зале и обновить границы,
старый счётчик всё ещё равен 1. Как только в этом же зале снова
вызван `tc_scene_has_collisions`, счётчик становится нулевым.
Старый указатель использовать уже нельзя. Его также нельзя
использовать после перепривязки мира, его замены и закрытия сцены.
Новая сцена в том же слоте получает другое поколение и начинает
без снимка.

`tc_collision_world_detect_contacts` обращается к тому же хранилищу
через указатель на мир. Вызовы обычного геометрического
`CollisionWorld::detect_contacts()` в C++ и `world.detect_contacts()`
в Python создают свои результаты, сохраняя снимок C нетронутым.
Если данные нужно передать другому владельцу, скопируйте их
до следующего расчёта. Освобождать массив самостоятельно нельзя.

## Поля записи

`tc_contact_manifold` представляет одну пару. `entity_a` и `entity_b`
имеют тип `tc_entity_id` и относятся к пулу этой сцены. У отдельной
формы без владельца соответствующий идентификатор недействителен.
`normal[3]` направлена от A к B. В массиве `points[4]` заполнены
первые `point_count` элементов.

У каждого `tc_contact_point` поле `position[3]` содержит середину
отрезка между двумя мировыми точками. `penetration` содержит
`signed_gap`, поэтому при проникновении значение **отрицательное**.
Две исходные точки и номера геометрических признаков доступны
в [более полной записи C++](cpp-api.md).

## Мир и режим поиска

`tc_scene_collision_set_broad_phase_mode` принимает
`TC_COLLISION_BROAD_PHASE_BVH` или `TC_COLLISION_BROAD_PHASE_NAIVE`.
Для неизвестного значения выбирается BVH. Чтение через
`tc_scene_collision_get_broad_phase_mode` также даёт BVH, если сцена
или мир недоступны. Выбор режима относится к следующему расчёту.

При штатном запуске движок регистрирует тип расширения через
`termin_collision_runtime_init`. В собственном хосте регистрация
требует готового реестра расширений сцен. Ей соответствует
`termin_collision_runtime_shutdown`. Вызовы не освобождают созданные
пользователем сцены.

В [`physics/tc_collision_world.h`](https://github.com/mirmik/termin/blob/master/physics/termin-collision/include/physics/tc_collision_world.h)
`tc_collision_world_get_scene` читает уже существующий мир,
`tc_collision_world_ensure_scene` может создать его.
`tc_collision_world_set_scene` при успехе передаёт мир расширению и
освобождает предыдущий, если указан другой указатель. У одного
экземпляра должен быть один владелец. Результат `get` или `ensure`
нельзя освобождать как отдельно созданный мир.

[Заголовок C](https://github.com/mirmik/termin/blob/master/physics/termin-collision/include/physics/tc_collision.h)
· [Преобразование точек](https://github.com/mirmik/termin/blob/master/physics/termin-collision/src/termin/collision/collision_world_c.cpp)
· [Проверка двух сцен](https://github.com/mirmik/termin/blob/master/physics/termin-collision/tests/tests_collision.cpp)
