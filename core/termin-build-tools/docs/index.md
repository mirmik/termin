# termin-build-tools

Несмотря на имя, `TerminCMakeBuildExt` не запускает CMake.
К моменту, когда `setuptools` приходит за расширением для Python,
компиляция уже закончена. Задача класса — по полному имени модуля
найти проверенный результат в описи, положить его в нужное место
будущего колеса и при необходимости перенести с ним библиотеки.

## Основные области

Дистрибутив `termin-build-tools` устанавливает пакет `termin_build`.
Снаружи репозитория чаще виден его результат — файлы SDK. Для работы
в репозитории команды собраны в [Taskfile](../../../Taskfile.yml).
[План сборки](../../../docs/build-system.md) связывает команды с
модулями пакета.

| Вопрос | Где принимается решение |
| --- | --- |
| Какой пакет принадлежит району и что из него публикуется | [repository_control](../termin_build/repository_control.py) читает [манифесты репозитория](../../../build-system/) |
| Кто определяет состав SDK | [sdk_profiles](../termin_build/sdk_profiles.py) читает [профили](../../../build-system/sdk-profiles.json). У самостоятельной поставки есть собственный Python. Профиль слоя описывает добавления к заданным входным поставкам |
| Какой CPython нужен | [python_toolchain](../termin_build/python_toolchain.py) готовит [выбранную версию](../../../docs/building/tools.md). [python_abi](../termin_build/python_abi.py) проверяет версию, `SOABI` и признаки свободнопоточной сборки |
| Какие файлы уже собраны | [artifact_manifest](../termin_build/artifact_manifest.py) разрешает имена расширений. [Номер нативной сборки](../../../docs/building/artifacts.md) связывает описи и колёса |
| Откуда берутся колёса | [sdk_wheel_pipeline](../termin_build/sdk_wheel_pipeline.py) и [wheelhouse](../termin_build/wheelhouse.py) готовят [комплект для установки](../../../docs/sdk-python-wheelhouse.md) |
| Что осталось в перенесённом SDK | [sdk_verification](../termin_build/sdk_verification.py) проверяет установку. Состав продукта можно прочитать в [sdk-product.json](../termin_build/sdk_profiles.py) без исходного дерева |
| Отчего набор тестов меняется | [ctest_planning](../termin_build/ctest_planning.py) и [pytest_orchestration](../termin_build/pytest_orchestration.py) отвечают за разные части [общей проверки](../../../docs/building/tests.md) |

## Публичный API

Для `setup.py` внутри репозитория существенны три операции.

1. [native_extensions_for_source](../termin_build/setup_helpers.py)
   получает каталог исходников и находит его запись в
   [packages.json](../../../build-system/packages.json). У объектов
   `Extension` пустой список `sources`. Необязательное расширение
   пропускается, если его нет в выбранной описи.
2. [TerminCMakeBuild](../termin_build/cmake_ext.py) ставит `build_ext`
   перед `build_py`. Поэтому модуль уже на месте при упаковке Python.
3. `TerminCMakeBuildExt.build_extension` запрашивает у описи полное
   имя с проверкой ожидаемой цели. После копирования расширения берёт
   перечисленные для него `runtime_dependencies`. Упаковку этих
   библиотек в `lib/` отключает `TERMIN_PIP_BUNDLE_LIBS=0`.

При заданном `TERMIN_ARTIFACT_MANIFEST` читается именно этот файл.
Иначе `TERMIN_SDK` выбирает `termin-artifacts.json` в корне
установки. Указанный, но отсутствующий файл даёт `ArtifactManifestError`,
даже если в другом дереве есть модуль с таким же именем.

Вызовов `setup.py` со ссылкой на `termin_build` самих по себе
недостаточно для независимой сборки изолированным инструментом
PEP 517. В обычной сборке SDK наличие пакета в окружении обеспечивает
[подготовка сборки](../../../docs/building/tools.md). Выбор готовой
библиотеки уже при исполнении программы описан
[отдельно](../../../docs/embedding/loading.md).
