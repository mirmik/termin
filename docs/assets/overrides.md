# Что переживает обновление префаба

Изменить свойство сущности и сохранить это изменение как особенность
экземпляра — две разные операции. Первая немедленно видна в сцене.
По второй Termin узнаёт, что делать при очередном чтении источника.
Разница проявляется, даже когда в самом файле никто этого свойства
не касался.

У восточной станции из [статьи о префабах](prefabs.md) есть вход
`Gate`. В сцене ему дали имя `Store`, просто присвоив `door.name`.
В исходном дереве его переименовали в `Departure`. После обновления
в сцене будет `Departure`. А сама станция по-прежнему называется `East`,
хотя в префабе у неё другое имя. Параметры `name` с непустым именем
и `position` при создании экземпляра сразу записываются как
**переопределения**. Положение задаётся относительно родителя.

## Адрес изменения

`PrefabInstanceState` хранит изменения по адресам в исходном дереве.
Адресом поля служит тройка из `source_entity_id`, `source_component_id`
и `field_path`. Для свойства самой сущности место компонента занимает
пустая строка. У поля компонента важен его `source_id`, даже если
сейчас на сущности всего один компонент такого типа.

В примере `gate` и `station` — узлы исходного дерева, `door` —
вход в экземпляре, `state` — состояние его корня. `PrefabDocument`
и `PrefabOverrideValue` доступны в `termin.prefab`.

```python
doc = PrefabDocument.capture(asset.uuid, station)
state.set_property_override(gate.uuid, "", "name", "string",
                            PrefabOverrideValue.from_python("Night entrance"))
assert door.name == "Departure"

result = state.reconcile(doc)
assert result.ok and door.name == "Night entrance"
```

Вызов `set_property_override` записал только правило. Имя изменил
`reconcile`. В редакторе команды правки связывают эти две стороны
изменения, чтобы отмена восстанавливала и поле, и прежнюю запись о нём.
Произвольная запись из кода мимо команды такого эффекта не даёт.

| Поле сущности | `target_kind` |
| --- | --- |
| `name` | `string` |
| `visible`, `enabled`, `pickable`, `selectable` | `bool` |
| `priority` | `int` |
| `layer`, `flags` | `uint64` |
| `transform.position`, `transform.scale` | `vec3` |
| `transform.rotation` | `quat` |

Для поля компонента тип берётся из описания поля в системе инспекции.
При восстановлении проверяются владелец, тип компонента, наличие
и сериализуемость поля, совпадение `kind`. Отдельно обрабатываются
`enabled` и `active_in_editor`.

`PrefabOverrideValue` сохраняет сведения о типе внутри самого значения.
Так различаются список, кортеж, плотный массив с формой и типом элементов,
ссылка на ресурс. По длине списка из трёх чисел вектор не угадывается.
Для перехода между представлениями есть `from_python` и `to_python`,
`from_data` и `to_data`. При разрешении ссылки нужен UUID. Имя ресурса
помогает прочитать ошибку. В C++ для применения ссылок передают
`PrefabOverrideResourceResolver`, в Python преобразование к виду,
который принимает зарегистрированный тип, делает биндинг.

### Два способа обратиться к двери

`PropertyPath.get(east, "children/0/name")` тоже вернёт имя входа,
пока он первый среди детей. Это **путь по живой иерархии**. После
перестановки первым может оказаться окно. В `children/...` допустимы
индекс или имя, в `components/...` — индекс или имя типа. При
совпадениях имён выбирается первый объект, числовой сегмент трактуется
как индекс. `transform/position` даёт локальное положение.
`set_or_raise` сообщает об ошибке через `PropertyPathError`, `set`
записывает предупреждение и возвращает `False`.

Адрес переопределения того же положения состоит из исходных ID
и строки `transform.position` с точкой. Хранить номер ребёнка
или искать дверь по переименованной вывеске не приходится.

## Состав и порядок

При обновлении движок различает узлы источника и местные добавления.
Местные сущности и компоненты могут жить между узлами префаба. Если
в исходном проекте разобрали будку, а на её стене в одной из сцен
успели повесить местную карту города, у карты сменится родитель.
Если на самой будке был местный компонент, для него останется
сущность, уже не связанная с исходной будкой.

Убрать будку только с одной станции можно записью о подавлении.
Пока эта запись действует, исходный узел не должен появляться при
новом чтении префаба. Связанные с ним переопределения полей остаются
в состоянии экземпляра. При снятии подавления ими снова можно
воспользоваться.

| `PrefabStructuralOverrideKind` | Действие при согласовании |
| --- | --- |
| `SUPPRESS_ENTITY`, `SUPPRESS_COMPONENT` | Исключить узел или компонент источника из этого экземпляра |
| `PLACE_ENTITY` | Задать родителя и место среди детей |
| `PLACE_COMPONENT` | Задать место компонента в порядке компонентов |

В `PrefabStructuralOverride` указаны `kind`, `source_entity_id`,
`source_component_id` и, для размещения, ссылки `parent` и `before`.
`PrefabStructureReference` позволяет сослаться на объект источника
(`SOURCE`), на местный объект (`LOCAL`) или указать конец списка
(`END`) для вставки. `set_structural_override(item)` записывает правило,
`discard_structural_override(kind, source_id)` снимает его.

После подавления входа `door.valid()` ложно. При снятии правила
и следующем `reconcile(doc)` новая дверь снова получает имя
`Night entrance`. Получить её можно через
`state.entity_for_source(gate.uuid)`. Прежний
[дескриптор](https://mirmik.github.io/termin/termin-scene/handles/) остался недействительным.

## Как обновить сохранённую сцену

В обычной `.scene` записана вся иерархия экземпляра вместе со значениями полей
и `PrefabInstanceState`. При открытии сцены `SceneManager.load_scene`
восстанавливает этот снимок. Если за время, пока сцена была закрыта,
изменился файл `.prefab`, его новые значения сами в сцену не попадут.
Сравнить редакции можно по `state.source_revision` и
`load_document(prefab_path).source_revision` из `termin.prefab.persistence`.

Например, в новой редакции префаба у `MeshRenderer` включили
`static_batching` и выключили `cast_shadow`. В старой сцене у одного
экземпляра явно закреплено `static_batching=False`. После согласования
этот экземпляр сохранит `False`, остальные получат `True`. Тени
отключатся у всех экземпляров без переопределения `cast_shadow`.

Для обновления откройте сцену, прочтите актуальный префаб с тем же UUID
и примените его к найденным корням. В примере `manager` — `SceneManager`,
`key` — ключ редактируемой сцены. Повторное сохранение запишет результат
в `.scene` для следующей загрузки.

```python
from termin.prefab import PrefabAsset, find_live_instances

scene = manager.load_scene(key, str(scene_path))
asset = PrefabAsset.from_file(prefab_path)
for root in find_live_instances(scene, asset.uuid):
    if not root.valid():
        continue
    result = asset.apply_to_instance(root)
    if result is None or not result.ok:
        raise RuntimeError(f"Не удалось обновить экземпляр {root.uuid}")
if not manager.save_scene(key, str(scene_path)):
    raise RuntimeError(f"Не удалось сохранить {scene_path}")
```

Для уже открытых сцен есть подписка `subscribe_prefab_reloads`.
Она применяет изменения при успешной перезагрузке ресурса к тем сценам,
которые в этот момент вернул владелец подписки. Редактор передаёт
сцены редактирования. Открытие ещё одной сцены не повторяет прошедшие
события перезагрузки.

### Производная сцена в редакторе

Для открытой [производной сцены](../architecture/2026-12-16-scene-overrides.md)
используйте `asset.apply_to_scenes((scene,))`. Тот же путь использует
подписка. При открытии редактор сам проверяет редакции доступных префабов.
У экземпляра, размещённого в открытом слое, редактор записывает в
`PrefabInstanceState` изменения полей, перенос исходных узлов внутри
экземпляра и порядок компонентов. При смене родителя окно сохраняет
мировую позу. Если затем удалить старого родителя и обновить префаб,
окно останется на новом месте. Вынести исходный узел за пределы
экземпляра нельзя.

Команда **Delete** для исходной двери или компонента такого дома
запоминает подавление в экземпляре. Удаление целого дома убирает
его размещение. Для унаследованного дома правка окна хранится только
в текущем слое по UUID окна в сцене и `source_id` компонента.

При успешной замене найдите сцену и объекты заново по их идентификаторам.
Прямой вызов `apply_to_instance`, `state.reconcile` или
`state.reconcile_properties` на итоговой проекции вызывает `ValueError`.
По отдельному экземпляру нельзя восстановить порядок слоёв.

## Как читать результат

`asset.update_from(other)` заменяет данные ресурса. Владелец сцен
вызывает `asset.apply_to_scenes((first_scene, second_scene))`
или `asset.apply_to_instance(root)` для одного корня.
`apply_to_scenes` пишет ошибки в журнал и не возвращает отчёта.
Без загруженных данных или без компонента состояния `apply_to_instance`
пишет ошибку и возвращает `None`. Если документ уже есть на руках, можно вызвать
`state.reconcile(doc)`. В текущей реализации `reconcile_properties(doc)`
тоже выполняет полное согласование, включая структуру.

`PrefabReconcileResult` позволяет установить, до чего дошло обновление.
Каждая запись в `failures` содержит `phase`, `error`, исходные ID,
поле и сообщение. Порядок фаз важен.

| Фаза | Что проверяется или применяется |
| --- | --- |
| `VALIDATION` | Документ, его принадлежность этому ресурсу и состояние экземпляра |
| `STRUCTURE` | Соответствия, добавление, перенос, порядок и удаление узлов и компонентов |
| `SOURCE_VALUE` | Значения полей источника, для которых нет местного переопределения |
| `OVERRIDE_VALUE` | Сохранённые переопределения. У подавленных целей они остаются в `dormant_override_count` |

При ошибке **часть изменений уже может быть видна**. Счётчики
`structure_operations_applied`, `source_fields_applied` и
`overrides_applied` относятся к выполненной работе. Только полный успех
даёт `ok` и позволяет записать `target_revision` в состояние экземпляра.
`revision_updated` говорит о записи редакции. Это возможно и при
совпадении `previous_revision` и `target_revision`.

## Вернуть значение источника

```python
reset = state.clear_property_override(doc, gate.uuid, "", "name")
assert reset.ok and door.name == "Departure"
```

`clear_property_override` берёт значение из **переданного сейчас**
документа. Надпись `Gate`, с которой началась история, нигде для этого
не откладывалась. Если восстановление не удалось, переопределение
остаётся. У `clear_all_property_overrides(doc)` нужно сравнить
`requested_count`, `restored_count` и прочесть `failures`. Даже
при одной ошибке остальные поля могут быть уже восстановлены.

`discard_property_override(entity_id, component_id, field_path)` и
`discard_all_property_overrides()` только удаляют записи. До следующего
согласования поле в сцене может ещё иметь прежнее значение.

[Структура](https://github.com/mirmik/termin/blob/master/engine/termin-prefab/src/prefab_structure_reconcile.cpp) ·
[Применение полей](https://github.com/mirmik/termin/blob/master/engine/termin-prefab/src/prefab_override_restore.cpp) ·
[Пути по иерархии](https://github.com/mirmik/termin/blob/master/engine/termin-prefab/python/termin/prefab/property_path.py) ·
[Правки редактора](https://github.com/mirmik/termin/blob/master/editor/termin-app/termin/editor_core/prefab_override_capture.py) ·
[Публичный интерфейс Python](https://github.com/mirmik/termin/blob/master/engine/termin-prefab/cpp/bindings/prefab_module.cpp)
