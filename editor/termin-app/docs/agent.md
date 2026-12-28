# Помощник агента

В рабочем каталоге игры агенту нужны два адреса. Один указывает
на проект с его сценами и ресурсами. Другой — на дерево движка
со сборкой SDK и программой связи с редактором.
[`termin_agent.py`](https://github.com/mirmik/termin/blob/master/plugins/termin/scripts/termin_agent.py) устанавливает эту пару
для генератора, проверок и редактора. Скрипт входит в
[локальный плагин Termin](https://github.com/mirmik/termin/blob/master/plugins/termin/README.md).

## Что известно до подключения

```bash
python3 /work/termin/plugins/termin/scripts/termin_agent.py doctor
```

Здесь и дальше `/work/termin` обозначает пример расположения
движка. В рабочем каталоге проекта `doctor` возвращает один JSON.

| Поля | Что найдено |
| --- | --- |
| `project_file` | Абсолютный путь к единственному `.terminproj` |
| `engine_root`, `sdk_root` | Дерево движка и его каталог `sdk` |
| `termin`, `termin_python`, `termin_editor` | Исполняемые файлы именно этой установки |
| `docs_index`, `docs_search_command` | Оглавление и команда [поиска по документации](https://mirmik.github.io/termin/documentation-system/#docs-search) выбранного дерева движка. Добавьте к массиву аргументов запрос, например `global_position`. Пути в выдаче отсчитываются от `engine_root` |
| `scene_guide`, `scene_example`, `editor_guide` | Пути к справочнику генерации, примеру и описанию MCP |
| `player_guide` | [Управляемый Player](source-player.md#controlled-player), шаги симуляции, ввод и ожидание ресурсов |
| `capture_guide`, `capture_example` | [Игровые скриншоты](https://mirmik.github.io/termin/diagnostics/player-series/), виджеты, стадии рендера и сравнение с эталоном. Пример снимает две серии за одну загрузку из каталога `engine_root` |
| `lighting_guide`, `lighting_example`, `indirect_example`, `room_example` | [Запекание света](https://mirmik.github.io/termin/render/bake-lighting/), генераторы навеса, галереи со светящимися панелями и комнаты с солнцем и лампой |
| `lightmap_guide` | [Карты статических поверхностей](https://mirmik.github.io/termin/render/lightmaps/), оценка размера, запекание и проверка света на треугольнике |
| `mcp_command` | Готовый массив аргументов для запуска посредника в режиме `serve` |

Это проверка путей. Её можно выполнить, пока редактор закрыт.
Успех ещё ничего не говорит о работающих сеансах, модулях игры
или пригодности графического устройства.

### Как разрешаются пути

От рабочего каталога или переданного `--project` поиск идёт вверх
до первой папки с `.terminproj`. Можно передать сам файл,
но в его каталоге всё равно должен быть ровно один файл проекта.
Редакторские сеансы различаются по папке. Имя одного из двух
описаний в общей папке не сняло бы неоднозначность.

`--engine-root` задаёт дерево движка явно. По умолчанию его
можно задать переменной `TERMIN_AGENT_ENGINE`. Если нет обоих
указаний, проверяются сам каталог проекта и его предки, а на каждом
уровне также вложенная папка `termin`. Затем рассматриваются дерево
с самим плагином и путь к `sdk/bin/termin` из `PATH`.

Признаком подходящего дерева служит `scripts/termin-editor-mcp`.
Когда оно найдено, в `sdk/bin` должны быть все три исполняемых файла.
При неполной установке помощник сообщает, чего не хватает, и указывает
дерево для `task build`. Это важно при нескольких соседних копиях
движка. Даже у `doctor` выбор установки влияет на то, где позже
посредник станет искать редактор.

## Проба без открытого редактора

```bash
python3 /work/termin/plugins/termin/scripts/termin_agent.py example /tmp/bridge-trial
```

[Генератор](https://github.com/mirmik/termin/blob/master/plugins/termin/skills/termin-scene-authoring/scripts/generate_bridge.py)
создаёт в новом либо пустом каталоге `Span.prefab` и `Bridge.scene`.
Следующий процесс [проверяет сцену](validation.md). Если не передан
`--no-preview`, ещё один процесс строит `views/perspective.png`
и `views/top.png`. При первой неудаче цепочка останавливается.
Уже созданные файлы остаются на месте, так что повторный запуск
с тем же непустым каталогом будет отклонён.

После этого [поиск](inspect.md) по `Deck` в префабе даёт один путь
`Span/Deck`, а в сцене три — `Centre/Deck`, `West/Deck` и `East/Deck`.
Это три размещения одного пролёта. Исходный прототип существовал
в отдельном графе. [Справочник генерации](https://mirmik.github.io/termin/scene-generation/)
описывает его сборку через `SceneBuilder`.

## Разовый вызов и постоянная настройка

Для отдельного обращения достаточно запущенного редактора с
[включённым MCP](editor-mcp.md) и команды помощника.

```bash
python3 /work/termin/plugins/termin/scripts/termin_agent.py editor editor-state
python3 /work/termin/plugins/termin/scripts/termin_agent.py editor list-viewports
```

В паре `editor editor-state` помощник разбирает первое слово,
посредник получает второе. Параметры `--project` и `--engine-root` можно
ставить до или после действия помощника, но до самой команды
посредника. `--instance ID` и `--session FILE` ставятся после `editor`
и перед `editor-state` либо другим запросом.

Помощник запускает `termin_python` из найденного SDK и передаёт
посреднику `--project` с каталогом игры и `--strict-project`.
Явный выбор файла сеанса или экземпляра сохраняет проверку проекта.
Поэтому при нескольких редакторах правильным первым вопросом будет,
какая именно сцена активна у выбранного экземпляра.

```bash
python3 /work/termin/plugins/termin/scripts/termin_agent.py setup-mcp
```

Эта команда меняет проект. Она записывает именованный сервер
`termin_agent_editor` в два файла.

| Файл | Раздел |
| --- | --- |
| `.codex/config.toml` | `mcp_servers.termin_agent_editor` |
| `.qwen/settings.json` | `mcpServers.termin_agent_editor` |

В обоих файлах остаются абсолютные пути и аргументы `serve`.
Команда подключения привязана к проекту, поэтому после перезапуска
редактора имя файла нового сеанса прописывать не приходится.
При переносе проекта или SDK абсолютные пути придётся сверить заново.

Оба текста разбираются до первой записи. Совпадающие `command`
и `args` оставляют запись как есть. Если под этим именем уже
настроена другая команда, помощник сообщает о конфликте.
При ошибке второй записи он пытается вернуть первый файл
в исходное состояние. Защита от одновременных правок сравнивает
содержимое с прочитанным перед заменой. При конфликте восстановления
в сообщение попадут обе ошибки.

Настройка сохраняет команду посредника. Разрешение на выполнение
кода в самом редакторе задаётся отдельно. Правила выбора экземпляра
и границы этого доступа приведены в [описании MCP](editor-mcp.md).

[Проверки рабочего каталога и настроек](https://github.com/mirmik/termin/blob/master/editor/termin-cli/tests/test_termin_agent_setup.py) ·
[Сценарии для агента](https://github.com/mirmik/termin/blob/master/plugins/termin/skills/termin-scene-authoring/SKILL.md) ·
[Съёмка игры](https://github.com/mirmik/termin/blob/master/plugins/termin/skills/termin-player-capture/SKILL.md) ·
[Работа с открытой сценой](https://github.com/mirmik/termin/blob/master/plugins/termin/skills/termin-editor/SKILL.md)
