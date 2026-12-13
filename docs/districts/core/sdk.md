# Что установлено в Core SDK

Одну и ту же библиотеку часто ищут под четырьмя именами.
На диске с исходниками это `core/termin-base`. Внешний проект просит
у CMake пакет `termin_base`, затем связывает программу с целью
`tcbase::termin_base`. Для импорта из Python нужны `termin.base`
и `termin.geombase`.

## Библиотеки для C и C++

Внешний проект указывает один корень установки в `CMAKE_PREFIX_PATH`.
Простейший [пример на C](../../embedding/cmake.md) читает версию.
[Программа с тремя огнями](getting-started.md) на C++ пользуется тем
же пакетом, хотя берёт из него совсем другие типы.

| Пакет CMake | Цель | Для чего нужна |
| --- | --- | --- |
| `termin` | `termin::termin` | Базовая библиотека и подсказки для поиска Python установлены конфигурацией пакета |
| `termin_base` | `tcbase::termin_base` | Геометрия, значения, строки, настройки и журнал |
| `termin_dispatch` | `termin_dispatch::termin_dispatch` | Очередь для отложенных вызовов |
| `termin_inspect` | `termin_inspect::termin_inspect` | Общий реестр и доступ к полям |
| `termin_inspect` | `termin_inspect::termin_inspect_python` | Связь реестра с Python |
| `termin_python_host` | `termin_python_host::termin_python_host` | Управление интерпретатором внутри приложения |
| `nanobind` | `nanobind::nanobind-ft` | Общая библиотека для расширений |

У `termin::termin` в `INTERFACE_LINK_LIBRARIES` только
`tcbase::termin_base`. Если программе нужны диспетчер и инспекция,
эти две зависимости объявляют отдельно. В сборке с Python у инспекции
есть зависимость от nanobind. Ниже фрагмент для такой конфигурации.

```cmake
find_package(termin CONFIG REQUIRED)
find_package(Python 3.14 EXACT REQUIRED
             COMPONENTS Interpreter Development.Module Development.Embed)
find_package(termin_dispatch CONFIG REQUIRED)
find_package(termin_inspect CONFIG REQUIRED)

add_executable(port main.cpp)
target_compile_features(port PRIVATE cxx_std_20)
target_link_libraries(port PRIVATE
    tcbase::termin_base
    termin_dispatch::termin_dispatch
    termin_inspect::termin_inspect)
```

В качестве `main.cpp` подходит
[небольшая программа из проверки установки](https://github.com/mirmik/termin/blob/master/tests/installed-core-consumers/native_consumer.cpp).
Она запрашивает версию, ставит в очередь один вызов и проверяет
число типов в реестре до их регистрации.

## Где искать модуль Python

В `sdk-core/bin` лежит `termin_python` (на Windows `termin_python.exe`).
В поставке Linux у него стандартная библиотека в `lib/python3.14t/`
и установленные пакеты в её `site-packages/`. Проверить собственную
установку можно через `sdk-core/bin/termin_python --termin-info`.

```python
import termin.base
import termin.dispatch
import termin.geombase
import termin.inspect
import termin.mcp

print(termin.base.__file__)
print(termin.geombase.Vec3(3, 4, 0).norm())
```

В первом ответе будет путь внутри выбранного SDK. Во втором — `5.0`.
Имя `tcbase` сохранилось в заголовках и у цели CMake. В изолированной
установке `import tcbase` завершается с `ModuleNotFoundError`.

В проверенном комплекте Linux для семи пакетов района оказалось шесть
местных колёс. Три содержат нативные расширения. У `termin_base`
их сразу два, для базовых операций и для геометрии. Ещё по одному
у `termin_dispatch` и `termin_inspect`. Остальные три колеса —
`termin_mcp`, `termin_build_tools` и `termin_nanobind`. Встраивание
через [`termin-python-host`](../../embedding/python-host.md) доступно
как нативная библиотека.

При подключении своего [расширения](../../embedding/extension.md)
важны не только цифры 3.14 в номере Python. Нужен совместимый
свободнопоточный ABI и та же библиотека nanobind. Путь до каждой
части удобно проверять от [выбранного SDK](../../building/installation.md).

## Как установить происхождение

| Откуда сведения | Что проверить |
| --- | --- |
| `sdk-product.json` | Профиль `core`, вид поставки `standalone`, списки обязательных импортов |
| `termin-artifacts.json` | Номер нативной сборки и контрольные суммы установленных файлов из описи |
| `python-runtime-manifest.json` | Совпадение номера с нативной частью, ABI, дистрибутивы и контрольные суммы описания продукта и перечня зависимостей |
| `wheels/termin-local-wheel-artifacts.json` | От какой установки получены [колёса](../../sdk-python-wheelhouse.md) и сохранились ли они без изменений |

В [разборе подмены файлов](../../building/artifacts.md) видно,
почему проверки одного из этих перечней недостаточно. В [опыте
с переездом](../../embedding/move.md) проверяется другое свойство —
способность загрузчика действительно найти тот файл, который мы
только что сверили с описью.
