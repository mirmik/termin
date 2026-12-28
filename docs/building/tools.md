# Откуда берутся Python и Slang

Первую строку [сборщика](https://github.com/mirmik/termin/blob/master/core/termin-build-tools/termin_build/sdk.py)
должен прочесть Python, который уже есть на машине. Последнюю проверку
импорта пройдёт Python, оказавшийся внутри только что собранного SDK.
Между ними есть ещё один интерпретатор — тот, которым собирали колёса.
У каждого собственный набор пакетов.

## Сборка SDK на Linux и Windows {#что-должно-быть-на-машине}

Здесь перечислены инструменты для настольных сборок x86-64.
В корне репозитория нужен [Taskfile](https://github.com/mirmik/termin/blob/master/Taskfile.yml)
и команда `task` из Go Task 3. Из внешних программ используются также
Git, CMake, компиляторы C и C++ с поддержкой C++20 и Python 3.
Проверенные здесь версии на Linux — Task 3.51.1, CMake 3.28.3,
GCC 13.3 и Python 3.10.19 для запуска сценариев сборки.

В [окружение Ubuntu для CI](https://github.com/mirmik/termin/blob/master/.github/actions/setup-linux-build/action.yml)
к инструментам компиляции добавлены заголовки OpenGL и GLU,
JPEG, PNG, WebP, shaderc, SDL2 и Vulkan, а также драйверы Mesa
для Vulkan. В сценариях установки используются Bash, `make` и `rsync`.
При сборке самого CPython из исходников важны и заголовки библиотек
его стандартных модулей, в частности OpenSSL, zlib, libffi и xz.
Отсутствие такого модуля иногда обнаруживается уже при работе `pip`.

### Как собрать SDK под Windows

Из корня репозитория запустите [`task build`](../build-system.md).
При сборке SDK на Windows задачи вызывают PowerShell. Для генератора Visual Studio
нужны средства разработки C++ и MSBuild. Для стадии [C#](../embedding/csharp.md)
нужны SWIG и .NET SDK, для [WPF](../embedding/wpf.md) также
соответствующие компоненты Windows. Настольная поставка для D3D11
может быть собрана без Vulkan SDK. Эту конфигурацию использует
[сборка Windows](https://github.com/mirmik/termin/blob/master/.github/workflows/publish-sdk-ci.yml)
с командой `task build -- --no-vulkan --no-opengl`.

### Подмодули Git для всех платформ

Внутри репозитория часть исходников принадлежит подмодулям Git.
Состав начальной проверки задан в [профилях инструментов](https://github.com/mirmik/termin/blob/master/build-system/sdk-doctor-profiles.json).
Например, для cgltf проверяется наличие `cgltf.h`, для Eigen —
`CMakeLists.txt`. [Проверяющий код](https://github.com/mirmik/termin/blob/master/core/termin-build-tools/termin_build/sdk_doctor.py)
умеет инициализировать недостающие подмодули. Для работы без сети
нужны сами исходники, включая вложенные зависимости.

## Первый Python

В [Bash](https://github.com/mirmik/termin/blob/master/scripts/build/sdk.sh) программа запуска выбирается
в порядке `PYTHON_BIN`, `PYTHON_EXECUTABLE`, `python3`, `python`.
В [PowerShell](https://github.com/mirmik/termin/blob/master/scripts/build/sdk.ps1) в конце списка порядок
обратный — `python`, затем `python3`. В путь импорта добавляется
`core/termin-build-tools` из репозитория. Ставить проектные
пакеты в системный Python для этого не нужно.

`task build -- --dry-run` останавливается на этом уровне. Поэтому
план можно получить, даже если на машине пока нет ни одного компилятора
шейдеров и ни одной из целевых версий Python.

## Интерпретатор поставки

[Описание CPython](https://github.com/mirmik/termin/blob/master/build-system/python-toolchain-lock.json) задаёт
версию 3.14.6, вариант, адрес архива и его SHA-256. У обычных
[профилей SDK](../embedding/profiles.md) выбран `cp314t`. Вариант
`cp314` с GIL тоже есть в описании. Он нужен в том числе для
[отдельного колеса Graphics](../embedding/graphics.md).

| Хост | Источник для `cp314t` | Что получается |
| --- | --- | --- |
| Linux x86-64 | `Python-3.14.6.tar.xz` | Сборка с `--disable-gil`, `--enable-shared`, `--with-ensurepip=install` и `--disable-test-modules` |
| Windows x86-64 | Пакет `python-freethreaded` версии 3.14.6 из NuGet | Установка из подкаталога `tools` пакета |

[Подготовка Python](https://github.com/mirmik/termin/blob/master/core/termin-build-tools/termin_build/python_toolchain.py)
сохраняет скачанные архивы в `build/python-toolchain/downloads`.
Установки лежат в соседнем `runtimes`. В имени есть версия, вариант
и отпечаток параметров сборки. Корень обоих каталогов задаётся
переменной `TERMIN_PYTHON_TOOLCHAIN_BUILD_DIR`.

Перед использованием проверяются версия Python, `SOABI`, значение
`Py_GIL_DISABLED` и фактическое состояние GIL в запущенном процессе.
В итоге у расширения будет [тот же ABI](../embedding/extension.md),
что у принимающего его интерпретатора. Сравнение строки `3.14`
само по себе этого не гарантирует.

На Linux собственная компиляция CPython использует `make -j`
с числом процессов по `os.cpu_count()`. Ограничение `BUILD_JOBS`
относится к [сборке Termin](plan.md), эту часть оно не регулирует.

## Чем собирают колёса

От подготовленного интерпретатора создаётся
[отдельное окружение](https://github.com/mirmik/termin/blob/master/core/termin-build-tools/termin_build/sdk_build_support.py).
По умолчанию оно находится в `build/python-runtime/build-env`.
В нём пять [пакетов с точными версиями](https://github.com/mirmik/termin/blob/master/build-system/python-sdk-build-requirements.txt) —
`pip`, `setuptools`, `wheel`, `packaging` и `nanobind`. В частности,
именно отсюда CMake получает nanobind 2.13.0.

В этом окружении важен и путь к исходному интерпретатору.
При несовпадении базы или ABI окружение пересоздаётся.
Переменную `TERMIN_PYTHON_BUILD_ENV` можно использовать для задания
отдельного служебного каталога. Указывать в ней рабочую среду
своего приложения опасно.

У среды исполнения [другой перечень](https://github.com/mirmik/termin/blob/master/build-system/python-runtime-lock.txt).
В нём 13 внешних дистрибутивов. Положение каталогов с колёсами
задаёт `TERMIN_PYTHON_RUNTIME_BUILD_DIR`. В исходной конфигурации
это `build/python-runtime`.

| Подкаталог | Содержимое | Что проверяют |
| --- | --- | --- |
| `external-wheels` | Сторонние зависимости | Комплектность, точные версии и [совместимость тегов колёс](https://github.com/mirmik/termin/blob/master/core/termin-build-tools/termin_build/wheelhouse.py) |
| `termin-wheels` | Локальные дистрибутивы профиля | Содержимое, [контрольные суммы](artifacts.md), ABI и ID нативной сборки |
| `build-env` | Средства сборки | Базу, ABI и копию файла требований. У этого каталога собственная переменная пути |

Перед загрузкой зависимостей сборщик проверяет имеющийся комплект
`external-wheels` по файлу версий, ABI и тегам платформы. Если комплект
подходит, обращение к индексу пакетов для этих зависимостей пропускается.
Если нет, сборщик готовит новый комплект во временном каталоге.
В режиме `TERMIN_PYTHON_RUNTIME_OFFLINE=1` расхождение завершает сборку.

Локальные пакеты собираются при каждом запуске. Они используют уже
собранные биндинги. Сборщик делит пакеты между процессами `pip wheel`
(по умолчанию до восьми) и публикует комплект после проверки всех групп.
Для последовательной сборки используйте `TERMIN_WHEEL_JOBS=1 task build`.

Если изменить только `TERMIN_PYTHON_RUNTIME_BUILD_DIR`, переместятся
два первых каталога. Средства сборки останутся на месте.
Средства [запуска тестов](overlay.md) живут отдельно от всех трёх.

## Два места для Slang

При `task build` нужен компилятор шейдеров на **машине сборки**.
[Подготовка](https://github.com/mirmik/termin/blob/master/core/termin-build-tools/termin_build/slang_toolchain.py)
передаёт установщику `--install-root build/toolchains` и
`--no-configure`. Полученный полный путь к `slangc` поступает
в дочерний процесс через `TERMIN_SLANGC`. Этот шаг предшествует
первой стадии и виден даже в плане Core.

У [самостоятельной задачи](https://github.com/mirmik/termin/blob/master/scripts/install_slang_toolchain.py)
`task toolchain:slang` есть ещё одно назначение. Она может сообщить
редактору, чем компилировать [шейдеры при разработке](../render/artifacts.md).
По умолчанию она записывает полный путь в ключ `Shader/slangCompiler`
общих [настроек Termin](../core/log.md). Для запуска задачи используется
`sdk/bin/termin_python` или переопределение `TERMIN_PYTHON`.

Каталог установки можно задать ключом `--install-root` или переменной
`TERMIN_SLANG_TOOLCHAIN_DIR`. На Linux без них выбирается
`$XDG_DATA_HOME/termin/toolchains` либо `$HOME/.local/share/termin/toolchains`,
на Windows — `%LOCALAPPDATA%/Termin/Toolchains`. Внутри лежит
`slang-2026.5.2` — версия из [описания Slang](https://github.com/mirmik/termin/blob/master/build-system/slang-toolchain-lock.json).
Если компилятор уже есть, установщик проверяет его версию.
При новой установке он сначала сверяет SHA-256 архива.

Так можно узнать путь к компилятору, использованному при сборке,
без скачивания файлов и изменения настроек. Пример для Bash.

```bash
task toolchain:slang -- --install-root "$PWD/build/toolchains" \
  --require-installed --no-configure --print-path
```

В проверках C++ путь к Slang нужен уже при настройке CMake.
Явный `TERMIN_SLANGC` имеет приоритет. На [Linux](https://github.com/mirmik/termin/blob/master/scripts/test/cpp.sh)
тесты предпочитают установленную в `build/toolchains` версию SDK,
чтобы совпадали ключи кеша шейдеров. На [Windows](https://github.com/mirmik/termin/blob/master/scripts/test/cpp.ps1)
сначала проверяются системные пути. При отсутствии системного
компилятора обе команды запрашивают локальный с теми же тремя ключами.
Версия проверяется, скачивания и записи в настройки нет. В Core
и при выключенной сборке встроенных шейдеров этот шаг пропускается.

У [проверок компилятора на Python](https://github.com/mirmik/termin/blob/master/graphics/termin-graphics/tests/python/shaderc_test_helpers.py)
`TERMIN_SHADERC` указывает на программу из выбранного SDK,
`TERMIN_SLANGC` — на внешний компилятор Slang. Без второго
переопределения обычные тесты ищут `slangc` в `PATH`, затем
в `build/toolchains`. У [проверки WebGPU](../builtin-shader-catalog.md)
без явных переопределений оба инструмента, Slang и Naga, берутся
из `build/toolchains` по версиям, закреплённым в репозитории.

## Что значит «без сети»

Каждая из двух переменных с окончанием `OFFLINE` относится к своему
участку работы.

| Условие | Что произойдёт при отсутствии файла |
| --- | --- |
| `TERMIN_PYTHON_TOOLCHAIN_OFFLINE=1` | Вместо загрузки архива CPython сборщик остановится с `offline Python toolchain artifact is missing` |
| `TERMIN_PYTHON_RUNTIME_OFFLINE=1` | Вместо запроса колёс внешних зависимостей сборщик [проверит местный комплект](https://github.com/mirmik/termin/blob/master/core/termin-build-tools/termin_build/sdk_wheel_pipeline.py) и назовёт расхождение |
| `--require-installed` у отдельной задачи Slang | Установщик сообщит, где ожидался компилятор, и завершится без загрузки |

У этих проверок есть существенная разница. В отдельной копии
`external-wheels` мы убрали одно из 13 колёс, NumPy 2.5.1. Сборщик
сообщил, что подходящих колёс ноль. Положили на его место тот же NumPy
для обычного CPython. Файлов снова 13, но теперь перед прежней строкой
есть ещё одна — `Python ABI mismatch: expected cp314t, got cp314`.
Восстановление исходного файла вернуло успех.

Архив Python проверяется **до** выбора готовой копии из `runtimes`.
При подмене файла в `downloads` на несколько произвольных байтов
сборка останавливается с `cached Python toolchain artifact hash mismatch`.
При этом и старый рабочий Python, и уже собранный SDK могут быть исправны.

В следующей команде предполагаются заполненные каталоги, подготовленное
окружение сборки, установленный в дереве сборки Slang и все нужные
подмодули. `PIP_NO_INDEX` дополнительно запрещает обращение `pip`
к индексу. Эти переключатели не изолируют машину от сети. Загрузка
исходников Git, установка Slang и восстановление пакетов .NET управляются
своими инструментами.

```bash
TERMIN_PYTHON_TOOLCHAIN_OFFLINE=1 TERMIN_PYTHON_RUNTIME_OFFLINE=1 \
  PIP_NO_INDEX=1 BUILD_JOBS=6 task build
```
