# Проект в установленном SDK

Чтобы узнать, на какой высоте кончается свая, иногда хватает одной
строки из [`termin inspect`](https://mirmik.github.io/termin/termin-app/inspect/). Сложнее, когда
неизвестны размеры меша или его развернули вместе с причалом. Тогда
полезно открыть сцену со всеми ресурсами и спросить у каждой вершины,
где она оказалась. Для этого в полном SDK есть
`termin.player.open_authoring_project`.

## От команды к библиотеке

[`task build`](../../build-system.md) собирает приложения и устанавливает
Python с библиотеками в `sdk/`. Отдельного профиля `editor` нет.
У [Core](../core/sdk.md) и [Graphics](../graphics/sdk.md) есть
собственные среды Python, но в них нет средств открытия проекта.
В примерах команда `termin` взята из `sdk/bin` полной установки.

| Что известно заранее | Достаточная точка входа |
| --- | --- |
| Есть файл сцены или префаба | `termin inspect FILE --details` для [сохранённого графа](https://mirmik.github.io/termin/termin-app/inspect/) |
| Есть проект, нужен каталог | `termin inspect --assets`, `termin inspect --component TYPE` |
| Нужно создать в памяти сущности с ресурсами проекта | `termin python -I script.py` и [контекст проекта](https://github.com/mirmik/termin/blob/master/editor/termin-player/termin/player/project_authoring.py) |
| Нужны снимки с нескольких камер | [`termin.scene_preview.render_frames`](../../render/editor-camera.md) открывает файл один раз в отдельном процессе SDK |
| Нужно исполнение без показа | [`termin play --headless`](../../engine/headless.md) или `HeadlessRuntime` в собственном процессе |
| Нужно наблюдать за несохранённой сценой | [Подключение к сеансу](https://mirmik.github.io/termin/termin-app/agent/) и [Python внутри редактора](https://mirmik.github.io/termin/termin-app/editor-python/) |

У команд для чтения графа нет требования открыть проект. Запросы
к каталогу, генерация сцены в контексте проекта и просмотр могут
исполнять код его модулей. Для такого чтения нужен доверенный проект.

При запуске из исходников и сборке через CLI проект может подключить
[генератор ресурсов](https://mirmik.github.io/termin/termin-app/source-player/#prepare-resources)
в `project_settings/prepare_resources.json`. Команды `termin play`
и `termin build` выполняют его во встроенном Python SDK. Открытие
проекта через `open_authoring_project` этот шаг пропускает.

## Контекст на время измерения

`open_authoring_project(path)` принимает путь к файлу `.terminproj`.
У возвращённого в `with` объекта есть `project_file`, `project_root`,
`settings`, `scene_manager`, `resource_manager` и `asset_issues`.
Контекст готовит [встроенные типы](../engine/registry.md), загружает
настройки и настраивает фазы вывода, слои и флаги. При открытии
[ресурсов исходного проекта](https://github.com/mirmik/termin/blob/master/editor/termin-player/termin/player/project_runtime_support.py)
подключаются и модули.

Реестры общие для процесса. Операция требует свободной среды SDK.
Активный менеджер ресурсов, уже созданные сцены или попытка войти
во второй такой блок одновременно приводят к `RuntimeError`.
При выходе менеджер закрывает свои сцены до выгрузки модулей.
Затем можно открыть следующий проект. Для дальнейшей обработки
удобно вынести из блока числа и UUID. Обёртка закрытой сцены уже
не даст доступа к её сущностям.

[Программа `heights.py`](gap/heights.py) берёт первый `MeshComponent`
каждой сущности. Для каждой позиции `v` в массиве вершин она выполняет
два преобразования.

```python
offset = component.get_mesh_offset_matrix().to_double()
world = entity.transform
height = world.transform_point(offset.transform_point(Vec3(*v))).z
```

Первое учитывает собственное [смещение меша](../../assets/meshes.md).
Второе проходит [всю иерархию](https://mirmik.github.io/termin/termin-scene/transforms/), в том числе
неравномерный масштаб родителей. Результат — пределы по мировой оси Z
для записанных вершин. Скрытые объекты тоже участвуют. Для гнущейся
на ветру ветки или анимированного персонажа это ещё не пределы того,
что получится после обработки вершин на видеокарте.

```bash
termin python -I heights.py Port.terminproj Port.scene
```

У [пристани](gap.md) получилось 43 строки. У `Deck10` две последние
колонки равны `-0.187500` и `-0.102500`. В другой сцене ту же доску
оставили на прежнем месте **относительно родителя** и поменяли
положение родителя. Теперь его ось Y смотрит вверх, масштаб вдоль неё
равен двум, начало находится на высоте 1,3. В файле у доски остаётся
`z = -0.145`. В отчёте уже `3.065000` и `3.535000`. В расчёт попали
прежние координаты по Y, от 0,8825 до 1,1175.

## Что может измениться на диске

Скрипт пользуется `without_implicit_asset_metadata_writes()`.
Такое же ограничение есть у [проверки](https://mirmik.github.io/termin/termin-app/validation/).
В пробный проект рядом с портом мы положили `Spare.obj` без метаданных.
После измерения на диске остались те же три файла. Каталог по запросу
`termin inspect --assets mesh --search Spare` выдал
`missing_asset_uuid` и не показал меша. Отключение неявной записи
метаданных никак не ограничивает собственный код проекта.

Проверки отдельных частей из рабочего дерева начинаются с
`task test:python:setup`. Например, `task test:python -- editor/termin-player/tests/test_project_authoring.py`
проверяет закрытие и повторный вход. В [общем прогоне](../../building/tests.md)
есть и отдельная стадия для [запуска приложений](../../smoke-checks.md).
