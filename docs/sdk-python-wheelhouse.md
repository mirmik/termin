# Что установил pip

Из каталога `wheels` полного SDK можно поставить в другое окружение
Python пакет `termin-display`. Установить все его зависимости.
Получить от `pip check` ответ `No broken requirements found`.
И на следующей строке, при `from termin.display import Display`, увидеть
`libtermin_inspect_python.so: cannot open shared object file`.

В этих двух проверках участвуют разные списки зависимостей.
`pip` знает [имена дистрибутивов](python-package-naming.md) из файла
`METADATA`. Загрузчик Linux
читает [имена библиотек](building/chain.md) из расширений Python.
Один список начинается с `termin-display`, второй — с файла
`_display_native.cpython-314t-x86_64-linux-gnu.so`.

## Два вида колёс

| Что нужно программе | Что устанавливается | Где искать нативные библиотеки |
| --- | --- | --- |
| Отдельные модули из готового SDK | Выбранные колёса из `wheels/` вместе с зависимостями | В том же SDK, откуда взяты колёса |
| [Графические библиотеки](embedding/graphics.md) без установки SDK | Одно колесо `termin-graphics`, NumPy и PyYAML | Внутри установленного дистрибутива Graphics |

Часть имён в пространстве `termin` у двух поставок совпадает.
Им нужны разные окружения. Если положить их рядом в один `site-packages`,
два дистрибутива могут записать один файл. При удалении любого из них
`pip` вправе убрать этот файл по своей описи `RECORD`.

В собственном [интерпретаторе SDK](embedding/python.md) пакеты уже
установлены. Повторно ставить их туда не нужно. Ниже речь о программе,
которая пользуется **своим** Python.

## Двенадцать библиотечных пакетов

Для примера нужны `Button` и `Display`. Первый принадлежит Graphics,
второй — движку сцен. Источником для обоих будет [полный SDK](embedding/profiles.md).
Вот рабочая конфигурация на Linux x86-64 с CPython 3.14.6 без GIL.
Команды выполняются из корня репозитория после `task build`. Каталог
для опыта создаётся заново.

```bash
kit="$PWD/sdk"
work=$(mktemp -d)
build/python-runtime/build-env/bin/python -I -m venv "$work/venv"
py="$work/venv/bin/python"
"$py" -I -c 'import sysconfig; print(sysconfig.get_config_var("SOABI"))'
"$py" -I -m pip install --no-index \
  --find-links "$kit/wheels" \
  --find-links "$PWD/build/python-runtime/external-wheels" \
  termin-gui-native termin-display
"$py" -I -m pip check
```

Создать окружение можно и другим интерпретатором с тем же ABI.
В этом опыте его имя — `cpython-314t-x86_64-linux-gnu`.
Для обычного CPython 3.14 без буквы `t` эти расширения не подходят.
Второй каталог даёт `pip` внешние зависимости. Скачанная отдельно
поставка SDK не обязана содержать этот каталог сборщика.

Из двух названных пакетов в версии 0.5.8 получились двенадцать
дистрибутивов Termin. Рядом с ними появились NumPy и PyYAML.
Среди транзитивных зависимостей есть `termin-scene`, `termin-inspect`
и `termin-visual-scene`. Python-кода редактора в этом окружении нет.
Он [доставляется отдельно](building/artifacts.md) в составе полного SDK.

```bash
TERMIN_SDK="$kit" LD_LIBRARY_PATH="$kit/lib" "$py" -I -c \
  'from termin.gui_native import Button; from termin.display import Display; print(Button, Display)'
```

Обе переменные заданы только для этого запуска. `TERMIN_SDK` сообщает
[коду загрузки пакетов](https://github.com/mirmik/termin/blob/master/core/termin-nanobind-sdk/python/termin_nanobind/runtime.py),
где находится установка. Некоторые модули заранее открывают нужные им
библиотеки по найденному пути. У расширения или у его зависимостей
могут быть и другие требования. `LD_LIBRARY_PATH` сообщает системному
загрузчику, где их искать. Значение должно быть известно **при запуске**
процесса. Запись в `os.environ` после старта Python здесь опоздает.

В `sdk/lib` находится и `libpython3.14t.so.1.0`. В этом опыте загрузчик
взял её оттуда же. У интерпретатора окружения и этой библиотеки общее
происхождение. Делать такой путь постоянной настройкой оболочки рискованно.
Он меняет поиск библиотек и для остальных приложений.

## Один меш без редактора

Минимальная зависимость для чтения [документа GLB](assets/glb.md)
и построения выбранного меша — `termin-glb-native`. При установке
только этого пакета с автоматическим разрешением зависимостей
в пустое окружение в нём появились ещё `termin-base`, `termin-mesh`,
`termin-nanobind` и NumPy. Этого состава достаточно для следующего
вызова из корня репозитория с теми же двумя переменными окружения.

```python
from termin.glb.native import NativeGLBDocument

doc = NativeGLBDocument("termin-thirdparty/cgltf/fuzz/data/Box.glb")
part = doc.meshes[0]
mesh = doc.build_mesh(0, "box", convert_to_z_up=False)
print(part.vertex_count, part.index_count, mesh.is_valid)  # 24 36 True
```

Здесь `build_mesh` — метод документа. Модуль `termin.glb.native`
и расширение `termin.glb._glb_native` устанавливает один
[дистрибутив](https://github.com/mirmik/termin/blob/master/graphics/termin-glb-native/setup.py). Для загрузки
сцены целиком, её материалов, скелетов и клипов есть
[`termin-glb`](https://github.com/mirmik/termin/blob/master/graphics/termin-glb/setup.py).

## Проверка за пределами SDK {#origins}

[Сценарий проверки](building/chain/origins.py) читает
`termin-artifacts.json` и оставляет расширения тех дистрибутивов,
которые видны в окружении. Для каждого он запускает новый Python.
Модуль должен прийти из проверяемого окружения, а одноимённые
библиотеки SDK — из указанной установки. Источником сведений служит
`ctypes.util.dllist()`. Местоположение собственной `libpython` хоста
в этом режиме не ограничивается.

```bash
LD_LIBRARY_PATH="$kit/lib" "$py" -I docs/building/chain/origins.py --sdk "$kit"
```

В окружении с двумя запрошенными пакетами проверились 14 расширений.
В окружении с одним импортёром GLB — четыре. А если поставить все
библиотечные колёса Termin из Full, получаются сразу три результата.

| Как запустили проверку на Linux | Успешные импорты |
| --- | ---: |
| Внешний Python, задан только `TERMIN_SDK` | 15 из 49 |
| Внешний Python, указан также `LD_LIBRARY_PATH` | 49 из 49 |
| [Интерпретатор из SDK](embedding/move.md#origins) с очищенным `LD_LIBRARY_PATH` | 50 из 50 |

Последний модуль принадлежит редактору. Разницу между первыми двумя
строками удобно увидеть на `termin.inspect`. Внутри SDK его
[относительный путь](building/bytes.md) приводит к `sdk/lib`.
В другом окружении та же запись ведёт к `lib` этого окружения.
Файл `libtermin_inspect_python.so` туда никто не устанавливал.

Числа относятся к проверенной сборке. У её 64 дистрибутивов Termin
и 13 пакетов из `python-runtime-lock.txt`, установленных все разом
с `--no-deps`, остались два неудовлетворённых требования.
`termin-pga` объявляет SciPy, а `termin-build-tools` — setuptools.
После установки SciPy 1.18.0 и setuptools 83.0.0 проверка `pip check`
прошла. Эти пакеты есть также в [тестовом окружении](building/overlay.md).
Поэтому удачный импорт в тестах не доказывает полноту поставки.

## Отдельная пересборка колёс {#wheel-dir}

Штатная [сборка SDK](build-system.md) устанавливает библиотеки Python
и оставляет в `wheels/` тот же комплект колёс, из которого их поставила.
На Linux можно попросить сборщик отдельно упаковать пакеты для уже
собранного SDK. Например, чтобы проверить поправленный `setup.py`.

```bash
out=$(mktemp -d)
task build:wheels -- --dry-run --wheel-dir "$out/Port Wheels"
task build:wheels -- --wheel-dir "$out/Port Wheels"
```

Команда принимает `--debug` (`-d`), `--build-type Debug` или
`--build-type Release`. Профиль выбирается через `TERMIN_SDK_PROFILE`.
Например, для `graphics` стандартная пара каталогов —
`build/Release-graphics` и `sdk-graphics`. Место публикации задаётся
через `--wheel-dir`, затем по убыванию приоритета идут `WHEEL_DIR`
и каталог `wheels` самого SDK. Предпросмотр проверяет назначение,
печатает пути и заканчивается до подготовки Python.

**Каталог назначения заменяется целиком.** Для своих файлов нужен
другой каталог. [Сборщик](https://github.com/mirmik/termin/blob/master/core/termin-build-tools/termin_build/local_wheel_artifacts.py)
принимает отсутствующий или пустой каталог, а также прежний комплект
с описью `termin-local-wheel-artifacts.json` и совпадающими
контрольными суммами. ID прежнего SDK вправе отличаться. Лишний файл,
изменённое колесо, символическая ссылка на каталог, рабочая папка
и её предки останавливают замену. Вариант `--force` из старых сценариев
не отменяет этих проверок. В старых версиях пустое значение
`--wheel-dir=` могло выбрать рабочий каталог, а `--dry-run` игнорировался.

Для подготовки комплекта `pip wheel` работает в отдельном каталоге.
Перед заменой содержимое назначения проверяется повторно. Затем
[проверка установки](https://github.com/mirmik/termin/blob/master/core/termin-build-tools/termin_build/sdk_wheel_pipeline.py)
копирует несколько характерных колёс профиля во временный каталог
через `pip install --no-deps`. Проверка выполняется **после** замены.
Отказ этой последней операции уже не возвращает предыдущий комплект.

Установка библиотек в сам Python SDK в эту команду не входит.
После изменения исходников могут оказаться разными код в колесе,
код в установленной среде и код, который видит
[проверка из рабочего дерева](building/overlay.md).
