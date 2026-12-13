# Что установлено в Graphics SDK

Слово Graphics встречается на трёх уровнях. У [района](index.md)
18 собственных пакетов. В [профиль](../../embedding/profiles.md)
входит также весь Core. А `find_package(termin_graphics)` обращается
к одной группе библиотек в этой поставке. Например, кодировщик PNG
находится в другом пакете, `termin_image`.

## Сборка

```bash
task build:graphics
task test -- --profile graphics --full --python
```

Первая команда соответствует `task build -- --profile graphics`.
Исходники, инструменты и настройки сборки общие для всего репозитория.
По умолчанию на Linux это `build/Release-graphics/` для промежуточных
файлов и `sdk-graphics/` для результата. Ничего добавлять в уже установленный
`sdk-core/` не нужно. Установка пригодна и на машине, где его никогда
не было.

Когда требуется окно, можно явно выбрать `task build:graphics -- --sdl`.
Есть и сборка `--no-sdl`. При этом у программы, которая просто рисует
без окна, нет необходимости удалять из сборки всю оконную поддержку.
Наличие самого [устройства](../../render/devices.md) и подходящих
[шейдеров](shaders-and-backends.md) по-прежнему важно.

Для Windows и [клиента WPF](../../embedding/wpf.md), использующего
только D3D11, предусмотрен вариант
`task build:graphics -- --no-sdl --no-vulkan --no-opengl`.
Пример с парусами на Vulkan в такой поставке неприменим.
Для [браузера](../../platform/web-package.md) используются другие задачи
сборки и отдельный набор целей.

В команде проверки ключ `--full` относится к [наборам тестов](../../building/tests.md).
Для отдельного запуска Python есть `task test:python:setup -- --profile graphics`
и затем `task test:python -- --profile graphics`. У них собственное
[окружение](../../building/overlay.md) рядом с другими профилями.

## Программа на C++

У [холста с двумя парусами](getting-started/CMakeLists.txt) три явных
зависимости — `termin_base`, `termin_graphics`, `termin_image`.
Для [снимка пустого причала](rendering.md) нужна одна прямая зависимость
`termin_render_core`. За ней уже придут материал, графика и инспекция.

```cmake
cmake_minimum_required(VERSION 3.20)
project(pier LANGUAGES CXX)

find_package(termin CONFIG REQUIRED)
find_package(Python 3.14 EXACT REQUIRED
             COMPONENTS Interpreter Development.Module Development.Embed)
find_package(termin_render_core CONFIG REQUIRED)
add_executable(pier pier.cpp)
target_compile_features(pier PRIVATE cxx_std_20)
target_link_libraries(pier PRIVATE termin_render_core::termin_render_core)
```

В поставке с привязками Python инспекция запрашивает nanobind.
Пакет `termin` даёт CMake подсказки для поиска установленного Python.
В самом `pier.cpp` интерпретатор не запускается.

Рядом лежат [`pier.cpp`](pier/pier.cpp)
и [`CMakeLists.txt`](pier/CMakeLists.txt). Из корня репозитория
их можно собрать отдельно.

```bash
cmake -S docs/districts/graphics/pier -B build/empty-pier -DCMAKE_PREFIX_PATH="$PWD/sdk-graphics"
cmake --build build/empty-pier
build/empty-pier/pier
```

Для отдельного приложения предпочтителен один [корень установки](../../embedding/cmake.md).
Старый путь, попавший в кэш CMake, может незаметно привести к совместному
использованию библиотек разных сборок. Список целей и нужных им
компонентов есть в [указателе](../../embedding/catalog.md). Например,
у `termin_nodegraph` компонент `ui` подключает представление графа,
а для работы с одними узлами и связями достаточно основной цели.

## Программа на Python

```bash
sdk-graphics/bin/termin_python -I examples/graphics-showcase/main.py \
    --headless --output build/showcase.png --report build/showcase.json
```

[Галерея](../../embedding/gallery.md) рисует двенадцать страниц.
У каждой свой результат в отчёте. В файле `showcase.png` видна
последняя, с графиками внутри двух узлов схемы. Для оконного режима
из той же установки с SDL можно убрать все аргументы после `main.py`.
Опции `--frames` и `--seconds` ограничивают продолжительность работы окна.

Интерпретатору в примере доступны [модули профиля](toolbox.md).
В полноценном окружении разработчика импорт `termin.mesh.components`
тоже может пройти. У отдельного Graphics SDK на этом месте должна
быть видна [граница профиля](boundaries.md). `termin.mesh` есть,
компонентов движка в нём нет.

Для установки в уже существующий Python выпускается
[общее колесо Graphics](../../embedding/graphics.md). У него то же
имя `termin-graphics`, что и у одного из местных колёс SDK.
Установить только одноимённый файл из `sdk-graphics/wheels/` и получить
весь набор модулей не удастся.

## Переезд

На Linux `task smoke:installed:graphics` проверяет по умолчанию
`sdk-graphics/`. [Проверка](https://github.com/mirmik/termin/blob/master/scripts/smoke-installed-graphics-consumers)
переносит копию установки во временный каталог, сверяет описи и
убирает посторонние подсказки из окружения.

* [Программа Python](https://github.com/mirmik/termin/blob/master/tests/installed-graphics-consumers/python_consumer.py)
  создаёт GLB, читает его обратно, получает скелет из двух костей и
  клип длиной в секунду. Отдельно проверяет описание материала,
  компиляцию вершинной стадии с `slangc` и упаковку снимка для MCP.
  Для этой последней проверки пиксели даёт маленькая подстановка устройства.
* [Потребитель C++](https://github.com/mirmik/termin/blob/master/tests/installed-graphics-consumers/native_consumer.cpp)
  должен собраться с перенесёнными пакетами и прочитать тот же GLB.
  До настоящей сборки в копии временно скрывают конфигурацию
  `termin_glb`. Успех первой настройки CMake означал бы, что где-то
  доступна ещё одна копия пакета.
* Галерея запускается из отдельной копии примера без дерева исходников
  движка. Здесь уже работает графическое устройство и проверяются
  данные полученных кадров.

При полном успехе в конце будет `Installed relocated Graphics consumers: OK`.
Для проверки собственной установки без переезда полезны
[описание профиля и номера сборок](../../building/artifacts.md).
