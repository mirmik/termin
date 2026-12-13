# UiScript и экземпляр интерфейса

Два пульта на разных рабочих местах могут быть собраны из одного файла.
Кнопка «Восточный вход» на каждом пульте своя. Если на одном из них
открыть меню или начать ввод, на другом ничего не изменится.
Общее у них — описание. Нажатия, фокус, текст полей и связи с программой
живут в отдельных [деревьях виджетов](document.md).

## Файл .uiscript

В файле UiScript версии 2 записано одно дерево в формате YAML.
У этого пульта две кнопки. Когда для ряда мало места, они располагаются
одна под другой.

```yaml
uiscript: 2
root:
  type: termin.gui.BoxLayout
  name: direction
  safe_area: respect
  orientation: horizontal
  padding: 12
  spacing: 8
  variants:
    - when: {width_class: compact}
      set: {orientation: vertical}
  children:
    - type: termin.gui.Button
      name: west
      text: Западный вход
    - type: termin.gui.Button
      name: east
      text: Восточный вход
```

`type` — полное имя зарегистрированного типа. Необязательное `name`
должно быть непустым и уникальным во всём дереве. Работа программы может опираться
на имена кнопок. Тогда перевод подписей и перестановка кнопок
не затронут код подключения обработчиков. `children`
задаёт упорядоченный список детей.

Из остальных полей часть относится к узлу, часть к *месту*, которое он
занимает у родителя. У кнопки внутри сетки могут быть `row` и `column`.
У той же кнопки внутри ряда этих полей уже быть не может. Порядок
проверки известен до появления первого виджета. Например, при втором
имени `east` в примере разбор закончится ошибкой
`root.children[1].name: duplicate widget name 'east'`.

Общие поля узла — `visible`, `enabled`, [`layout`](layout.md)
и правила [`variants`](density.md). Только корень задаёт `safe_area`.
Значения цвета записываются тройкой RGB или четвёркой RGBA с каналами
от 0 до 1. [Поправки к стилю](style.md) у `IconButton` зависят
от состояния. В таблице опущен общий префикс `termin.gui.`.

| Тип | Свойства в файле |
| --- | --- |
| `Label` | `text`, `font_size`, `font_role`, `color`, `wrap`, `overflow`, `max_lines` |
| `Button` | `text`, `font_role` |
| `Checkbox` | `checked` |
| `TextInput`, `TextArea` | `text`, `placeholder` |
| `IconButton` | `icon`, `tooltip`, `size`, `font_size`, `border_radius`, `active`, `background_color`, `hover_color`, `pressed_color`, `active_color`, `icon_color` |
| `Panel`, `OverlayLayout` | `background_color`. У детей `OverlayLayout` есть `anchor` и `offset` |
| `BoxLayout`, `HStack`, `VStack` | `orientation`, `spacing`, `padding`, `align_items`. У детей есть `basis`, `grow`, `shrink`, `min_extent`, `max_extent`, `align_self` |
| `GridLayout` | `columns`, `rows`, `padding`, `column_spacing`, `row_spacing`. У детей есть `row`, `column`, `row_span`, `column_span` |
| `WrapLayout` | `orientation`, `padding`, `spacing`, `line_spacing`, `line_alignment` |
| `ScrollArea` | `horizontal_scroll`, `vertical_scroll`, `horizontal_scrollbar`, `vertical_scrollbar` |

Это набор встроенных типов формата. В программном API их больше.
Отдельно подключаемый пакет, например [мост к tcplot](plots.md),
может расширить список своими виджетами.
Чтобы новый тип появился в UiScript, нужны нативная фабрика и
`tc_uiscript_type_descriptor`. В описании типа регистрируют допустимые
поля, их проверку и применение, правила присоединения детей. Одного
класса на Python для чтения файла нативным проигрывателем недостаточно.

## От текста к кнопке

В Python за чтение отвечает `termin.gui_native.UiScriptLoader`.
Из строки `source` с текстом выше можно получить описание один раз
и использовать несколько раз.

```python
from termin.gui_native import UiScriptLoader

loader = UiScriptLoader()
description = loader.parser.parse(source)
print(description.type_dependencies)

panel = loader.materialize(description)
try:
    button = panel.named("east")
    print(button.widget.name)
    button.set_text("Восточный вход открыт")
    print(panel.widgets["east"].properties["text"])
finally:
    panel.close()
```

В `type_dependencies` окажутся два имени, `termin.gui.BoxLayout`
и `termin.gui.Button`. Затем программа напечатает `east` и исходную
подпись «Восточный вход». Имя типа кнопки в списке встречается один
раз. Фабрику кнопки придётся вызвать дважды. `named("east")` возвращает оболочку
конкретного типа, здесь `Button`. Её `widget` показывает общее состояние
виджета. В `panel.widgets["east"].properties` можно посмотреть исходные
свойства, с которыми он создавался. Изменение надписи у работающей
кнопки не переписывает описание.

`loader.load(path)` и `loader.load_string(source)` совмещают чтение и
построение. Объект `LoadedUiScript`, полученный любым из этих способов,
нужно держать, пока используется дерево. По умолчанию он создаёт
собственный документ. Если передать `document=doc`, корень добавится в
готовый документ. Тогда `close()` освободит только загруженное дерево,
остальные корни сохранятся. Повторный `close()` безопасен.

`panel = loader.reload(panel, new_source)` строит замену в том же
документе. Если разбор или создание виджета не удались, возникает
`UiScriptError`, прежний пульт остаётся на месте. После успеха
прежние виджеты уничтожены. Даже у сохранившей имя кнопки нужно
вновь получить ссылку и подключить сигнал. В отличие от такой
замены, [поворот экрана](density.md) может перестроить ряд, сохранив
уже подключённую кнопку.

## Файл как ресурс проекта

При [сканировании проекта](../assets/import.md) плагин `ui` читает
UUID из файла метаданных или запрашивает его создание. Реестр
`UiDocumentAsset` может знать UUID ещё раньше, например из ссылки
в сцене. У объявленного, но ещё не прочитанного ресурса ревизия
равна нулю. Регистрация имени и пути не требует разбора YAML.
Первый запрос описания или экземпляра приводит к загрузке. После
первого успешного разбора ревизия равна единице.

Важно различать две операции обновления. `reload_source` публикует
новое проверенное описание. На работающем экране всё ещё может
оставаться старая кнопка. `reload_instance` заменяет конкретное дерево.
В отдельном процессе SDK это видно даже без проекта. В переменной
`source` снова текст двухкнопочного пульта.

```python
from termin.gui_native import UiDocumentAsset

asset = UiDocumentAsset.declare_source(
    "panel-demo", "Пульт", "UI/panel.uiscript", source
)
first = asset.instantiate()
second = asset.instantiate()
old = first.named("east").widget
try:
    changed = source.replace("name: east", "name: exit")
    if asset.reload_source(changed):
        print(asset.revision, old.alive)
        first = asset.reload_instance(first)
        print(old.alive, second.named("east").widget.alive)
finally:
    first.close()
    second.close()
    asset.remove()
```

Сначала получаются `2 True`, затем `False True`. К моменту второго
вывода на первом пульте имя `east` исчезло, на втором оно по-прежнему
разрешается. Ошибка проверки исходника дала бы `False` из `reload_source`
и сохранила бы прежнюю ревизию. Удаление ресурса из реестра через
`remove()` делает его старый дескриптор недействительным.

## Что попадает в поставку

У [компонента](screen.md) в сцене сохраняется ссылка вида
`{"type": "uuid", "kind": "ui_document", "uuid": "…"}`.
Компонент дописывает также `role` и `name`.
В пакете приложения ресурсу соответствует `ui/<uuid>.ui-document.json`.
Внутри находятся версия формата `ui_document_asset: 1`, UUID, сведения
об источнике, ревизия, зависимости от типов и разобранное описание
`recipe`. Единица здесь — версия контейнера. Версия самого UiScript
равна двум.

`UiDocumentAsset.compile_source_json(uuid, name, source_identity, source)`
выдаёт такой JSON. `declare_compiled_json(data, expected_uuid=uuid)`
проверяет и регистрирует его. Нативный загрузчик может выполнить эту
часть до восстановления сцены. Ни нажатая кнопка, ни содержимое
заполненного оператором поля в файл поставки не попадут.
Универсальная сериализация состояния виджета требует отдельной поддержки
типа. Одного описания его полей в UiScript для неё недостаточно.

Синтаксис проверяет [разборщик](https://github.com/mirmik/termin/blob/master/graphics/termin-gui-native/src/uiscript.cpp).
Набор свойств задаёт [регистрация виджетов](https://github.com/mirmik/termin/blob/master/graphics/termin-gui-native/src/builtin_widget_registration.cpp).
За ревизии отвечает [реестр документов](https://github.com/mirmik/termin/blob/master/graphics/termin-gui-native/src/ui_document_asset.cpp),
за связь с каталогом проекта — [плагин импорта](https://github.com/mirmik/termin/blob/master/engine/termin-default-assets/python/termin/default_assets/ui/asset_plugin.py).
В [тесте загрузчика](https://github.com/mirmik/termin/blob/master/graphics/termin-gui-native/python/tests/test_gui_native_uiscript.py)
можно увидеть отказ обновления при ошибке в свойстве.
