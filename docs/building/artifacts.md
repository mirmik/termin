# Номер сборки и контрольные суммы

Короткое число в конце версии `termin-base` относится ко всей
нативной части Python SDK. Если пересобрать одну библиотеку
робототехники, номер может измениться и у геометрии, хотя в ней
самой остались прежними все байты. Так можно узнать, из какой
поставки взяли колесо, даже когда рядом нет остальных.

В одной из проверенных сборок это выглядело так.

| Дистрибутив | Версия |
| --- | --- |
| `termin-base` | `0.5.8+sdk92514fd80e282ba7a0a3` |
| `termin-robotics` | `0.5.8+sdk92514fd80e282ba7a0a3` |
| `termin-mcp` | `0.5.8` |

В последнем колесе только Python. У него нет
[суффикса нативной сборки](https://github.com/mirmik/termin/blob/master/core/termin-build-tools/termin_build/versioning.py).
В [полном профиле](../embedding/profiles.md) на Linux такой суффикс
получили 42 дистрибутива из 64 дистрибутивов Termin.

## Два номера за одну сборку

[Сборщик](https://github.com/mirmik/termin/blob/master/core/termin-build-tools/termin_build/sdk_artifact_publication.py)
составляет два списка. В обоих описано одно и то же расширение
`termin.robotics._robotics_native` и одна и та же цель CMake
`_robotics_native`.

| | В дереве сборки | В SDK |
| --- | --- | --- |
| Файл | `build/Release/termin-build-artifacts.json` | `sdk/termin-artifacts.json` |
| Вид манифеста | `termin-build-artifacts` | `termin-sdk-artifacts` |
| Путь к модулю | Абсолютный, к результату компоновки | Относительно корня SDK |
| Контрольная сумма | До установки | После установки |
| Вложенные файлы `runtime_dependencies` | Список пуст | Библиотеки SDK с путями и контрольными суммами |

Эти списки имеют право дать **разные** значения `native_build_id`.
Во-первых, при установке [могут измениться байты](bytes.md)
самого расширения. Во-вторых, в SDK к нему добавляются
[библиотеки, от которых оно зависит](chain.md). Даже в Core, где
все четыре пары расширений совпали побайтно, получилось два номера.

При [сверке](https://github.com/mirmik/termin/blob/master/core/termin-build-tools/termin_build/sdk_verification.py)
между списками должны совпасть ABI Python и множество пар
«имя расширения, цель CMake». Для каждого списка отдельно проверяются
его файлы. Установленный SDK можно проверять и после
[переезда](../embedding/move.md), когда дерево сборки уже недоступно.

## Что входит в номер

У [`compute_native_build_id`](https://github.com/mirmik/termin/blob/master/core/termin-build-tools/termin_build/artifact_manifest.py)
два источника данных. Первый — каноническая запись ABI Python в JSON.
Второй — множество пар из имени и контрольной суммы SHA-256.
У расширения имя имеет вид `extension:termin.robotics._robotics_native`,
у библиотеки — `runtime:lib/libtermin_robotics.so.0`. Если на одну
библиотеку ссылаются сорок расширений, одинаковая пара войдёт один раз.

Пары упорядочены лексикографически. В поток SHA-256 поступают
`python-abi`, запись ABI, затем для каждой пары имя и контрольная
сумма в шестнадцатеричной записи. После каждого поля идёт нулевой байт.
Первые 20 шестнадцатеричных цифр результата образуют `native_build_id`.

В этом вычислении нет ни номера коммита, ни содержимого исходников
Python, ни даты. Адрес корня установки тоже не подаётся на вход.
Путь, зашитый компоновщиком внутрь самой библиотеки, повлиять на
её контрольную сумму, конечно, может. Имена внешних библиотек
в `external_runtime_dependencies` сами по себе в номер не входят.
Системный загрузчик может найти под тем же именем другую версию файла.

## Как проверить один модуль

Этот фрагмент рассчитан на `sdk/bin/termin_python` полной поставки.

```python
from termin_build.artifact_manifest import load_selected_manifest

manifest = load_selected_manifest()
module = manifest.resolve_extension(
    "termin.robotics._robotics_native", expected_target="_robotics_native"
)
print(manifest.native_build_id)
print(module.path.name)
for dependency in module.runtime_dependencies:
    print(dependency.name)
```

В проверенной сборке Linux в списке оказались `libnanobind-ft.so`,
`libtermin_robotics.so.0` и `libtermin_qopt.so.0`.
Системных `libc` и `libstdc++` в нём нет.

* `load_selected_manifest()` сначала смотрит на
  `TERMIN_ARTIFACT_MANIFEST`. Явно указанный файл имеет приоритет
  над `termin-artifacts.json` в `TERMIN_SDK`. При чтении пересчитывается
  номер по данным самого манифеста.
* `resolve_extension()` требует ровно одну запись с таким именем.
  Она должна описывать расширение Python. Метод проверяет цель,
  если она указана, ABI текущего интерпретатора и контрольные суммы
  **на диске** у модуля и его библиотек. Путь из манифеста SDK
  должен оставаться внутри установки, в том числе после раскрытия ссылок.
  Подходящий файл в другом SDK не участвует в этом поиске.
* `validate_all()` выполняет проверку для каждого расширения.
  При несовпадении возникает `ArtifactManifestError`. В сообщении
  `hash mismatch` напечатаны и ожидаемая, и фактическая суммы.

## Четыре способа испортить копию

У установленного Python есть ещё несколько перечней. Их назначение
удобно различать по тому, какую подмену каждый заметит. Для этого
опыта взята отдельная копия SDK. После каждого изменения исходный
файл возвращался на место.

| Что изменили в копии | Кто обнаружил | Сообщение |
| --- | --- | --- |
| Добавили комментарий в `termin/base/__init__.py` | Проверка `python-runtime-manifest.json` и установленных дистрибутивов | `recorded file hash mismatch` |
| Добавили тот же комментарий в `termin/editor/__init__.py` | Проверка `application-python-payloads.json` | `application payload hash mismatch` |
| Дописали перевод строки в конец архива `termin_base-…whl` | Проверка `wheels/termin-local-wheel-artifacts.json` | `local wheel files do not match their artifact manifest` |
| Подложили расширение робототехники из каталога сборки | `resolve_extension()` по `termin-artifacts.json` | `hash mismatch` |

Вторая строка особенно показательна. Проверка всех 77 установленных
дистрибутивов, включая 13 внешних, при ней прошла. Файл лежит
в том же `site-packages/termin`, но его устанавливает
[приложение](https://github.com/mirmik/termin/blob/master/build-system/application-python-payloads.json).
Ему и принадлежит перечень из 165 файлов с контрольными суммами.

У дистрибутивов есть собственная опись — `RECORD` в каталоге
`.dist-info`. Манифест среды хранит контрольную сумму самой описи,
а [проверяющий код](https://github.com/mirmik/termin/blob/master/core/termin-build-tools/termin_build/sdk_runtime_metadata.py)
сверяет содержимое файлов с её записями. Строки с пустой суммой,
`.pyc` и `.pyo` в эту последнюю проверку не входят. Если один файл
значится в нескольких описях, для одного алгоритма допускается любая
из перечисленных сумм.

Наконец, у `python-runtime-manifest.json` и описи местных колёс
номер нативной сборки уже **должен** совпасть с номером
`termin-artifacts.json` этой установки. У среды сверяются также
ABI и контрольные суммы `sdk-product.json` и `python-runtime-lock.txt`.
Так [проверка переноса](../embedding/move.md) обнаруживает случай,
когда к целой и исправной папке библиотек приставили столь же исправный
Python из соседней сборки.

При [упаковке для передачи](release.md) у этого комплекта появляются
ещё два признака — ревизия исходников в момент упаковки и контрольная
сумма всего архива.
