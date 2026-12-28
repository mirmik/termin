# Указатель команд Task

`task build` собирает движок из репозитория. `termin build` собирает
[приложение](https://mirmik.github.io/termin/termin-app/build-profiles/) из проекта. Здесь перечислены
команды из [Taskfile движка](https://github.com/mirmik/termin/blob/master/Taskfile.yml).
Список всех команд в вашей копии репозитория покажет `task --list-all`,
определение одной команды без запуска — `task --summary ИМЯ`.

В столбце «Хост» указано, где Task разрешает запустить команду.
Прочерк означает, что у неё [нет такого ограничения](#как-читать-столбец-хост).

<link rel="stylesheet" href="../../stylesheets/lookup.css">
<link rel="stylesheet" href="tasks.css">
<div class="tcatalog" id="termin-tasks" markdown="1">
<div class="tcatalog-tools" hidden>
<label>Поиск по командам и описаниям<input type="search" placeholder="график, WebGPU, test:cpp" autocomplete="off"></label>
<label>Хост<select><option value="all">Все</option><option value="x64">Linux x86-64</option><option value="linux">Другой Linux</option><option value="windows">Windows</option></select></label>
<output aria-live="polite"></output>
<span>В выборку для конкретной системы входят и команды без ограничения хоста.</span>
</div>

## Сборка SDK

| Команда | Хост | Назначение |
| --- | --- | --- |
| `task build` | — | [Полный SDK](../build-system.md) с редактором, плеером и Python в `sdk/` |
| `task build:core` | — | [Core](../embedding/profiles.md) в `sdk-core/`. Можно встроить Python и подключить базовые библиотеки |
| `task build:graphics` | — | [Graphics вместе с Core](../embedding/profiles.md) в `sdk-graphics/`. Графика работает без движка сцен |
| `task build:cpp` | — | [Сборка нативных библиотек](plan.md) без полного цикла подготовки Python |
| `task build:bindings` | — | Сборка нативного кода с [расширениями Python](../embedding/extension.md) |
| `task build:csharp` | — | Генерация и установка [биндингов C#](../embedding/nuget.md) для готовой нативной сборки |
| `task build:wheels` | Linux | [Отдельные колёса](../sdk-python-wheelhouse.md#wheel-dir) Python для библиотек SDK. У [публичного дистрибутива Graphics](../embedding/graphics.md) свой состав |
| `task package:sdk` | Linux x86-64 | Собрать [архив установленного SDK](release.md) и контрольную сумму, проверить распакованную копию. Всё остаётся на этой машине |

## Инструменты и установка

| Команда | Хост | Назначение |
| --- | --- | --- |
| `task toolchain:slang` | — | Установка [Slang](tools.md) заданной версии. Для самой задачи нужен Python SDK или `TERMIN_PYTHON` |
| `task toolchain:web` | Linux | Подготовка Emscripten. С `--print-path` печатает путь к `emsdk` |
| `task toolchain:web-shaders` | Linux | Подготовка Slang и Naga для [веб-шейдеров](../platform/web-package.md) |
| `task install:sdk` | — | [Замена внешней установки](installation.md) из `sdk/`. С `--remove` удаляет её |
| `task sdk:path` | Linux | Добавление `sdk/bin` в [настройки Bash](installation.md) текущего пользователя |
| `task install:packages` | — | Установка пакетов Python через [pip](installation.md). Может изменить текущее окружение |
| `task run` | Linux | Запуск `termin_launcher`. После `--` можно указать [проект](https://mirmik.github.io/termin/termin-app/getting-started/) |
| `task run:python` | — | [Python SDK с исходниками из репозитория](overlay.md). Принимает `-m`, `-c` или файл |
| `task ownership` | — | Сверка принадлежности пакетов [районам](../districts/index.md) |
| `task clean` | — | Удаление результатов сборки. [Предпросмотр](installation.md) с `--dry-run`. С `--include-sdk` затрагивает внешнюю установку |

## Тесты и проверка установки

| Команда | Хост | Назначение |
| --- | --- | --- |
| `task test` | — | [Общая проверка](tests.md). Ключ `--full` расширяет состав тестов, `--process-smoke-only` запускает [отдельные программы](../smoke-checks.md) |
| `task test:cpp` | — | Сборка и запуск C/C++ тестов через [CTest](reports.md) |
| `task test:python:setup` | — | Подготовка [инструментов и таблицы исходников](overlay.md) для выбранного SDK |
| `task test:python` | — | Запуск наборов pytest по [манифесту](https://github.com/mirmik/termin/blob/master/build-system/test-suites.json) или [выбранным путям](tests.md#glb) |
| `task smoke` | — | Две независимые проверки потребителя с установленным и перенесённым SDK |
| `task smoke:installed` | — | Сборка программ для Core с указанным SDK. По умолчанию `sdk/` |
| `task smoke:installed:graphics` | Linux | Сборка графических примеров и отрисовка [галереи](../embedding/gallery.md). По умолчанию `sdk-graphics/` |
| `task smoke:relocated` | — | Повторное подключение библиотек [после переноса](../embedding/move.md) |
| `task smoke:avalonia-positioner` | Linux и Windows | Проверка [сцены с кареткой](../embedding/positioner.md) во внешнем приложении Avalonia |
| `task smoke:wpf-scene` | Windows | Сборка [SceneApp](../embedding/wpf.md), вывод тридцати кадров в WPF через `D3DImage` |
| `task smoke:scaled-normals` | Linux | [Сравнение освещения наклонной поверхности](../render/normals.md) при масштабе родителя и пересчёте геометрии, с объединением мешей и без него |
| `task smoke:present-order` | Linux | [Показ нумерованных кадров](../diagnostics/order.md). Порядок проверяют по внешней записи экрана |
| `task smoke:editor-idle` | Linux | Измерение [загрузки CPU у бездействующего редактора](../editor-idle-smoke.md), отклика на MCP и завершения процесса |

## Проверки исходного кода

| Команда | Хост | Назначение |
| --- | --- | --- |
| `task lint:cpp` | Linux | [clang-tidy](../linting.md) с отдельной базой команд компиляции |
| `task lint:python` | Linux | [Ruff](../python-linting.md) для дерева или указанных путей |
| `task check:cpp-layout` | Linux | Проверка [порядка полей и методов](../cpp-style.md) в объявлениях классов |
| `task check:duplication` | Linux | Поиск [повторов](../code-duplication.md) в коде с учётом порогов |
| `task check:webgpu-shaders` | Linux | Проверка перевода шейдеров в [WGSL](../platform/web-frame.md) |

## Физика

| Команда | Хост | Назначение |
| --- | --- | --- |
| `task package:physics:mujoco` | Linux x86-64 | Сборка [модуля MuJoCo](../models/mujoco.md) из SDK и `TERMIN_MUJOCO_ROOT` |
| `task test:physics:mujoco` | Linux x86-64 | Сборка того же модуля с тестами, проверка поведения мира и освобождения объектов |
| `task benchmark:physics-small` | — | [Измерения малых механических систем](../districts/physics/measurement.md) на установленных библиотеках |

## Android и Quest

| Команда | Хост | Назначение |
| --- | --- | --- |
| `task build:android` | Linux | Установка нативной части [Android SDK](../platform/android-build.md) для заданного ABI |
| `task build:android:apk` | — | Сборка [APK приложения](../platform/apk.md) с плеером и ресурсами |
| `task build:quest` | — | Сборка [Quest OpenXR](../platform/quest.md) с отдельным кодом вывода в гарнитуру |
| `task android:logcat` | Linux | Чтение журнала [устройства](../platform/android.md) через adb. `--clear` очищает журнал |
| `task android:forward` | Linux | [Подключение профайлера или отладчика графа через ADB](../platform/android.md#adb-forward). По умолчанию перезапускает приложение |

## Браузер

| Команда | Хост | Назначение |
| --- | --- | --- |
| `task build:web` | Linux | Сборка [WebAssembly, просмотрщика и демонстраций](../platform/web-package.md) |
| `task package:web:project` | Linux | Экспорт сцены проекта в самостоятельный [HTML](../platform/web-package.md) для WebGPU и WebGL2 |
| `task package:web:scene` | Linux | Встраивание уже готового пакета для браузера в HTML с просмотрщиком |
| `task test:web` | Linux | Проверка времени жизни [приложения](../platform/web-host.md) в Node.js |
| `task test:web:browser` | Linux | Проверка браузерной сборки в Chromium |
| `task test:web:viewer` | Linux | Запуск [готового HTML](../platform/band.md) в браузере с проверкой кадра и ошибок |
| `task test:web:sprite-flipbook` | Linux | Проверка смены кадров спрайта в готовом HTML |
| `task test:web:deferred-showcase` | Linux | Проверка сцены с [отложенным освещением](../render/deferred.md) для обоих графических API |
| `task test:web:salvage` | Linux | Прохождение демонстрационной миссии из `Termin-Salvage.html` без сервера приложения |

## Пакеты Python и .NET

| Команда | Хост | Назначение |
| --- | --- | --- |
| `task package:graphics:python` | Linux | Сборка [двух колёс Graphics](../embedding/graphics.md) для CPython 3.14 и 3.14t |
| `task package:graphics:python:manylinux` | Linux | Сборка и проверка переносимых колёс manylinux |
| `task package:graphics:nuget` | Windows | Сборка Graphics с D3D11 и упаковка [библиотек .NET](../embedding/nuget.md) |
| `task package:graphics:nuget:installed` | Windows | Упаковка уже собранного Graphics с D3D11 |
| `task test:graphics:nuget` | Windows | Сборка и упаковка Graphics, проверка из приложения с `PackageReference` |
| `task test:graphics:nuget:installed` | Windows | Упаковка установленного Graphics и проверка в отдельном приложении |
| `task stage:engine:nuget` | Linux и Windows | Подготовка нативной и управляемой части [Termin.Engine](../embedding/nuget.md) для одной системы |
| `task package:engine:nuget` | Linux и Windows | Сборка одного пакета из стадий Linux x64 Vulkan и Windows x64 D3D11 |
| `task test:engine:nuget` | Linux и Windows | Проверка внешнего потребителя `Termin.Engine` под текущей ОС |

## Публикация

| Команда | Хост | Назначение |
| --- | --- | --- |
| `task publish:graphics:python` | Linux | Проверка или отправка полного набора колёс `termin-graphics` |
| `task publish:graphics:nuget` | Windows | Сверка или отправка проверенного пакета Graphics |
| `task publish:engine:nuget` | Linux и Windows | Сверка или отправка `Termin.Engine` после проверки на обеих системах |
| `task ci:publish-sdk` | Linux | [Публикация Linux Full](release.md#что-означает-latest-ci). Переносит отдельный тег `sdk-linux-local` и обновляет файлы выпуска |

## Документация

| Команда | Хост | Назначение |
| --- | --- | --- |
| `task docs:search` | — | [Поиск в исходниках справочника](../documentation-system.md#docs-search) без сборки сайта. После `--` укажите имя или несколько слов |
| `task docs:setup` | Linux | Подготовка окружения по [фиксированным версиям](https://github.com/mirmik/termin/blob/master/build-system/python-docs-lock.txt) |
| `task docs:graph` | Linux | Обновление [графа зависимостей](../library-dependencies.md) из исходников и манифестов. `-- --check` сверяет HTML, DOT и JS без записи |
| `task docs:build` | Linux | Строгая сборка [всех публикуемых сайтов](../documentation-system.md) |
| `task docs:offline` | Linux | Пять книг с локальными ссылками на код из рабочей копии. В `build/termin-handbook/` можно открыть `index.html` или забрать `Termin.zip` |
| `task test:docs` | Linux | [Проверка книги в Chromium](../documentation-system.md#проверка-книги) с отключённой сетью. Принимает готовый архив или каталог сайта |
| `task docs:serve` | — | Локальный сервер MkDocs для корневого сайта. В Linux использует окружение `docs:setup`, на Windows нужен установленный MkDocs с темой Material |

## Знак и логотип

| Команда | Хост | Назначение |
| --- | --- | --- |
| `task branding:city` | Linux | Рендер ролика «Город на рассвете» или отдельных кадров с OpenGL и FFmpeg |
| `task branding:icon` | — | Выгрузка значка редактора в PNG, BMP и ICO нескольких размеров |
| `task branding:logo` | — | Воспроизведение объёмной надписи в Blender |
| `task branding:sculpture` | — | Воспроизведение раннего варианта закрученной буквы T в Blender |
| `task branding:t-volume` | — | Воспроизведение буквы T с объёмной задней частью в Blender |

</div>
<script src="../../javascripts/lookup.js" defer></script>

## Поиск из терминала

```bash
task help -- quality
task help -- sdk
task --summary test:cpp
task test:cpp -- --help
```

`task` без аргументов показывает то же меню, что и `task help`.
Если запрос в точности совпадает с названием группы, например `quality`
или `build`, останется вся группа. В остальных случаях
[меню](https://github.com/mirmik/termin/blob/master/scripts/task_menu.py) ищет все слова в имени команды,
английском описании и названии группы.

`--summary` показывает, чему Task поручит работу, без выполнения самой
задачи. После разделителя `--` аргументы уже предназначены задаче.
**Справка `--help` есть не у каждой задачи**. Некоторые вообще не передают
аргументы дальше. Перед очисткой или публикацией стоит посмотреть
`task --summary ИМЯ`.

## Как читать столбец «Хост»

Это ограничение `platforms` в описании задачи. В случае `build:android`
Linux означает систему, на которой идёт сборка. Полученная библиотека
предназначена для Android. Прочерк означает, что Task не отсекает систему до старта.
Необходимые программы и библиотеки проверяются уже при исполнении.

В частности, `task --summary smoke:wpf-scene` показывает запуск проверки
WPF и на Linux. Если добавить подробный вывод и попросить Task лишь
распечатать план, результат на Linux с Task 3.51.1 будет таким.

```text
$ task --verbose --dry smoke:wpf-scene
task: "smoke:wpf-scene" not for current platform - ignored
```

Код завершения равен нулю. Ни одного кадра эта команда не показывает.
У `task --dry build` и `task build -- --dry-run` тоже разная глубина
проверки. Во втором случае уже работает [планировщик SDK](../build-system.md).
