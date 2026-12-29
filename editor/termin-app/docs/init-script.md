# Инструменты проекта и InitScript.py

Файл `InitScript.py` в корне проекта позволяет дать редактору
специальные инструменты для работы с этим проектом. К примеру,
в редакторе порта можно добавить в меню команду поиска шлюза.
Код команды загружается один раз, а шлюз каждый раз приходится
искать заново. За это время пользователь мог открыть другой уровень.

## Что уже существует при запуске

Редактор исполняет файл через `runpy.run_path` после успешной
[загрузки модулей](editor-architecture.md) и перед восстановлением
последней сцены. Каталог проекта на время исполнения добавляется
в начало `sys.path`, если его там ещё нет. По завершении контроллер
убирает добавленную им запись. Загруженные модули к этому моменту уже опубликовали свои типы.

В пространство имён скрипта передаются два объекта.

| Имя | Значение |
| --- | --- |
| `project_root` | `pathlib.Path` с каталогом проекта |
| `editor` | `NativeProjectEditorContext`, доступ к текущей сцене, выбору, меню и инструментам |

Значение `editor.scene` вычисляется при обращении. При проверке на
свежем проекте во время исполнения `InitScript.py` это была пустая
сцена `default`. Вызов команды спустя несколько кадров нашёл уже
четыре сущности в `scene.scene`. Значение `editor` в [консоли редактора](editor-mcp.md)
другое. Там под этим именем доступен хост интерфейса.

## Команда, которая переживает смену сцены

У шаблонного проекта есть готовый объект `Cube`. Для него достаточно
такого `InitScript.py`.

```python
from termin.gui_native import CommandData, CommandModel

model = CommandModel()
locate = model.append(CommandData("locate-cube", "Выделить куб"))

def activate(command_id, command):
    scene = editor.scene
    if command_id == locate and scene is not None:
        cube = scene.find_entity_by_name("Cube")
        if cube is not None:
            editor.select_entity(cube)
            editor.request_viewport_update()

editor.add_project_menu("port.tools", "Порт", model, activate)
```

![Пункт Порт появился после Help. В дереве и инспекторе выбран Cube](play/menu.png)

Контекст удерживает модель команд и подключение к меню. Обработчику
передаются числовой идентификатор команды и объект команды.
У самого меню есть стабильная строка `port.tools`. Повторное
добавление меню с тем же идентификатором даст `ValueError`.

За время [Play](play.md) смысл `editor.scene` меняется. При запуске этой
же команды на игровой копии выделился куб с тем же UUID, но с другим
владельцем. Если сохранить в глобальную переменную ссылку на сущность
вместо способа её найти, она так и останется в прежней сцене.
Имя `Cube` здесь однозначно только благодаря простоте примера. Для
проекта с повторяющимися именами лучше искать по известному UUID через
`scene.get_entity(uuid)`.

## Методы и свойства контекста

| Операции `NativeProjectEditorContext` | Результат |
| --- | --- |
| `scene`, `selected_entity`, `select_entity(entity)` | Текущая сцена и выделение. Для снятия выбора можно передать `None` |
| `add_project_menu(stable_id, label, model, on_activated)` | Возвращает индекс меню. Метка и идентификатор должны быть непустыми |
| `show_dialog(dialog)`, `show_error(title, message)` | Показ диалога в пределах рабочей области или сообщение об ошибке |
| `add_viewport_click_interceptor(fn)`, `remove_viewport_click_interceptor(fn)` | Подключение и снятие обработчика щелчков в рабочем виде |
| `add_viewport_overlay_drawer(fn)`, `remove_viewport_overlay_drawer(fn)` | Подключение и снятие отрисовки поверх рабочего вида |
| `begin_viewport_tool()`, `end_viewport_tool()` | Начало и завершение работы инструмента |
| `register_tool_inspector_panel(key, panel)`, `show_tool_inspector_panel(key, label)`, `unregister_tool_inspector_panel(key)` | Регистрация, показ и снятие собственной панели инспектора. Все три операции игнорируют пробелы по краям ключа |
| `request_viewport_update()`, `request_stop_play()` | Запрос обновления вида или отложенной остановки игры |

`set_viewport_click_interceptor(fn)` выделяет для проекта одно заменяемое
подключение. При передаче `None` снимается именно оно. Независимые
обработчики, добавленные через `add_viewport_click_interceptor`,
сохраняются.

Исключение из `InitScript.py` попадёт в журнал как
`Project init script failed`. Регистрации до места сбоя уже могли
состояться. Исполнение файла происходит с правами процесса редактора,
в том числе при [запуске без окна](getting-started.md). Для изучения
незнакомого проекта это повод сперва прочитать сам скрипт и код модулей.

[Контекст проекта](https://github.com/mirmik/termin/blob/master/editor/termin-app/termin/editor_native/project_extensions.py) ·
[Момент исполнения](https://github.com/mirmik/termin/blob/master/editor/termin-app/termin/editor_core/project_session_controller.py) ·
[Проверки меню и инструментов](https://github.com/mirmik/termin/blob/master/editor/termin-app/tests/test_native_project_extensions.py)
