# Что проверил task test

У `task test -- --profile full` и `task test -- --full` разные
намерения. Первая команда указывает, **какой продукт** предстоит
проверять. Вторая расширяет **состав проверок**. Обычный прогон
полного SDK вполне может закончиться, ни разу не запустив редактор.

Для общего прогона со встроенным Python после [сборки SDK](../build-system.md)
служат две команды.

```bash
task test -- --python
task test -- --full --python
```

Второй запуск на Linux включает тесты с окнами и отдельные
[процессы редактора](../smoke-checks.md). На Windows у него свой
набор проверок D3D11. По умолчанию выбирается `windows-d3d11-bound`.
Состав обоих прогонов зависит ещё и от возможностей машины.
Его можно восстановить по [отчётам CTest](reports.md).

## Три источника кода

Тест C++ линкуется с библиотекой в дереве сборки. Тест Python может
одновременно читать файл `.py` из рабочего каталога и загружать
расширение из установленного SDK. Наконец, редактор в проверке
горячей перезагрузки — самостоятельная программа из этого SDK.

Пусть у сущности появился новый метод. Если изменились C++ и биндинг,
первый тест уже может работать, а второй всё ещё увидит прежний
набор методов. Если поменялся только код редактора на Python,
вполне возможен успех первых двух проверок со старым поведением
в третьей. Команда `task test` умеет собрать тестовые цели
и освежить [таблицу импортов](overlay.md). Установку SDK обновляет
`task build`. Эти две задачи пользуются общим деревом CMake.
Запускать их следует по очереди.

| Что требуется | Команда после соответствующей сборки |
| --- | --- |
| Только C/C++, без биндингов Python | `task test:cpp -- --no-python` |
| C/C++ вместе с тестами биндингов | `task test:cpp -- --python` |
| Только наборы Python полного SDK | `task test:python` |
| Обычный прогон отдельного Graphics SDK | `task test -- --profile graphics --python` |
| Обширный прогон без запуска отдельных программ | `task test -- --full --python --no-process-smoke` |
| Только отдельные программы из установленного SDK | `task test -- --process-smoke-only` |

У самостоятельной команды `task test:python` должна быть готова
[тестовая среда](overlay.md). С её созданием и обновлением справляется
`task test:python:setup`. Для Core и Graphics при обоих вызовах
нужен тот же выбор SDK, например `-- --profile graphics`.

## Как решается судьба Python

В [сценарии Linux](https://github.com/mirmik/termin/blob/master/scripts/test/cpp.sh) без `--python` и `--no-python`
действует сохранённое значение `TERMIN_BUILD_PYTHON`. В чистом
[дереве CMake](https://github.com/mirmik/termin/blob/master/CMakeLists.txt) оно по умолчанию выключено.
Поэтому однажды выполненная команда `task test:cpp -- --no-python`
может изменить состав следующего `task test`. В начале журнала
есть строка `Python bindings`. Выбор `--python` имеет смысл даже
в присутствии готового `sdk/bin/termin_python`.

В общем прогоне неудача нативной части останавливает переход
к Python. При выключенных биндингах пропускаются и pytest,
и проверка отдельных программ. А вот падение одного набора pytest
обычно даёт возможность увидеть результаты остальных. В конце
[общий сценарий](https://github.com/mirmik/termin/blob/master/scripts/test/all.sh) собирает ошибки этапов.
Изолированный запуск `--process-smoke-only` использует уже собранный
SDK, не обращаясь к тестовым целям CMake.

Профиль поставки должен согласовываться с выбранными каталогами.
В частности, `SDK_PREFIX` и `TERMIN_SDK`, если заданы оба, обязаны
указывать на одну установку. Явно переданный `BUILD_DIR` с
`CMakeCache.txt` тоже сообщает профиль. При расхождении
[проверка контекста](https://github.com/mirmik/termin/blob/master/core/termin-build-tools/termin_build/sdk_test_context.py)
прерывает запуск. В режиме `--process-smoke-only` на Linux
`BUILD_DIR` намеренно исключён из этой проверки.

## Почему в одном каталоге 13 тестов, а в другом 180 {#glb}

В одном и том же дереве после `task build` и `task test:python:setup`
получились следующие результаты.

```bash
task test:python -- graphics/termin-glb/tests
task test:python -- graphics/termin-glb
```

Первая команда выполнила 13 тестов. Вторая — те же 13 и ещё 167.
**Все 180 находятся в подкаталоге `tests`.**

Выбор делает [диспетчер наборов](https://github.com/mirmik/termin/blob/master/core/termin-build-tools/termin_build/repository_control.py).
Сначала он ищет владельца переданного пути в
[каталоге проверок](https://github.com/mirmik/termin/blob/master/build-system/test-suites.json).
У `graphics/termin-glb/tests` владелец один, `termin-glb-tests`.
Из своего дерева он исключает три файла. Они требуют полного
движка и принадлежат соседнему набору `termin-glb-full-integration-tests`.

У пути на уровень выше прямого владельца нет. Диспетчер подбирает
все лежащие под ним корни. В этот раз нашлись оба набора.

| Переданный путь внутри `graphics/termin-glb` | Выбор |
| --- | --- |
| Сам пакет | Оба набора, необходим Full SDK |
| `tests` | Общий набор для Graphics и Full |
| `tests/test_glb_loader.py` | Интеграционный набор, только этот файл |
| `tests/test_glb_native_backend.py` | Интеграционный набор, только этот файл |
| `tests/test_glb_native_reference_models.py` | Интеграционный набор, только этот файл |

В частности, так запускается одна проверка [материала по умолчанию](https://github.com/mirmik/termin/blob/master/graphics/termin-glb/tests/test_glb_loader.py).

```bash
task test:python -- graphics/termin-glb/tests/test_glb_loader.py::test_load_gltf_primitive_without_material_uses_default_material
```

Ключ `--full` у `task test:python` снимает фильтр `-m "not full"`.
Если задан путь, границы набора от этого не меняются.
Указание пути, для которого нет набора или нет поддержки
выбранного SDK, приводит к ошибке ещё до запуска pytest.
Здесь передаются имена файлов, каталогов и узлов pytest.
Для произвольного набора ключей самого pytest предназначен
[прямой запуск с таблицей импортов](overlay.md).

## Сколько раз запускается интерпретатор

У каждого набора свой процесс. Так что регистрация нативного класса
в одном наборе не помогает другому пройти проверку. Даже последняя
строка `passed` перед выходом из pytest ещё не решает дела. Если
при завершении процесса nanobind напечатает `nanobind: leaked`,
[обработчик результата](https://github.com/mirmik/termin/blob/master/core/termin-build-tools/termin_build/pytest_orchestration.py)
пометит весь набор как неудачный и покажет участок журнала.

С явными путями процессы идут по очереди. Без путей план строится
целиком. По умолчанию одновременно работает один исполнитель.
`task test:python -- --jobs 3` разрешает три. В общем прогоне
этим управляет `TERMIN_PYTEST_JOBS`. История длительностей хранится
в `build/pytest-cache/suite-durations.json` отдельно для сочетания
профиля тестирования, платформы и SDK. При параллельной работе
длинные наборы получают возможность стартовать раньше остальных.

Ещё одно различие видно в конце журнала. После прогона по плану
[сценарий Python](https://github.com/mirmik/termin/blob/master/scripts/test/python.sh) проверяет граф импортов
в свободнопоточной сборке, в полном SDK создаёт окружение модулей
и регистрирует обе реализации загрузчика, затем запускает
[Ruff](../python-linting.md). При выборе отдельных путей этих
дополнительных проверок нет.

На Linux `TERMIN_TEST_EXECUTION_MANIFEST` задаёт путь для записи
итога планового запуска pytest. Уровень детализации — **набор**.
В одном таком отчёте было 68 выполненных наборов и ни одного
пропущенного. В выводе их процессов нашлись 4 122 пройденных
теста, 21 пропуск и 34 проверки, отсеянные фильтром. Для поиска
пропущенной функции нужен именно вывод pytest.

## Особенности Windows

В [общем сценарии PowerShell](https://github.com/mirmik/termin/blob/master/scripts/test/all.ps1)
`--process-smoke-profile=windows-d3d11` выбирает проверки редактора,
плеера и WPF. В этом режиме нужно ещё сообщить о доступности
`d3d11` через `TERMIN_PROCESS_SMOKE_CAPABILITIES`.
Без явного выбора `--full` в Full SDK вызывает более узкий
`windows-d3d11-bound`. Подробнее об обоих режимах — в
[каталоге проверок](../smoke-checks.md#windows).

Отдельная команда `task test -- --csharp-only` передаёт управление
[проверкам C#](https://github.com/mirmik/termin/blob/master/scripts/test/csharp.ps1) без обычных этапов C++ и Python.
Они рассчитаны на [Graphics SDK с D3D11](../embedding/nuget.md)
и по умолчанию ищут его в `sdk-graphics`.
