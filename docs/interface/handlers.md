# Обработчики ввода в сцене

Одно нажатие Escape могло бы закрыть меню, отменить перенос предмета
и поставить игру на паузу. Чтобы выбрать одно действие, движок передаёт
событие по цепочке. Как только очередной обработчик выставляет
`event.handled = True`, передача этого события заканчивается.

## Приоритет и адресат

После [выбора области](routing.md) игровой менеджер сначала обходит
внутреннее дерево этой области. Так, у служебной камеры может быть свой
обработчик. Сначала проверяются компоненты самого узла, затем его дети.
Отключённая ветка пропускается.

Лишь затем событие доходит до общего списка обработчиков сцены.
Здесь есть [индекс по возможности компонента](https://mirmik.github.io/termin/termin-scene/components/).
Возможность называется `input`. Список упорядочен по убыванию
`input_priority`. При равном значении раньше идёт тот, кто раньше
попал в этот список. Изменение приоритета может поменять порядок.
Отключённый компонент или узел отфильтровывается.

У [экранного слоя `UIComponent`](screen.md) начальный приоритет 1000, у обычного Python-обработчика
ноль. Следующий компонент с приоритетом 100 расположен между ними.
Его экземпляр нужно присоединить к сущности сцены.

```python
from termin.base import Action, Key
from termin.input import InputComponent

class EscapeHandler(InputComponent):
    default_input_priority = 100

    def on_key(self, event):
        if event.key != Key.ESCAPE.value:
            return
        if event.action == Action.PRESS.value:
            print("Отмена", event.viewport.name)
        event.handled = True
```

Для Escape сообщение появится только при нажатии, но и повтор, и
отпускание остановятся на этом же обработчике. Для остальных клавиш
цепочка продолжится. Если верхний обработчик забрал только нажатие,
нижнему вполне может прийти отпускание клавиши, которую он никогда
не видел нажатой.

У вызова из C++ в Python есть важная деталь. Обработчик получает
копию события. После вызова в исходную структуру возвращается только
поле `handled`. Операция `return True` не останавливает передачу,
а присваивание `event.key = Key.B.value` не подменит клавишу у
следующего получателя.

## Как отличить игру от редактора

Маска `input_source_mask` и поле `event.source` должны иметь общий
бит. Константы экспортирует `termin.input`.

| Источник | Откуда приходит |
| --- | --- |
| `INPUT_SOURCE_RUNTIME` (1) | Игровой менеджер области. Сюда относятся и вкладки с игровыми экранами внутри редактора |
| `INPUT_SOURCE_EDITOR` (2) | Менеджер рабочего вида редактора |

`InputComponent` по умолчанию принимает игровой ввод. Для обоих
источников подходит побитовое ИЛИ двух констант. Нулевой маской у
`InputComponent` можно запретить оба. У класса можно задать
`default_input_source_mask`, у экземпляра передать `input_source_mask`
в конструктор или изменить одноимённое свойство.

`active_in_editor` определяет участие в
[редакторских обновлениях](https://mirmik.github.io/termin/termin-scene/lifecycle/). Источники ввода
выбираются независимо. Сам прямой вызов игрового менеджера проверяет
включённость и маску, но не режим симуляции. Если оставить область
подключённой и явно подать в неё событие, обработчик может сработать
даже у неактивной сцены.

У рабочего вида есть ещё одно правило. Для начавшегося нажатия
`EditorViewportInputManager` запоминает **конкретного получателя**
и кнопку. Пока длится захват, дальнейшие движения и отпускание
направляются владельцу. Если нажатие не взяли ни внутренние компоненты,
ни компоненты сцены, очередь доходит до системы взаимодействия
редактора. Соседняя игровая область использует обычный обход на каждое
событие отдельно.

## Какие данные получает Python

Классы событий доступны из `termin.input`, перечисления `Action`,
`MouseButton`, `Mods` и `Key` — из `termin.base`. У каждого события
есть `viewport` и `source`. У всех событий, кроме уведомления о потере
фокуса, есть также `handled`.

| Метод `InputComponent` | Тип события | Поля |
| --- | --- | --- |
| `on_mouse_button` | `MouseButtonEvent` | `x`, `y`, `button`, `action`, `mods`, `click_count` |
| `on_mouse_move` | `MouseMoveEvent` | `x`, `y`, `dx`, `dy` |
| `on_scroll` | `ScrollEvent` | `x`, `y`, `xoffset`, `yoffset`, `mods` |
| `on_key` | `KeyEvent` | `key`, `scancode`, `action`, `mods` |
| `on_pointer` | `PointerEvent` | `device`, `pointer_id`, `phase`, `x`, `y`, `dx`, `dy`, `pressure` |
| `on_text` | `TextEvent` | `text` — подтверждённая строка Python |
| `on_focus_lost` | `InputFocusEvent` | Только общие поля `viewport` и `source` |

В `action` значения 0, 1, 2 соответствуют отпусканию, нажатию и повтору.
У мыши 0 — левая кнопка, 1 — правая, 2 — средняя. В `mods` биты
1, 2, 4 и 8 обозначают Shift, Control, Alt и Super. В `PointerEvent`
коды устройств 0, 1, 2 соответствуют мыши, касанию и перу, а фазы
0, 1, 2, 3 — `DOWN`, `MOVE`, `UP` и `CANCEL`. Это отдельный путь доставки.
Обычный вызов `display.dispatch_pointer_move` создаёт `MouseMoveEvent`.

## Текст и потеря фокуса

В C обработчик присоединяется через `tc_input_capability_attach(c, &vtable)`.
В C++ для наследника `termin::InputHandler` есть
`install_input_vtable(tc_component*)`. В Python те же события получает
`InputComponent`. В `on_text` приходит уже подтверждённый текст ввода.
В C и C++ строка `tc_text_event.text_utf8` заимствована на время вызова.
Python получает собственную копию. Одна строка может содержать несколько
символов. Промежуточный текст IME в это событие не входит.

При потере фокуса все подходящие обработчики получают `on_focus_lost`.
Прервать это уведомление через `handled` нельзя. Если компонент
отслеживает нажатые клавиши, он должен очистить их и при потере фокуса,
и при деактивации сцены, как это делает
[PortalWalker](https://github.com/mirmik/termin/blob/master/test-projects/world-controller-scene-cycle/Scripts/scene_cycle/__init__.py).
При работе с несколькими областями состояние можно хранить отдельно
для каждой и сбрасывать его по `event.viewport`.

## Состояние устройства

Событие показывает, что случилось в определённой области.
У `termin::input::InputDeviceRegistry` другой предмет — подключённое
устройство. В записи `InputDeviceRecord` есть строковый `id`, `kind`,
`frame_index`, `connected` и заимствованный `state`. Реестр охраняет
таблицу записей. Срок жизни самих данных остаётся делом поставщика.

`register_device` заменяет запись с тем же именем. Пустое имя и нулевой
указатель отвергаются. `unregister_device` снимает запись. `find(id)`
даёт копию записи, при промахе `connected` ложен. `list(kind)` выбирает
все устройства вида `Gamepad` или `XrRig`, а `find_single(kind)`
требует ровно одно. При неоднозначности возвращается пустая запись
и причина попадает в журнал.

В Python `XrInput.get_state("xr")` ищет конкретный комплект,
`XrInput.current()` — единственный. При отсутствии результата оба дают
`None`. Полученная ссылка на `XrRigInputState` заимствована. У неё есть
свой `frame_index`, оси головы и `thumbstick(XrHand.Left)` с результатом
`(x, y, active)`. По одному нулевому смещению нельзя отличить отпущенную
рукоятку от недоступного устройства. Для этого есть `active`.

[Доставка в сцену](https://github.com/mirmik/termin/blob/master/engine/termin-display/src/tc_viewport_input_manager.c) ·
[Классы Python](https://github.com/mirmik/termin/blob/master/engine/termin-display/bindings/input/input_events_bindings.cpp) ·
[Обратные вызовы](https://github.com/mirmik/termin/blob/master/engine/termin-bootstrap/src/bootstrap_python.cpp) ·
[Рабочий вид](https://github.com/mirmik/termin/blob/master/editor/termin-app/cpp/termin/editor/editor_viewport_input_manager.cpp) ·
[Реестр устройств](https://github.com/mirmik/termin/blob/master/engine/termin-input/src/input_device_registry.cpp)
