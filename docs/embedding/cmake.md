# Как CMake находит Termin

У пакета и у библиотеки могут быть разные имена. Внешняя программа
просит CMake найти `termin_base`. В ответ CMake читает
`lib/cmake/termin_base/termin_baseConfig.cmake` из SDK и узнаёт
о цели `tcbase::termin_base`. В этом имени зафиксированы пути
к заголовкам, файл библиотеки для данной конфигурации и всё, что
потребуется подключить вместе с ней.

```cmake
cmake_minimum_required(VERSION 3.20)
project(Version LANGUAGES C)

find_package(termin_base CONFIG REQUIRED)
add_executable(version main.c)
target_link_libraries(version PRIVATE tcbase::termin_base)
```

Такая программа может быть написана целиком на C.

```c
#include <stdio.h>
#include <tcbase/tc_version.h>

int main(void) {
    puts(tc_version());
    return 0;
}
```

В заголовке [tc_version.h](https://github.com/mirmik/termin/blob/master/core/termin-base/include/tcbase/tc_version.h)
есть также `TC_VERSION_STRING`. Макрос подставляет версию при компиляции.
Функция возвращает версию библиотеки, которую загрузила программа.
Именно поэтому второй вариант полезнее в диагностике.

## Адрес установки

`CMAKE_PREFIX_PATH` указывает корень [поставки](profiles.md).
Для программ из приведённого примера на Linux достаточно передать
при конфигурации `-DCMAKE_PREFIX_PATH=/opt/termin/sdk-core`, если
в этом каталоге находятся `include`, `lib` и `bin`. В проекте
с несколькими внешними зависимостями у переменной может быть
несколько значений.

Уточнить адрес одного пакета можно через `termin_base_DIR`. Это уже
каталог с самим `termin_baseConfig.cmake`. Имена найденных каталогов
сохраняются в `CMakeCache.txt`. После смены SDK проще использовать
новое дерево сборки. Изменение префикса само по себе не сбрасывает
пути, обнаруженные раньше.

Почему одного `termin_base_DIR` часто мало, хорошо видно на примере
[программы для получения кадра](../engine/postcard.md). Её собственный
`CMakeLists.txt` упоминает `termin_runtime` и `termin_image`.
При чтении конфигурации `termin_runtime` CMake запрашивает в том числе
`termin_scene`, `termin_render`, `termin_engine` и базовый компонент
`termin_gui_native`. Им всем нужен доступ к той же установке.

Проверки [Core](https://github.com/mirmik/termin/blob/master/tests/installed-core-consumers/CMakeLists.txt)
и [Graphics](https://github.com/mirmik/termin/blob/master/tests/installed-graphics-consumers/CMakeLists.txt)
задают и общий префикс, и `PATHS` с `NO_DEFAULT_PATH` для своих
прямых запросов. Первый адрес нужен зависимостям. Второй гарантирует,
что при исчезновении проверяемой конфигурации прямой запрос не
переключится молча на соседнюю установку.

## Что даёт общий пакет

[Конфигурация termin](https://github.com/mirmik/termin/blob/master/cmake/terminConfig.cmake.in) существует во всех
трёх профилях. Вызов `find_package(termin CONFIG REQUIRED)` подключает
базовую библиотеку через `termin::termin` и определяет переменные.

| Переменная | Значение |
| --- | --- |
| `TERMIN_SDK_ROOT`, `TERMIN_SDK_PREFIX` | Корень установки |
| `TERMIN_CMAKE_PACKAGE_ROOT` | Его подкаталог `lib/cmake` |
| `TERMIN_SDK_LIB_DIR` | Его подкаталог `lib` |

Общий пакет удобен для [встраивания Python](python-host.md).
Если в поставке есть `termin_python` и единственный каталог заголовков
`include/python3.*`, конфигурация записывает в кэш `Python_EXECUTABLE`
и `Python_INCLUDE_DIR`. При единственной подходящей библиотеке
записывается и `Python_LIBRARY`. Значения задаются с `FORCE`.
Такой вызов должен предшествовать `find_package(Python ...)` в новом
дереве сборки.

Если проект уже выбрал интерпретатор сам, можно явно указать
`Python_EXECUTABLE` и искать конкретные библиотеки Termin.
Оба способа использованы при проверке
[программы с отражением](glint.md).

## Когда нужен компонент

У `termin_display` в полном SDK две разные обязанности. Работа с
[дисплеем](../render/viewports.md) и вывод без окна доступны через
`termin_display::termin_display`. Для окна SDL требуется запрос
`find_package(termin_display CONFIG REQUIRED COMPONENTS window)`.
Успех этого вызова означает, что есть цель `termin_display::window`.
Если поддержка SDL выключена, пакет сообщит об этом уже при
конфигурации проекта.

`termin_nodegraph::core` позволяет работать с узлами и связями
без виджета. Вторая цель, `termin_nodegraph::ui`, появляется
при запросе компонента `ui`. У `termin_gui_native` оконные цели
доступны при запросе `window_input` или `window_adapter`.
Эти различия отмечены в [указателе целей](catalog.md).

В графической поставке, собранной с OpenGL, само обнаружение
`termin_graphics` требует пакета OpenGL. Выбор Vulkan уже запущенной
программой не влияет на этап поиска. За список внешних зависимостей
отвечает [конфигурация установленной библиотеки](https://github.com/mirmik/termin/blob/master/graphics/termin-graphics/cmake/termin_graphicsConfig.cmake.in).

## После компоновки

CMake уже отработал к тому времени, когда процессу впервые понадобится
`tc_version()`. Системный загрузчик находит разделяемую библиотеку
по своим правилам. На Linux при сборке в одном каталоге и установке
в другой у исполняемого файла могут оказаться разные пути поиска.
Этот переход можно проследить у [одной и той же программы до и после
переезда](move.md).
