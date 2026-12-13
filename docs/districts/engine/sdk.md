# Как запустить Engine в своей программе

У программы на C++ и у редактора может быть один и тот же файл сцены,
один и тот же набор нативных библиотек и разные ответы на вопрос,
можно ли создать объект по имени. В приложении важны и **состав
установки**, и **действия при запуске**. Отсутствие регистрации
типа не исправить ещё одной записью в `target_link_libraries`.

## Два вида установки

[Полный профиль](../../embedding/profiles.md) включает Engine.
В [Core](../core/sdk.md) и [Graphics](../graphics/sdk.md) нет
`termin_scene` или `termin_engine`. Профиля с отдельным именем
`engine` тоже нет.

| Команда из корня | Что получается |
| --- | --- |
| `task build` | Полное дерево `sdk/` с приложениями, пакетами CMake, расширениями и согласованной средой Python |
| `task build:cpp` | Нативная стадия. Для самостоятельного приложения C++ её можно выполнить в отдельном дереве, без установки расширений Python |
| `task test -- --full --python` | [Полный набор проверок](../../building/tests.md) после сборки с Python |
| `task test:python:setup` | Подготовка [окружения тестов](../../building/overlay.md) для текущей установки. Для запуска обычных примеров из SDK оно не требуется |

Вторую установку на Linux можно получить в новых каталогах.

```bash
BUILD_DIR="$PWD/build/runtime-cpp" SDK_PREFIX="$PWD/build/runtime-sdk" task build:cpp
```

При смене установки стоит дать и внешнему проекту новый каталог
сборки. В старом кэше [CMake мог запомнить](../../embedding/cmake.md)
абсолютное местоположение отдельных пакетов.

## С какой библиотеки начать

| Задача C++ | `find_package(… CONFIG REQUIRED)` и основная цель |
| --- | --- |
| Сущности и преобразования | `termin_scene` → `termin_scene::termin_scene` |
| Подготовка встроенных типов | `termin_bootstrap` → `termin_bootstrap::termin_bootstrap` |
| Шаг, сеанс, управление выводом | `termin_engine` → `termin_engine::termin_engine` |
| Загрузка готового приложения | `termin_runtime` → `termin_runtime::termin_runtime` |

В [примере с воротами](registry.md) код обращается к сцене через
зависимости `termin_bootstrap`. В [программе с открыткой](../../engine/postcard.md)
к `termin_runtime` добавлена `termin_image` для записи PNG.
Из корня репозитория тот же пример для Linux с Vulkan собирается так.

```bash
cmake -S docs/engine/postcard -B build/native-postcard \
    -DCMAKE_PREFIX_PATH="$PWD/build/runtime-sdk"
cmake --build build/native-postcard
./build/native-postcard/postcard docs/engine/postcard/port.trpkg build/native-postcard/port.png
```

У `postcard` из нативной установки в выводе `ldd` нет Python и
nanobind. Та же программа, собранная с `sdk/`, на проверенной машине
подгрузила в том числе `libtermin_inspect_python`, `libpython3.14t`
и `libnanobind-ft`. В её исходном коде нет вызовов интерпретатора.
На одном и том же устройстве llvmpipe из обоих вариантов получился
одинаковый PNG.

[Цели и имена пакетов](../../embedding/catalog.md) относятся
к библиотекам, доступным потребителю через CMake. В `termin-assets`,
например, реализован пакет Python `termin_assets`. Запросить его
через `find_package(termin_assets)` нельзя.

## Запуск Python из установки

Проверенные пути импорта для полного SDK начинаются с
`termin.scene`, `termin.engine` и `termin.bootstrap`. Вызов
`sdk/bin/termin_python -I` позволяет проверить их без `PYTHONPATH`,
пользовательских пакетов и каталога со скриптом на пути импорта.
[Два катера](cutters/boats.py) можно запустить именно так.

```bash
sdk/bin/termin_python -I docs/districts/engine/cutters/boats.py
```

У `termin.runtime` в этой установке пустой `__all__`.
[Импорт](https://github.com/mirmik/termin/blob/master/engine/termin-runtime/python/termin/runtime/__init__.py)
готовит нативную библиотеку. Описанный выше `RuntimePackageLoader`
предоставлен в C++. У [плеера для исходного проекта](../../engine/headless.md)
другая точка входа Python, `termin.player.HeadlessRuntime`.

## Где заканчивается время жизни

* `bootstrap_runtime()` готовит [реестры](registry.md). При работе
  с компонентами Python программа сама выбирает `bootstrap_player()`
  или `bootstrap_editor()` и парную функцию завершения.
  Внутри уже работающего редактора эту работу берёт на себя приложение.
* `EngineCore.shutdown()` освобождает объекты движка. Вызывать его
  нужно после выхода из `run()`, пока на месте предоставленное
  приложением устройство. [Окна и графическая сессия](../../render/windows.md)
  закрываются со стороны приложения.
* [Пакет](../../engine/package.md) удерживает свои ресурсы до конца
  работы с восстановленными объектами. У [открытки](../../engine/postcard/postcard.cpp)
  можно посмотреть, как согласовано освобождение объектов, переданных
  менеджеру, и самого пакета. В самом конце владелец инициализации
  завершает работу реестров.

Проверки [сеанса и вывода](https://github.com/mirmik/termin/blob/master/engine/termin-engine/tests/test_scene_rendering_lifecycle.py)
и [повторной инициализации](https://github.com/mirmik/termin/blob/master/engine/termin-bootstrap/tests/test_bootstrap_api.py)
можно запустить после подготовки тестов. При этом Python будет
читать файлы и из рабочей копии. Для проверки собственно поставки
годятся отдельные запуски выше.

```bash
task test:python -- engine/termin-bootstrap/tests engine/termin-display/tests/python \
    engine/termin-engine/tests engine/termin-stdlib/tests \
    engine/termin-components/termin-components-render/tests/python
```
