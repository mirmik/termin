# Сборка и проверка Core

Для проверки Core полезны два разных положения наблюдателя.
Из дерева исходников видны отдельные случаи, вплоть до того,
что будет с [пулом](../../core/storage.md) при отказе выделить
второй из нескольких массивов. Внешнему проекту видна ровно та
часть библиотеки, которую удалось установить. Пропущенного заголовка
хватит, чтобы его сборка остановилась ещё до первого теста.

## Из исходников

`core/` входит в общий репозиторий Termin. Его [файл CMake](https://github.com/mirmik/termin/blob/master/core/CMakeLists.txt)
соединяет пакеты. Версии инструментов, выбор [профиля](../../embedding/profiles.md)
и порядок установки задаются в корне. Оттуда же запускаются команды.

```bash
task build:core
task test -- --profile core --full --python
```

Первая команда эквивалентна `task build -- --profile core`. По умолчанию
на Linux сборка Release остаётся в `build/Release-core/`, а установка —
в `sdk-core/`. При первом запуске понадобятся [инструменты и архивы
для Python](../../building/tools.md). У полного и графического профилей
свои каталоги, можно держать все три рядом.

Во второй команде `--full` относится к [выбору проверок](../../building/tests.md).
Профиль по-прежнему `core`. В отчёте CTest стоит искать имена
нативных тестов, в выводе наборов Python — файлы и варианты тестов.
Число строк двух отчётов напрямую не сопоставимо.

Для работы над одним свойством можно подготовить
[связь с исходниками](../../building/overlay.md) и запускать выбранный файл.

```bash
task test:python:setup -- --profile core
task test:python -- --profile core core/termin-base/tests/python/test_orbit_camera.py
```

Таблица подстановки записана в `build/python-envs/test-core/overlay.json`.
После правки исходника Python повторяют вторую команду. После изменений
в нативной части нужно сначала обновить сам SDK и при изменении его
отпечатка заново подготовить окружение тестов.

## Из другой директории

```bash
SDK_PREFIX="$PWD/sdk-core" task smoke:installed
```

Без `SDK_PREFIX` берётся `sdk/`. Успех с ним говорит о доступности
Core в полном комплекте. Отдельная поставка в этом случае могла
вообще не собираться.

[Проверка](https://github.com/mirmik/termin/blob/master/scripts/smoke-installed-core-consumers) переносит
копию SDK и [исходники потребителей](https://github.com/mirmik/termin/tree/master/tests/installed-core-consumers)
во временный каталог. Из окружения удаляются прежние подсказки для CMake,
Python и Termin. В путь поиска библиотек в начало ставятся `bin/` и
`lib/` копии.

Затем из копии на время убирают каталог `lib/cmake/termin_dispatch/`.
CMake обязан отказать. Если проект всё-таки настроился, диспетчер
нашёлся ещё где-то и опыт с переездом теряет смысл. Сообщение CMake
об отсутствии этого пакета в первой попытке ожидаемо. После возвращения
каталога выполняется новая конфигурация с чистым кэшем.

| Что запускают | Что проверяют |
| --- | --- |
| [Программа на C++](https://github.com/mirmik/termin/blob/master/tests/installed-core-consumers/native_consumer.cpp) | Непустую версию, один отложенный вызов, исходное состояние реестра |
| [Программа со встроенным Python](https://github.com/mirmik/termin/blob/master/tests/installed-core-consumers/python_host_consumer.cpp) | Возможность [инициализировать интерпретатор](../../embedding/python-host.md) из копии SDK |
| [Расширение](https://github.com/mirmik/termin/blob/master/tests/installed-core-consumers/extension.cpp) | Изолированный Python загружает собранный модуль. `core_fixture.probe()` возвращает версию и число 42 |
| Отдельный процесс `termin_python -I` | Доступность `termin.base`, `termin.dispatch`, `termin.inspect`, `termin.mcp` |

Заключительная строка успешной проверки — `Installed relocated Core consumers: OK`.
При разборе своего проекта на этом месте пригодятся [имена целей
CMake](sdk.md) и [способы установить происхождение загруженного файла](../../embedding/move.md).
Проверки приложений полного SDK описаны [отдельно](../../smoke-checks.md).
