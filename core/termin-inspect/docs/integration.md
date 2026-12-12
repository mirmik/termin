# Подключение установленного SDK

Библиотека экспортирует цель `termin_inspect::termin_inspect`.
В установке с поддержкой Python её конфигурация CMake также находит
`nanobind`. В таком потребителе интерпретатор и средства разработки
выбирают до импорта пакета. Вариант для текущего SDK с CPython 3.14t
повторяет порядок из [проверки установленного Core](https://github.com/mirmik/termin/blob/master/tests/installed-core-consumers/CMakeLists.txt).

```cmake
cmake_minimum_required(VERSION 3.20)
project(dial LANGUAGES CXX)
find_package(Python 3.14 EXACT REQUIRED
             COMPONENTS Interpreter Development.Module Development.Embed)
find_package(termin_inspect CONFIG REQUIRED)
add_executable(dial main.cpp)
target_compile_features(dial PRIVATE cxx_std_20)
target_link_libraries(dial PRIVATE termin_inspect::termin_inspect)
```

Здесь `main.cpp` — [программа с часами](getting-started.md).
Префикс поиска CMake должен указывать на установленный SDK.
При запуске модули одного процесса должны обращаться к одной
загруженной библиотеке с реестром. Иначе описание, опубликованное
одной частью приложения, может остаться невидимым для другой.

## Порядок запуска

`tc_inspect_kind_core_init()` подключает таблицу реализации C++ и
инициализирует реестр преобразований. В приложении с Python нужен
также работающий интерпретатор. Для полей устанавливается таблица
`tc::init_python_inspect_vtable()`, для преобразования значений —
`tc::init_python_lang_vtable()`. Сохранившийся в C API символ
`tc_inspect_python_adapter_init()` имеет пустую реализацию.

Доменные пакеты добавляют свои `kind` и описания после подключения
базовых реализаций. До выгрузки их кода надо снять принадлежащие им
регистрации и отпустить объекты Python. Очистка общей таблицы
`tc_kind_cleanup` и удаление данных конкретного языка — разные
операции. В работающем движке глобальной очисткой ведает владелец
времени жизни всех этих подсистем.

[Профиль Core](https://mirmik.github.io/termin/districts/core/sdk/) ·
[Точки инициализации](https://github.com/mirmik/termin/blob/master/core/termin-inspect/src/tc_inspect_core_instance.cpp) ·
[Проверка импорта без LD_LIBRARY_PATH](https://github.com/mirmik/termin/blob/master/core/termin-inspect/tests/test_python_import.py)
