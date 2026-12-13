# Почему в списке нет физического мира

В установленном SDK есть функция `get_default_builtin_component_specs()`.
Она вернула 43 имени. Один из самых больших компонентов нашей сцены,
`FEMPhysicsWorldComponent`, в список не попал. При этом движок прекрасно
знает такое имя и может создать по нему [расчётный мир](../../models/world.md).

У `TweenManagerComponent`, которому можно поручить открыть ворота,
обратная история. Имя в списке есть, а небольшая программа на C++
при чтении сцены сообщила, что тип компонента ей неизвестен.

Оба результата легче понять, если посмотреть, **кто читает список**.

## Как тип попал в реестр

Первая остановка при запуске настольного приложения —
[`bootstrap_runtime()`](https://github.com/mirmik/termin/blob/master/engine/termin-bootstrap/src/bootstrap_core.cpp).
Здесь рассматривается полный набор типов. У сокращённых вариантов
[загрузчика пакетов](../../engine/package.md) есть свои настройки.

В числе прочего вызывается
[`register_builtin_physics_fem_component_types()`](https://github.com/mirmik/termin/blob/master/engine/termin-components/termin-components-physics-fem/src/components_bootstrap.cpp).
Первая же строка этой функции регистрирует `FEMPhysicsWorldComponent`.
В реестре уже есть фабрика. По тому же пути собственной библиотеки
зарегистрирована камера. Классов Python для этого ещё не понадобилось.

Дальше у программ с Python есть два дополнительных дела.

1. Встроенный компонент может быть [написан на Python](https://mirmik.github.io/termin/termin-scene/components/).
   Примером служит [`TweenManagerComponent`](https://github.com/mirmik/termin/blob/master/engine/termin-components/termin-components-tween/python/termin/tween_components/component.py).
   Его класс нужно опубликовать вместе с фабрикой.
2. У уже известного типа может быть класс Python для работы с ним.
   Когда программа запросит компонент камеры, ей пригодятся свойства
   и методы именно [камеры](../../render/camera.md).
   Нужно установить соответствие между именем типа и этим классом.

Для этой части работы и нужен [список](https://github.com/mirmik/termin/blob/master/engine/termin-default-assets/python/termin/default_assets/builtin_types.py).
Каждая запись даёт имя модуля и имя класса.
[`bootstrap_player()`](https://github.com/mirmik/termin/blob/master/engine/termin-bootstrap/python/termin/bootstrap/__init__.py)
после нативной инициализации импортирует классы, собирает наследников
`PythonComponent` и публикует их с владельцем `termin-builtin-python`.
Затем `bind_class_projection` сопоставляет с реестром **все** классы
списка. У `bootstrap_editor()` та же стадия. Если модуль не предоставил
нужный класс или привязка не удалась, запуск прерывается с `RuntimeError`.

## Три имени в трёх процессах

В каждом столбце таблицы новый процесс с одним и тем же полным SDK.
Программа вызывала `ComponentRegistry.instance().has(name)`.
До запуска и после завершения у `CameraComponent` ответ `False`.

| Компонент | Есть в списке | `bootstrap_runtime` | `bootstrap_player` | `bootstrap_editor` |
| --- | :---: | :---: | :---: | :---: |
| `CameraComponent` | Да | Да | Да | Да |
| `TweenManagerComponent` | Да | Нет | Да | Да |
| `FEMPhysicsWorldComponent` | Нет | Да | Да | Да |
| Сколько имён **из списка** нашлось | 43 | 28 | 43 | 43 |

Последняя строка зависит от состава установки. В ней посчитано
пересечение двух множеств. По числу 43 нельзя судить о полном числе
фабрик, доступных сцене.

```python
from termin.bootstrap import bootstrap_player as start, shutdown_player as stop
from termin.default_assets.builtin_types import get_default_builtin_component_specs
from termin.scene import ComponentRegistry

registry = ComponentRegistry.instance()
names = {name for _, name in get_default_builtin_component_specs()}
print("CameraComponent", registry.has("CameraComponent"))
start()
try:
    registered = {name for name in names if registry.has(name)}
    print("found", len(registered), "of", len(names))
    for name in ("CameraComponent", "TweenManagerComponent", "FEMPhysicsWorldComponent"):
        print(name, name in names, registry.has(name))
finally:
    stop()
print("CameraComponent", registry.has("CameraComponent"))
```

[Этот файл](registry/probe.py) можно запустить через
`sdk/bin/termin_python -I docs/districts/engine/registry/probe.py`.
Для двух других измерений в первой строке меняется пара функций
на `bootstrap_runtime`/`shutdown_runtime` или
`bootstrap_editor`/`shutdown_editor`. Инициализация действует на весь
процесс. Создание второго `EngineCore` не очистит реестры первого.

## Одна створка в двух процессах

[Первая программа](registry/gate.cpp) читает документ всего с одной
сущностью `Door`. У неё один компонент. При запуске через
`termin::bootstrap::bootstrap_runtime()` движок сообщает
`Unknown component type: TweenManagerComponent (creating placeholder)`.
На узле теперь [заместитель](https://mirmik.github.io/termin/termin-scene/unknown/) с полем
`original_type`. В памяти у экземпляра тип `UnknownComponent`,
а в только что записанном файле опять стоит исходное имя.

```json
{"type": "TweenManagerComponent", "source_id": "door-slide", "data": {}}
```

[Вторая программа](registry/open_gate.py) вызывает `bootstrap_player()`
и читает **файл первой**. На том же месте в дереве теперь работает
экземпляр `TweenManagerComponent`. Программа поручает ему
[сдвинуть створку на четыре метра](../../animation/tween.md)
и трижды читает координату.

Для сборки [первой программы](registry/CMakeLists.txt) подойдут
обе [установки SDK](sdk.md). Для второй нужен Python полного SDK.
Команды из корня репозитория на Linux перезапишут `build/gate/door.json`.

```bash
cmake -S docs/districts/engine/registry -B build/gate \
    -DCMAKE_PREFIX_PATH="$PWD/sdk"
cmake --build build/gate
./build/gate/gate build/gate/door.json
sdk/bin/termin_python -I docs/districts/engine/registry/open_gate.py build/gate/door.json
```

```text
UnknownComponent: TweenManagerComponent
TweenManagerComponent 0.0
TweenManagerComponent 2.0
TweenManagerComponent 4.0
```

Обе программы согласны, какой компонент описан в файле. Первая
просто не умеет исполнить его код. В самом документе нет ни очереди
переходов, ни приказа открыть ворота. Команду `move` вторая программа
даёт уже **после** загрузки. Если прежняя версия записала в поле
`type` само имя `UnknownComponent`, по такой записи исходное имя
определить уже нельзя.

## Если компонент не появился

[Имя в документе](https://mirmik.github.io/termin/termin-scene/unknown/) сверяют с реестром **в том
процессе, который загрузил сцену**. Для класса проекта важно также,
успел ли [владелец модуля](https://mirmik.github.io/termin/termin-modules/python/) опубликовать его
к моменту чтения и что осталось после перезагрузки. При наличии
зарегистрированного заместителя `UnknownComponent` запись неизвестного
типа может дождаться нового класса. За это время у неё не будет
поведения исходного компонента.

Другой список из того же файла, `get_default_builtin_frame_pass_specs()`,
относится к [проходам конвейера](../../render/pipelines.md).
Прежде чем привязать класс Python, процедура проверяет наличие
дескриптора в реестре проходов. Простого объявления класса здесь
тоже недостаточно.

[Проверки повторного запуска](https://github.com/mirmik/termin/blob/master/engine/termin-bootstrap/tests/test_bootstrap_api.py) ·
[Кто завершает работу реестров](sdk.md) ·
[Время жизни компонентов](https://mirmik.github.io/termin/termin-scene/lifecycle/)
