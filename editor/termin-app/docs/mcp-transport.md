# Запрос, ответ и процесс плеера

У редактора и плеера общий [исполнитель запросов](https://mirmik.github.io/termin/core/mcp/).
В обоих можно выполнить Python и получить PNG. Но в плеере нет
вкладки игрового экрана внутри редактора. Поэтому у его снимка
нет `capture_id` для редакторского ввода, а у скрипта есть
прямой доступ к работающему плееру.

## Два участка пути

[Посредник редактора](editor-mcp.md) принимает сообщения MCP
по стандартным потокам. Каждый запрос и ответ занимает одну строку
UTF-8. Сообщения самого посредника идут в `stderr`. Между ним
и процессом Termin используется локальный HTTP с JSON-RPC.
Клиент читает адрес и секрет из файла сеанса.

У каждого участка своя проверка готовности. В режиме `serve`
нужны `initialize` и уведомление `notifications/initialized`.
Затем `tools/list` обслуживает сам посредник. Для `tools/call`
он находит адресата и пересылает запрос. На внутреннем HTTP
`ping` и `tools/list` отвечают в потоке сервера, а работа с объектами
сцены идёт через [очередь владельца](https://mirmik.github.io/termin/core/mcp/).

Поддерживаемые версии рукопожатия у посредника — `2025-11-25`,
`2025-06-18`, `2025-03-26` и `2024-11-05`. При незнакомом запросе
версии он предлагает первую из них. У внутренней точки подключения
при прямом `initialize` ответ `2024-11-05`. Группу запросов в одном
массиве обслуживает только внутренний HTTP. Для уведомления без
`id` ответа JSON-RPC нет.

### Где искать ошибку

Успешное чтение JSON означает, что есть ответ. В нём ещё нужно
различить ошибку самого запроса и результат операции.

| Место | Признак | Пример |
| --- | --- | --- |
| Посредник | `error.code == -32002` | Запрос списка до завершения инициализации |
| Выбор и связь | `error.code == -32050` | Нет подходящего редактора. Причина в `error.data.detail` |
| JSON-RPC | `error.code == -32601` или `-32602` | Неизвестный метод либо неверные параметры вызова |
| Инструмент | `result.isError == true` | Редактор ответил, но отказался послать событие на паузе |
| Игровая логика | `result.structuredContent.handled == false` при успешной доставке | Никто не забрал [событие](editor-input.md) |

У выполненного инструмента `result.content` содержит части ответа
для показа клиентом. Там могут быть текст и изображение.
В `result.structuredContent` лежат поля для программы. Например,
у скрипта, успевшего вывести строку и затем завершившегося
исключением, в `output` остаются и строка, и трассировка.
В `error` внутри `structuredContent` лежит краткая причина.
Такая ошибка не отменяет уже [применённых правок](editor-python.md).

В разовом клиенте успешная команда заканчивается кодом 0.
Отказ при выборе сеанса, ошибка связи, JSON-RPC или инструмента
дают 1. Ошибка разбора самой командной строки даёт 2. Для чтения
геометрии снимка из программы у `screenshot` нужен ключ `--json`.
Без него в выводе остаётся текст о записи файла.

## Где начинается плеер

Для исходного проекта отдельный оконный плеер запускается через
`termin play`. Ему можно назначить временный файл связи и
передать выбор порта системе.

```bash
player_dir="$(mktemp -d)"
termin play --project /work/Port --mcp --mcp-port 0 \
    --mcp-session-file "$player_dir/session.json"
```

Без явного задания по умолчанию используются `127.0.0.1`, порт
8766 и `/tmp/termin-player-mcp.json`. В отличие от [реестра
редактора](editor-mcp.md), этот путь общий. Для двух процессов
нужны разные файлы и свободные порты.

Режим [`termin play --headless`](https://mirmik.github.io/termin/engine/headless/) запускает расчёт без графического
плеера. Явные параметры MCP вместе с ним вызывают ошибку разбора
с кодом 2. Вызов с `--dry-run` только показывает будущую команду
и до разбора плеером не доходит. У [внеэкранного редактора](getting-started.md)
есть полноценный интерфейс в текстуре и свой сервер.

### Порядок настроек

1. Явное `--mcp` включает сервер плеера.
2. Без него проверяется `TERMIN_PLAYER_MCP`, а при её отсутствии
   `TERMIN_MCP`. Заданное значение, в том числе выключающее,
   имеет приоритет над данными приложения.
3. В [пакете](project-build-manifest.md) есть ещё
   `runtime.mcp.enabled` в `app.json`. Если способ включения не указан,
   сервер выключен.

Само задание порта или пути сервер не включает. Для уже включённого
сервера отдельные параметры из окружения имеют преимущество перед
аргументами, а аргументы — перед настройками пакета.

| Назначение | Переменная | Аргумент | Поле `runtime.mcp` |
| --- | --- | --- | --- |
| Адрес | `TERMIN_PLAYER_MCP_HOST` | `--mcp-host` | `host` |
| Порт | `TERMIN_PLAYER_MCP_PORT` | `--mcp-port` | `port` |
| Файл сеанса | `TERMIN_PLAYER_MCP_SESSION_FILE` | `--mcp-session-file` | `session_file` |
| Секрет | `TERMIN_PLAYER_MCP_TOKEN`, затем `TERMIN_MCP_TOKEN` | `--mcp-token` | `token` |

Обычный локальный сеанс обходится сгенерированным секретом.
`termin_runner` скрывает значение `--mcp-token` в печатаемой команде,
но сам аргумент всё равно оказался бы в командной строке процесса.
Секрет внутри распространяемого `app.json` доступен получателю пакета.
Как и в редакторе, доступ к серверу даёт право выполнять код.

## Что увидит скрипт

`PlayerMcpServer` перечисляет два инструмента — `execute_python_script`
и `capture_player_screenshot`. Точка входа `serve` из дерева редактора
объявляет редакторский набор. Для собственного клиента плеера в SDK
есть [`termin.mcp.client`](https://mirmik.github.io/termin/core/mcp/).

```python
from pathlib import Path
from termin.mcp.client import call, load_session

def player_tools(file):
    session = load_session(Path(file))
    reply = call(session, "tools/list")
    if "error" in reply:
        raise RuntimeError(reply["error"])
    return [tool["name"] for tool in reply["result"]["tools"]]
```

`runtime` и `player` обозначают один объект. Доступны `scene`,
`scene_name`, `project_path`, `window`, `viewport`, `camera`,
`display` и его второе имя `surface`, `delta_time`, `rm` и
`resource_manager`. `request_quit(code)` запрашивает завершение.
У него есть короткое имя `quit`. Имена обновляются перед скриптом,
как и в редакторе.

У [нативного плеера](https://github.com/mirmik/termin/blob/master/editor/termin-player/termin/player/native_runtime.py)
`scene`, `scene_name` и `viewport` читаются через мост из главной
сцены пакета. Для `viewport` выбирается её первая область.
В этом окружении `camera` изначально `None`, а `delta_time` задано
нулём. У [плеера исходного проекта](https://github.com/mirmik/termin/blob/master/editor/termin-player/termin/player/runtime.py)
камера берётся из цели текущей области. Функция `request_render_update`
в обоих окружениях просто возвращает `True`. Считать её подтверждением
нового кадра нельзя.

### Как получается PNG

`capture_player_screenshot` читает поверхность `runtime.display`.
Параметры `path`, `include_image` и `timeout` имеют ту же форму,
что и у редактора. Для автоматического имени используется каталог
`termin-player-screenshots` во временной папке. Операция передаёт
`source_is_linear=True` в [преобразование цвета](https://mirmik.github.io/termin/diagnostics/screenshot/).

В проверке мы подключили службу плеера к уже отрисованному
внеэкранному `Display` с [двумя кубами](https://mirmik.github.io/termin/render/deferred/).
Через MCP пришёл PNG размером 960 × 540. Все 62 105 байт совпали
с файлом, полученным при прямом чтении этой же сцены. Этот опыт
проверяет ответ инструмента и чтение цвета. Для проверки вывода
окна на монитор нужен сеанс с оконной системой.

[Посредник](https://github.com/mirmik/termin/blob/master/scripts/termin-editor-mcp) ·
[Сервер плеера](https://github.com/mirmik/termin/blob/master/editor/termin-player/termin/player/mcp_server.py) ·
[Нативное подключение](https://github.com/mirmik/termin/blob/master/editor/termin-player/src/player_runtime_host.cpp) ·
[Контракт ответа](https://github.com/mirmik/termin/blob/master/editor/termin-player/tests/test_mcp_base.py)
