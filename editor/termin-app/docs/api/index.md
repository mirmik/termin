# Интерфейсы редактора и движка

Один и тот же куб в проекте можно найти по строке в файле,
по UUID в открытой сцене и по выделению в инспекторе. Эти способы
доступа различаются прежде всего сроком жизни результата.
Ссылка на живую сущность перестанет действовать при закрытии сцены.
В файле при этом может всё ещё лежать её состояние на момент последней
записи.

## Открытый документ

В консоли работающего редактора есть имена `scene`, `scene_manager`,
`selected_entity`, `scene_edit`, `undo_stack` и `native_viewport`.
Их предоставляет [сеанс редактора](../editor-architecture.md).
Часть [имён](../editor-python.md) обновляется перед каждым вызовом.
В обычном процессе Python такого окружения нет.

| Задача | К чему обратиться | Где описаны условия |
| --- | --- | --- |
| Различить документ и игру с одинаковым путём | `SceneKey.identity`, `SceneKey.role` | [Реестр открытых сцен](https://mirmik.github.io/termin/engine/scene-manager/) |
| Найти куб в текущем экземпляре | `scene.get_entity(uuid)`, `scene.find_entity_by_name(name)` | [Идентичность сущности](https://mirmik.github.io/termin/termin-scene/handles/) |
| Изменить локальную позу с возможностью отмены | `scene_edit.set_entity_local_transform` | [История документа](../history.md) |
| Проверить, какие команды доступны | `undo_stack.can_undo`, `undo_stack.can_redo` | [Правка во время игры](../cube.md) |
| Получить камеру вида редактора | `native_viewport.camera` | [Рабочая плоскость](../editor-camera.md) |
| Обработать жест инструментом компонента | `add_viewport_pointer_handler` у контекста расширения | [Инструмент компонента](../component-tools.md) |
| Передать игре точку со снимка | `viewport_input` с `space: "screenshot"` | [Системы координат](../editor-input.md) |
| Получить кадр или выполнить код из другого процесса | `capture_editor_screenshot`, `execute_python_script` | [MCP редактора](../editor-mcp.md) |

После переключения на другую сцену сохранённая в переменной ссылка
на прежний куб сама к новому документу не перейдёт. Это особенно
важно для долгоживущих обработчиков [меню проекта](../init-script.md).

## Интерфейсы библиотек

* [Справочник сцены](https://mirmik.github.io/termin/termin-scene/api/) сопоставляет
  `tc_scene_handle`, `termin::TcSceneRef` и `termin.scene.TcScene`.
  Положение узла доступно через `entity.transform`.
  [Иерархия](https://mirmik.github.io/termin/termin-scene/transforms/) определяет, когда достаточно
  локальной позы и когда понадобится полное мировое преобразование.
* [Поза и поворот](https://mirmik.github.io/termin/core/geometry/) — самостоятельные значения.
  У `termin.geombase.Pose3(rotation, translation)` первым идёт
  кватернион. Передача позы копирует числа. Изменения копии сами
  по себе не передвинут сущность.
* [Описание полей](https://mirmik.github.io/termin/core/inspection/) связывает данные компонента
  с инспектором и сериализацией. [Загрузка модулей](https://mirmik.github.io/termin/termin-modules/)
  задаёт границы жизни типов проекта.
* [Камеры и области вывода](https://mirmik.github.io/termin/render/viewports/) связывают игровую
  сцену с экраном. [Визуальная сцена](https://mirmik.github.io/termin/render/visual-scene/) пригодна
  и для самостоятельного [просмотрщика модели](../models.md).
* [Справочник столкновений](https://mirmik.github.io/termin/termin-collision/) описывает мир
  столкновений, формы, запросы и границы владения.

[Вызовы из C](c-api.md) · [Команды для файлов проекта](../termin-cli.md) ·
[Документация Termin](https://mirmik.github.io/termin/)
