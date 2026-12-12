# Интерфейсы сцены

В C вызывающий код видит дескрипторы, указатели и функции над ними.
В C++ ссылка на сцену называется `termin::TcSceneRef`, а в Python
тот же класс опубликован как `termin.scene.TcScene`. Копии ссылки
обращаются к одному содержимому. Для получения независимых узлов
используют [клонирование или загрузку](handles.md).

## Сцена и пул

В таблице `s` — живая сцена, `p` — её пул в C, `id` — идентификатор
в этом пуле. Названия методов Python и C++ совпадают, если отдельно
не указано различие.

| Операция | C | C++ и Python |
| --- | --- | --- |
| Создать сцену | `tc_scene_new_named(name)` | `TcSceneRef::create(name, uuid)`, `TcScene.create(name, uuid)` |
| Проверить срок жизни | `tc_scene_alive(s)` | `s.is_alive()` |
| Создать корень | `tc_entity_pool_alloc(p, name)` | `s.create_entity(name)` |
| Найти узел по UUID | `tc_entity_pool_find_by_uuid(p, uuid)` | `s.get_entity(uuid)` |
| Найти узел по имени | `tc_scene_find_entity_by_name(s, name)` | `s.find_entity_by_name(name)` |
| Получить корни в порядке дерева | `tc_entity_pool_root_count(p)`, `tc_entity_pool_root_at(p, i)` | `s.get_root_entities()`, в Python также `s.root_entities` |
| Получить число всех узлов | `tc_scene_entity_count(s)` | `s.entity_count()` |
| Удалить один узел | `tc_entity_pool_free(p, id)` | `s.remove_entity(e)`, в Python также `s.remove(e)` |
| Завершить жизнь сцены | `tc_scene_free(s)` | `s.destroy()` |

`tc_scene_entity_pool(s)` возвращает указатель на пул для работы
в пределах жизни сцены. `tc_scene_entity_pool_handle(s)` даёт его
дескриптор для последующего обращения через реестр. Для поиска сущности
C возвращает `TC_ENTITY_ID_INVALID` при промахе, C++ — пустой `Entity`,
а методы поиска **сцены** в Python — `None`. У [поиска среди детей](handles.md)
в Python свои правила.

## Иерархия

| Задача | C | Python |
| --- | --- | --- |
| Прочитать родителя | `tc_entity_pool_parent(p, id)` | `e.parent`, у корня `None` |
| Обойти ближайших детей | `tc_entity_pool_children_count(p, id)`, `tc_entity_pool_child_at(p, id, i)` | `e.children()` |
| Создать дочерний узел | Выделить запись и назначить родителя | `e.create_child(name)` |
| Сменить родителя с сохранением локальных данных | `tc_entity_pool_set_parent_checked(p, id, parent_id)` возвращает `bool` | `e.set_parent(parent)` или `e.transform.set_parent(parent.transform)` |
| Сделать узел корнем | Передать `TC_ENTITY_ID_INVALID` как родителя | `e.set_parent(None)` |
| Изменить порядок среди соседей | `tc_entity_pool_set_sibling_index(p, id, i)` | `e.sibling_index = i` |

У `GeneralTransform3` есть отдельные методы, сохраняющие положение
и форму в мире. Условия их применимости и различия точки, нормали,
направления и вектора собраны в [статье о преобразованиях](transforms.md).

## Обновление и события

В C `tc_scene_set_mode(s, mode)` и `tc_scene_get_mode(s)` работают
с `tc_scene_mode`. В Python это `s.set_mode(mode)` и `s.get_mode()`,
где `mode` — значение `SceneMode`. Флаги `s.is_active` и `s.is_playing`
читаются как свойства.

| Параметр | C | Python | Смысл |
| --- | --- | --- | --- |
| Шаг | `tc_scene_set_fixed_timestep` | `s.fixed_timestep` | Конечное положительное число секунд. По умолчанию `1/60` |
| Масштаб времени | `tc_scene_set_time_scale` | `s.time_scale` | Конечное число от нуля, по умолчанию `1` |
| Игровой шаг | `tc_scene_update(s, dt)` | `s.update(dt)` | Входное время в секундах до масштабирования. Режим `PLAY` |
| Редакторский шаг | `tc_scene_editor_update(s, dt)` | `s.editor_update(dt)` | Время в секундах без масштабирования. Режим `STOP` |

Передавать следует конечные интервалы в пределах обычного времени кадра.
Нативный цикл последовательно вычитает шаг из накопленного времени.
У него нет защиты от переполнения произведения на `time_scale` или
потери точности, при которой вычитание уже не меняет остаток. В этих
случаях обновление может не завершиться. Проверка неотрицательного
конечного `dt` у [плеера без окна](https://mirmik.github.io/termin/engine/headless/)
относится к его собственным входам.

`tc_scene_get_work_state(s)` сообщает о трёх независимых условиях.
`pending_update` отражает необработанное изменение очереди запуска,
`continuous_update` — потребность в следующих шагах, `render_requested` —
запрос кадра. Чтение состояния сохраняет запрос.

`tc_scene_request_render` увеличивает номер версии изображения
`tc_scene_render_revision` и запрашивает кадр. `tc_scene_request_frame`
только запрашивает кадр. `tc_scene_consume_render_request` возвращает
и сбрасывает признак запроса. Для временного непрерывного обновления
в активной сцене предусмотрена пара `tc_scene_acquire_update_request`
и `tc_scene_release_update_request`. Каждому захвату соответствует
одно освобождение.

## Данные и владение

`tc_scene_get_metadata` возвращает указатель на внутреннее значение,
`tc_scene_set_metadata` принимает владение новым `tc_value` и освобождает
прежнее. В Python есть методы `get_metadata()`, `set_metadata(data)`
и операции по пути `get_metadata_value`, `set_metadata_value`,
`has_metadata_value`, `clear_metadata_value`. Запись произвольных данных
сцены отличается от подключения [расширения](extensions.md) с собственным
сроком жизни.

Для [записи дерева](architecture.md) в C++ используется `s.serialize()`
с результатом `nos::trent`, в Python результат представлен словарём.
`s.load_from_data(data)` возвращает число созданных узлов. Методы
`to_json_string()` и `from_json_string(json)` работают с текстом.
Выбор файла, проекта и ключа экземпляра находится за пределами этого API.

## Заголовки и привязки

* [Реестр сцен](https://github.com/mirmik/termin/blob/master/engine/termin-scene/include/core/tc_scene_pool.h),
  [сцена](https://github.com/mirmik/termin/blob/master/engine/termin-scene/include/core/tc_scene.h),
  [пул сущностей](https://github.com/mirmik/termin/blob/master/engine/termin-scene/include/core/tc_entity_pool.h)
  и [реестр пулов](https://github.com/mirmik/termin/blob/master/engine/termin-scene/include/core/tc_entity_pool_registry.h).
* [Компоненты](https://github.com/mirmik/termin/blob/master/engine/termin-scene/include/core/tc_component.h),
  [индексы возможностей](https://github.com/mirmik/termin/blob/master/engine/termin-scene/include/core/tc_component_capability.h),
  [архетипы](https://github.com/mirmik/termin/blob/master/engine/termin-scene/include/core/tc_archetype.h)
  и [расширения](https://github.com/mirmik/termin/blob/master/engine/termin-scene/include/core/tc_scene_extension.h).
* C++ — [TcSceneRef](https://github.com/mirmik/termin/blob/master/engine/termin-scene/include/termin/tc_scene.hpp),
  [Entity](https://github.com/mirmik/termin/blob/master/engine/termin-scene/include/termin/entity/entity.hpp)
  и [GeneralTransform3](https://github.com/mirmik/termin/blob/master/engine/termin-scene/include/termin/geom/general_transform3.hpp).
* Python — [сцена](https://github.com/mirmik/termin/blob/master/engine/termin-scene/cpp/bindings/tc_scene_bindings.cpp),
  [сущность](https://github.com/mirmik/termin/blob/master/engine/termin-scene/cpp/bindings/entity_bindings.cpp)
  и [преобразования](https://github.com/mirmik/termin/blob/master/engine/termin-scene/cpp/bindings/transform_bindings.cpp).

[Заголовок с номером версии](https://github.com/mirmik/termin/blob/master/engine/termin-scene/include/termin_scene/termin_scene.h)
объявляет `termin_scene_version_int()`. Для работы со сценой подключают
заголовки соответствующих типов.
