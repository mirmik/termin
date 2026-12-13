# Откуда у кнопки цвет

У двух кнопок один и тот же текст. Их [документы](document.md)
получили одинаковые события в одном порядке. Когда указатель вошёл
в кнопку слева, она посветлела. Справа можно до последнего пикселя
сравнить два кадра и не найти между ними разницы.

<link rel="stylesheet" href="inspect.css">
<div class="nt-frames" role="group" aria-label="Состояния двух кнопок">
<span></span><b>Фон темы</b><b>Фон родителя</b>
<span>Покой</span>
<img src="theme-idle.png" alt="Серая кнопка">
<img src="parent-idle.png" alt="Тёмно-бирюзовая кнопка">
<span>Наведение</span>
<img src="theme-hover.png" alt="Фон посветлел">
<img src="parent-hover.png" alt="У кнопки остался прежний фон">
<span>Нажатие</span>
<img src="theme-down.png" alt="Синяя кнопка со светлой рамкой">
<img src="parent-down.png" alt="Бирюзовая кнопка со светлой рамкой">
</div>

При нажатии обе кнопки получили фокус. Это видно по тонкой голубой
рамке. Справа за цвет фона отвечает родитель. Его поправка действует
на всю ветку и затрагивает ровно одно поле стиля. Цвет рамки
по-прежнему выбирает тема.

## В каком порядке собирается стиль

У каждого виджета есть роль `StyleRole`. Например, у обычной кнопки
это `Button`, у разделителя панелей — `Separator`. Роль выбирает
в теме документа полный набор значений `base`. Дальше [расчёт](https://github.com/mirmik/termin/blob/master/graphics/termin-gui-native/src/tc_ui_document.c#L1087)
идёт по отдельным полям. Когда несколько участников меняют один цвет,
значение последнего побеждает.

1. Поверх основы ложатся поправки для действующих состояний. Порядок
   всегда один — `Hovered`, `Pressed`, `Focused`, `Checked`, `Disabled`.
   В стандартной теме кнопка при нажатии получает синий фон. Фокус
   меняет цвет и ширину рамки, так что синий фон остаётся виден.
2. От корня к ближайшему родителю применяются записи `style_override`,
   помеченные `StyleOverrideFlag.Inherit`. У родителя наследуются
   только поля этой записи. Если панель сама стала светлее от наведения,
   её новый фон автоматически к детям не переходит.
3. Последнее слово за собственным `style_override` виджета. Для него
   флаг наследования имеет значение только при расчёте стиля потомков.

## Одиннадцать ролей стандартной темы

Здесь можно выбрать любое сочетание состояний. Для кнопки с фокусом
удобно по очереди убрать нажатие и наведение, а потом повторить то же
самое с фоном от родителя. У каждого значения указан его источник.
«Роль» означает исходную запись `base`. У цвета четыре числа — красный,
зелёный, синий и непрозрачность. Первые три заданы в sRGB.

<div id="native-theme" hidden>
<div class="nt-top">
<label>Роль <select aria-label="Роль виджета"></select></label>
<button type="button">Сбросить</button>
</div>
<fieldset>
<legend>Состояние</legend>
<label><input type="checkbox" value="Hovered" checked> Наведение</label>
<label><input type="checkbox" value="Pressed" checked> Нажатие</label>
<label><input type="checkbox" value="Focused" checked> Фокус</label>
<label><input type="checkbox" value="Checked"> Отметка</label>
<label><input type="checkbox" value="Disabled"> Недоступен</label>
</fieldset>
<fieldset>
<legend>Переопределения фона</legend>
<label><input type="checkbox" value="parent"> От родителя</label>
<label><input type="checkbox" value="local"> У самого виджета</label>
</fieldset>
<div class="nt-result" aria-live="polite" aria-atomic="true"></div>
</div>
<script src="theme.js"></script>
<script src="inspect.js" defer></script>

Таблица показывает результат `resolve_style`. У неё есть смысл
и для сочетаний, которых не получить мышью. Так, если задать
`Checked` и `Disabled` у `Checkbox`, зелёный фон отметки уступит
тёмному фону недоступного элемента. Унаследованный фон перекроет оба цвета. На рамке по-прежнему
будет видна поправка `Disabled`.

Стиль не обязывает виджет пользоваться каждым полем. Например,
у [кнопки с пиктограммой](https://github.com/mirmik/termin/blob/master/graphics/termin-gui-native/src/icon_button.cpp#L79)
роль та же, что у текстовой. Однако у неё могут быть свои цвета,
заданные в [UiScript](uiscript.md). При рисовании она по очереди
учитывает `background_color`, `hover_color`, `pressed_color`
и `active_color`. Пока включённая кнопка из [панели Android](../adaptive-ui-regression-matrix.md)
имеет собственный `active_color`, он перекрывает и цвет нажатия.

## Как проверить цвет без нажатия

Метод `widget.style_state()` собирает маску по данным документа.
Учитываются наведение, нажатие, фокус и доступность с учётом предков.
У [флажка](https://github.com/mirmik/termin/blob/master/graphics/termin-gui-native/src/checkbox.cpp#L24) есть ещё
своё состояние отметки. При рисовании он добавляет `Checked`.
А [кнопка](https://github.com/mirmik/termin/blob/master/graphics/termin-gui-native/src/button.cpp#L67) добавляет
`Pressed`, пока удерживается пробел.

В Python `widget.resolve_style(extra_state=0)` возвращает `Style`.
Биты `extra_state` присоединяются к текущей маске операцией ИЛИ.
Ими можно увидеть, как выглядела бы нажатая кнопка, без передачи ей
события. Отменить этим аргументом уже полученный фокус нельзя.

```python
from termin.gui_native import (
    SrgbColor, StyleField, StyleOverride, StyleOverrideFlag, StyleState,
    tc_ui_document_create, tc_ui_document_destroy,
)

doc = tc_ui_document_create()
try:
    row = doc.create_hstack()
    doc.add_root(row.handle)
    button = doc.create_button("Зажечь маяк").widget
    row.add_child(button)

    tint = StyleOverride()
    tint.fields = StyleField.Background
    tint.value.background = SrgbColor(0.13, 0.37, 0.41, 1)
    tint.flags = int(StyleOverrideFlag.Inherit)
    row.widget.style_override = tint

    for state in (0, int(StyleState.Hovered), int(StyleState.Pressed)):
        print(round(button.resolve_style(state).background.r, 2))

    row.widget.clear_style_override()
    print(round(button.resolve_style(int(StyleState.Pressed)).background.r, 2))
finally:
    tc_ui_document_destroy(doc)
```

Первые три значения красного канала равны `0.13`. Когда родитель
убрал свою поправку, снова виден цвет нажатой кнопки из темы — `0.18`.
Если нужно поменять у всех кнопок в документе только обычный фон
и оставить наведение в силе, такое изменение принадлежит `base`.

```python
from termin.gui_native import StyleRole

theme = doc.theme
theme.role(StyleRole.Button).base.background = SrgbColor(0.13, 0.37, 0.41, 1)
doc.theme = theme
```

Здесь `doc` — живой документ. [Чтение темы](https://github.com/mirmik/termin/blob/master/graphics/termin-gui-native/python/bindings/gui_native_bindings_document.cpp#L360)
даёт копию. При успешной записи документ увеличивает `theme_revision`
и помечает виджеты для обновления состояния, раскладки и рисования.
В приложении с [отрисовкой по запросу](host.md) хозяину окна ещё нужно
дать знать, что пора показывать новый кадр.

## Запись одной поправки

У `StyleOverride` три части. Значения хранятся в `value`, набор
участвующих полей в `fields`, признак передачи потомкам во `flags`.
В пустой записи не выбрано ни одного поля. Запись цвета без установки
соответствующего бита ни на что не повлияет.

| Свойства `Style` | Биты `StyleField` |
| --- | --- |
| `background`, `foreground`, `border`, `accent` | `Background`, `Foreground`, `Border`, `Accent` |
| `padding_left`, `padding_top`, `padding_right`, `padding_bottom` | `PaddingLeft`, `PaddingTop`, `PaddingRight`, `PaddingBottom` |
| `spacing`, `border_width`, `corner_radius` | `Spacing`, `BorderWidth`, `CornerRadius` |
| `min_width`, `min_height`, `font_size`, `font_role` | `MinWidth`, `MinHeight`, `FontSize`, `FontRole` |

При чтении `widget.style_override` также получается копия.
Чтобы добавить новое поле и сохранить старые, достаточно прочитать
запись, пополнить маску через `|=`, задать значение и вернуть запись
виджету. `clear_style_override()` убирает всю местную поправку.

[Проверка](https://github.com/mirmik/termin/blob/master/graphics/termin-gui-native/src/tc_ui_document.c#L276)
касается всех полей основы и только выбранных полей поправок.
Компоненты цвета лежат от нуля до единицы. Расстояния и размеры
конечны и неотрицательны, размер шрифта строго положителен.
У `FontRole` четыре значения — `Body`, `Small`, `Title`, `Monospace`.
Попытка установить недопустимую тему или поправку в Python вызывает
`ValueError`. Прежняя запись остаётся в силе.

[Программа для получения цветов и снимков](style/snapshot.py) использует
`Theme()` и два [внеэкранных документа](host.md). Команда из корня репозитория
складывает таблицу и шесть иллюстраций в указанный каталог.

```bash
sdk-graphics/bin/termin_python -I docs/interface/style/snapshot.py build/button --images
```

[Устройство темы в C](https://github.com/mirmik/termin/blob/master/graphics/termin-gui-native/include/termin/gui_native/tc_ui_document.h#L126) ·
[Значения по умолчанию](https://github.com/mirmik/termin/blob/master/graphics/termin-gui-native/src/tc_ui_document.c#L396) ·
[Тесты наследования](https://github.com/mirmik/termin/blob/master/graphics/termin-gui-native/python/tests/test_gui_native.py#L1243) ·
[Оформление редактора](../ui/native-editor-ui-style-guide.md)
