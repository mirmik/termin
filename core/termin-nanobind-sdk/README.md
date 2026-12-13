# termin-nanobind-sdk

Пакет устанавливает в SDK общую библиотеку для расширений Python,
заголовки, исходники и конфигурацию CMake. В Linux для CPython 3.14
это `libnanobind.so`, для 3.14t — `libnanobind-ft.so`.
[Справочник пакета](docs/index.md) описывает также загрузку библиотек.

`nanobind` собирается один раз для всех пакетов. Расширения используют
`NB_SHARED` и ABI установленного CPython. Запросы `NB_STATIC`,
`STABLE_ABI` или собственного `NB_DOMAIN` прерывают конфигурацию.

## Локальная сборка

Из корня репозитория `task build -- --profile core` собирает комплект
с этой библиотекой в `sdk-core/`. В [профили Graphics и Full](../../docs/embedding/profiles.md)
пакет тоже входит. Версия CPython и окружение для компиляции описаны
в [справке о сборке](../../docs/building/tools.md).

У внешнего модуля поиск Python предшествует поиску nanobind.

```cmake
find_package(Python 3.14 EXACT REQUIRED COMPONENTS Interpreter Development.Module)
find_package(nanobind CONFIG REQUIRED)
nanobind_add_module(harbor NB_SHARED module.cpp)
```

Установленный пакет сверит версию, `SOABI` и признак свободнопоточной
сборки с ABI библиотеки. Вручную задавать `FREE_THREADED` не требуется.
Библиотеке C++, в которой нет собственного `NB_MODULE`, доступен
`termin_nanobind_link_runtime(my_bridge PUBLIC)`. Полный пример —
[один Vec3 для двух модулей](../../docs/embedding/extension.md).

## Артефакт SDK

В [настольной сборке CI](../../.github/workflows/ci.yml) стадия
`build-bindings` получает `sdk-cpp` и передаёт дальше `sdk-full`.
Заголовки, конфигурация CMake и библиотека nanobind путешествуют
вместе с остальными файлами SDK. При установке только дистрибутива
Python `termin-nanobind` эти файлы не появляются.
