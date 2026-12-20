# Команды SDK

У одной сцены могут быть несохранённые изменения в редакторе, прежняя
версия на диске и ещё более ранняя копия в составе приложения.
Команда `termin` выбирает инструмент. Какую из этих версий он увидит,
зависит от самой команды.

## Где искать данные

| Задача | Операция | Откуда берутся сведения |
| --- | --- | --- |
| Прочитать иерархию и локальные позы | [`termin inspect Port.scene`](inspect.md) | Файл сцены. Проектные модули для чтения графа не нужны |
| Узнать имена ресурсов и полей | [`termin inspect --assets`, `--component TYPE`](inspect.md) | Каталог открытого для запроса проекта, включая его модули |
| Проверить ссылки на меши и материалы | [`termin validate Port.scene`](validation.md) | Сохранённая сцена и каталог проекта |
| Запечь освещение или проверить результат | [`termin bake-lighting Port.scene --bounces 2`](https://mirmik.github.io/termin/render/bake-lighting/) | Сохранённая сцена, меши с `bake_static` и соседний файл `Port.scene.lighting` |
| Увидеть сцену с выбранной стороны | [`termin preview Port.scene --view top -o port.png`](https://mirmik.github.io/termin/render/editor-camera/) | Отдельная загрузка файла со своей камерой |
| Снять игровой кадр с HUD | [`termin preview Port.scene --play --frames 60 -o game.png`](source-player.md#controlled-player) | Оконный Player и 60 шагов по 1/60 секунды |
| Снять серию, отдельный виджет или стадии одного кадра | [Сценарий на Python](https://mirmik.github.io/termin/diagnostics/player-series/) через `termin python -I script.py` | Один управляемый Player и игровой конвейер |
| Сравнить кадр с эталоном | [`termin image-diff reference.png game.png -o diff.png`](https://mirmik.github.io/termin/diagnostics/image-diff/) | Два PNG на диске, по желанию маска |
| Получить вид с ещё не сохранённой правкой | [`capture_editor_screenshot`](editor-mcp.md) | Работающий редактор и его вкладки |
| Запустить исходную сцену | [`termin play Port.scene`](source-player.md) | Каталог проекта и файл сцены |
| Запустить собранное приложение | [`termin run dev`](app-run.md) | Результат сборки профиля `dev` |

Если `preview` показал старый причал, а в редакторе уже виден
новый, сначала стоит сравнить путь и версию документа. Для этого
достаточно [состояния редактора](editor-mcp.md) и ответа `inspect`.
Различие [ракурсов](https://mirmik.github.io/termin/render/editor-camera/) возможно и у двух
совершенно одинаковых копий.

## Кто принимает команду

В полной установке `termin` лежит в `sdk/bin` рядом с остальными
программами. В таблице слева указана часть строки после `termin`.

| Команда | Исполнитель и результат |
| --- | --- |
| `init [--name NAME]` | `termin_init` создаёт [начальный проект](concepts.md) в текущем каталоге |
| `editor [project]`, `launcher` | `termin_editor` открывает [редактор](getting-started.md), `termin_launcher` — выбор проекта |
| `python [args...]` | `termin_python` запускает изолированный Python SDK со штатными пакетами |
| `inspect`, `validate`, `preview` | Через `termin_python -I -m` вызываются `termin.player.scene_inspection`, `termin.player.scene_validation`, `termin.scene_preview` соответственно |
| `image-diff` | `termin_python -I -m termin.image.image_diff` сравнивает снимки без запуска проекта |
| `bake-lighting SCENE [--bounces N] [--check]` | 0 для видимости неба, 1–4 для направленного рассеянного света с учётом Mixed и Baked. `--probe X Y Z --normal NX NY NZ` даёт RGB по нормали в JSON. С `--check` код 1 означает, что требуется пересчёт |
| `bake-lighting SCENE --lightmap-density 16` | Добавить [карту освещения](https://mirmik.github.io/termin/render/lightmaps/) статических мешей с плотностью 16 текселей/м. `--check` даёт оценку размера до расчёта. `--lightmap-probe ENTITY SECTION TRIANGLE U V` читает RGB в точке треугольника |
| `show MODEL` | `termin_show` открывает [модель](models.md) без проекта |
| `modules` | `termin_modules_cli` подготавливает [модули проекта](https://mirmik.github.io/termin/termin-modules/python-api/). Доступны также выборочная сборка, очистка и пересборка |
| `shaderc` | `termin_shaderc` компилирует [варианты шейдеров](https://mirmik.github.io/termin/render/artifacts/) |
| `stdlib [sync]` | `termin_stdlib` синхронизирует стандартные ресурсы |
| `profiles`, `profile NAME`, `build NAME` | `termin_builder` перечисляет, показывает или собирает [профили](build-profiles.md) |
| `play`, `run` | `termin_runner` выбирает [исходный проект](source-player.md) или [собранное приложение](app-run.md) |
| `builder`, `runner` | Прямой вызов соответствующей программы с оставшимися аргументами |

`termin --help` показывает общую справку. Параметры конкретной
программы есть в `termin inspect --help`, `termin runner --help`,
`termin builder --help` и других локальных справках. Общего формата
ответа у этих программ нет. `inspect`, `validate`, `image-diff` и `bake-lighting` резервируют
стандартный вывод под JSON. `preview` печатает пути записанных PNG,
а с `--list-debug` — идентификатор и название каждого слоя диагностики
через табуляцию.

## Выбор проекта

Распределитель команд передаёт аргументы дальше. Поэтому смысл
относительного пути определяет тот, кто будет открывать файл.

* Каталог `--project` у [`inspect`](inspect.md) и
  [`validate`](validation.md) должен содержать один `.terminproj`.
  Если их несколько, можно назвать файл явно. Поиск вверх от текущего
  каталога действует, когда `--project` опущен.
* Для статического `preview` внешний файл передаётся абсолютным путём.
  Вместе с ним стоит указать `--project`. Настройки, модули
  и ресурсы берутся из проекта. С `--play` нужна сцена внутри проекта.
* `termin play --dry-run` показывает выбор [начальной сцены](scene-paths.md).
  У сборки в [профиле](build-profiles.md) своя точка входа.
* [Помощник агента](agent.md) связывает сеанс с каталогом проекта.
  Для этой связи нужен единственный `.terminproj` даже при передаче
  явного пути к файлу.

## Что обновляется в stdlib

```bash
termin stdlib --project . --dry-run
```

`sync` можно опустить. Для поиска проекта утилита поднимается
от переданного пути или текущего каталога до каталога с `.terminproj`.
Обычный источник — стандартные ресурсы установки. `--source DIR`
указывает другой корень с `shaders` и `materials`.

План помечает отсутствующие файлы словом `copy`, отличающиеся
по содержимому — `update`. Без `--dry-run` отличающиеся файлы
заменяются. Ключ `--clean` добавляет удаление лишних файлов
из `<проект>/stdlib` и очистку пустых каталогов. Перед такой
синхронизацией её можно просмотреть с `--clean --dry-run`.
Авторские материалы лучше хранить отдельно от
[синхронизируемой библиотеки](https://mirmik.github.io/termin/assets/import/).

## Путь к исполняемому файлу

В рабочем дереве достаточно полного пути к `sdk/bin/termin`.
Задача `task sdk:path` для Linux добавляет в файл запуска Bash
управляемый блок с абсолютным путём к `sdk/bin`. По умолчанию это
`$HOME/.bashrc`, другой файл задаёт `TERMIN_BASHRC`. Повторный запуск
обновляет тот же блок. Изменение действует в новой оболочке.

Незнакомая команда, например `termin sample`, может оказаться
внешним инструментом. Сначала ищется `termin_sample` рядом
с распределителем и в `PATH`. Затем в том же порядке ищется
`termin-sample`. Поэтому `termin_sample` из `PATH` получил вызов
даже при наличии `termin-sample` рядом с `termin`. На Windows
при поиске учитывается также окончание `.exe`.

Отсутствие команды, неизвестное имя или ненайденный исполнитель
встроенной команды дают код 2. Если файл выбран, но операционная
система отказала в запуске, возвращается 127. После успешного
запуска код завершения принадлежит выбранной программе.

[Распределитель](https://github.com/mirmik/termin/blob/master/editor/termin-cli/src/termin.cpp) ·
[Синхронизация ресурсов](https://github.com/mirmik/termin/blob/master/editor/termin-cli/src/termin_stdlib.cpp) ·
[Задачи окружения](https://github.com/mirmik/termin/blob/master/taskfiles/environment.yml)
