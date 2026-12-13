# Откуда взялась зависимость

В [окружении `termin-tween`](library-dependencies.html?module=termin-tween)
две стрелки соединяют библиотеку анимации и компонент сцены. Одна
идёт от компонента к библиотеке. Вторая ведёт обратно. Если обе
стрелки означают «требуется при установке», как удалось собрать
[Graphics SDK](districts/graphics/sdk.md) без движка сцен?

**[Открыть карту модулей](library-dependencies.html)** ·
[Обзор в SVG](library-dependencies.svg) ·
[PNG](library-dependencies.png) ·
[Исходник для Graphviz](library-dependencies.dot)

## Две стрелки

История первой стрелки начинается в [описании компонента](https://github.com/mirmik/termin/blob/master/engine/termin-components/termin-components-tween/setup.py).
В нём два требования к установке, `termin-scene` и `termin-tween`.
В [реализации](https://github.com/mirmik/termin/blob/master/engine/termin-components/termin-components-tween/python/termin/tween_components/component.py)
рядом стоят импорты из обеих библиотек. Так в движке появляется
компонент, который на каждом шаге обновляет состояние анимации.

Обратная стрелка начинается в
[последних строках `termin.tween`](https://github.com/mirmik/termin/blob/master/graphics/termin-tween/python/termin/tween/__init__.py).
Прежде к компоненту обращались через этот модуль. Ради совместимости
модуль до сих пор умеет отвечать на запрос имени `TweenManagerComponent`.
Только в этот момент он заглядывает в `termin.tween_components`.
В полном SDK у старого и нового имён один адресат.

```python
from termin.tween import TweenManagerComponent as OldName
from termin.tween_components import TweenManagerComponent

assert OldName is TweenManagerComponent
```

В отдельном Graphics SDK доступны `Ease`, `Tween`, `TweenManager`
и остальные имена из `termin.tween.__all__`. Запросить старое
имя компонента здесь тоже можно. Ответом будет `ModuleNotFoundError`.
Самой библиотеке для установки достаточно
[одного `termin-base`](https://github.com/mirmik/termin/blob/master/graphics/termin-tween/setup.py).

Есть и третья стрелка, от `termin-tween` прямо к `termin-scene`.
Откройте под именем соседа строку «Импорт».
Она ведёт к [двум именам в `manager.py`](https://github.com/mirmik/termin/blob/master/graphics/termin-tween/python/termin/tween/manager.py).
`Entity` и `GeneralTransform3` помогают проверить аннотации типов.
При исполнении программы условие `if TYPE_CHECKING` ложно.

## Как читать карту

Стрелка идёт **от потребителя к зависимости**. Для каждой пары
модулей у неё бывает несколько оснований. Переключатель «Источник»
оставляет на схеме только выбранный вид связи. Если выбрать «Установка»,
от `termin-tween` останется один выход.

| Источник | Что нашлось в дереве исходников |
| --- | --- |
| CMake | Запрос пакета или упоминание цели в `target_link_libraries`. В расчёт попадают и условные ветви |
| Установка | Внутренний дистрибутив в `install_requires` файла `setup.py` или в `project.dependencies` файла `pyproject.toml` |
| Импорты | Оператор `import` или `from … import` в Python, в том числе внутри функций, под условием и в `try` |

В списках под выбранным модулем всегда видны прямые соседи
для этого источника. Под каждым именем раскрывается по одному
свидетельству каждого вида. У импорта есть и номер строки. Имена
в списках и прямоугольники на схеме переносят выбор к соседу.
Выбор можно передать вместе с адресом страницы.

Флажки меняют направления обхода на рисунке. При глубине больше
одного шага схема показывает кратчайшие пути до соседей, затем
до их соседей и так далее. Участник цикла может оказаться
по обе стороны от исходной точки. На рисунке ему отводится одно место
с пометкой «в обе стороны». Масштаб меняют колёсиком или кнопками,
за свободное поле схему можно передвинуть.

## Почему на бумаге стрелок меньше

У [`termin-web-core`](library-dependencies.html?module=termin-web-core)
одиннадцать прямых связей. Их можно пересчитать прямо в
[вызове `target_link_libraries`](https://github.com/mirmik/termin/blob/master/platform/termin-web-core/CMakeLists.txt).
На [общем рисунке](library-dependencies.svg) из этого прямоугольника
выходит всего одна стрелка, к `termin-runtime`.

В обзорной схеме прямую стрелку можно снять, если по оставшимся
стрелкам по-прежнему удаётся дойти до её конца. На каждом шаге
решение принимается заново. Иначе из двух соседей, которые
ссылаются друг на друга и оба ведут к третьему, легко убрать
сразу оба выхода. В циклах результат зависит от порядка обхода.
Для воспроизводимости пары имён рассматриваются по алфавиту.

В обзоре объединены все три источника. Путь может начаться в CMake,
продолжиться через требования колеса и закончиться внутри функции
на Python. Для ответа на вопрос «кто прямо линкуется с `termin-mesh`»
нужен список потребителей в режиме
[CMake у `termin-mesh`](library-dependencies.html?module=termin-mesh&kind=cmake).
Что на самом деле загрузилось в процесс, видно в другом исследовании
[о появлении Vulkan в физике](building/chain.md).

## Границы и обновление

На карте 84 пакета [шести районов](districts/index.md).
Ещё две точки есть в [каталоге модулей](https://github.com/mirmik/termin/blob/master/build-system/modules.json)
вне районов. Это `termin-csharp` и приложение `graphics-showcase`.
Общий каталог `termin-components` объединяет несколько пакетов.
В граф входят сами пакеты. Для привязки дистрибутивов к каталогам
служит [реестр Python](https://github.com/mirmik/termin/blob/master/build-system/packages.json).
Так, у `tcplot` имя для установки — `termin-plot`.

[Генератор](https://github.com/mirmik/termin/blob/master/scripts/gen-dependency-graph.py) читает объявления
и синтаксические деревья. Он не конфигурирует CMake и не исполняет
изучаемые модули. В частности, ему могут быть неизвестны цели
с вычисляемыми именами, загрузка через `importlib` и выбор плагина
по содержимому проекта. Тестовые программы, внешние поставщики
и необязательные зависимости из `extras` в задачу карты не входят.
Состав конкретного SDK задаёт [профиль](embedding/profiles.md).

Команды запускают из корня репозитория в Linux. Для чтения TOML
нужен Python 3.11 или новее либо Python 3.10 с `tomli`.
Для выпуска изображений нужен `dot` из Graphviz.

```bash
task docs:graph -- --check
task docs:graph
```

Первая команда заново вычисляет граф в памяти и сверяет HTML, DOT
и данные для [таблицы районов](districts/index.md#направление-движения)
с файлами в `docs/`. Расхождение даёт ненулевой код возврата.
Вторая перезаписывает эти три файла, SVG и PNG. У автономного HTML
все данные уже внутри. Для просмотра не нужны сервер и сеть.
Ссылки на реализацию открывают ветку `master` на GitHub, где
после следующей правки номера строк могут измениться.

Отдельный вариант для разбора связей можно сохранить рядом со сборкой.

```bash
task docs:graph -- --output-dir build/graph --show-namespace --all-direct --no-render
```

`--show-namespace` добавляет узел `termin` и отмечает модули,
которые наполняют это пространство имён. `--all-direct` сохраняет
в DOT все прямые стрелки. Интерактивная карта получает их всегда.
`--no-render` оставляет HTML, DOT и данные JS и обходится без Graphviz.
