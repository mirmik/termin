# Откуда в физике взялся Vulkan

Вот программа, в которой пока ничего не упало. Даже мяч ещё
не создан.

```python
from termin.physics import RigidBody
from termin.physics_components import RigidBodyComponent
```

После первой строки в адресном пространстве процесса появились
`_physics_native` и `libtermin_physics.so.0.1.0`. После второй —
ещё и `libvulkan.so.1.3.275`. Откуда она там взялась, если
у [твёрдого тела](../physics/body.md) нет даже цвета?

<link rel="stylesheet" href="../bytes/bytes.css">
<link rel="stylesheet" href="chain.css">
<div class="elf-book" id="elf-chain" hidden>
<div class="elf-presets" role="group" aria-label="Примеры связей">
<button type="button" value="_physics_native">Тело</button>
<button type="button" value="_components_physics_native">Компонент</button>
<button type="button" value="_plot_native">График</button>
<button type="button" value="_editor_native">Редактор</button>
</div>
<label>От какого расширения<select id="elf-start"></select></label>
<label>До какой библиотеки<select id="elf-finish"></select></label>
<output aria-live="polite"></output>
<ol aria-label="Кратчайшая цепочка"></ol>
<div class="elf-counts"></div>
<details><summary></summary><div class="elf-callers"></div></details>
</div>
<script defer src="../bytes/sample.js"></script>
<script defer src="chain.js"></script>

Кнопки вверху меняют исходную точку. В двух списках можно выбрать
любое из 50 расширений Python и любое из 80 имён библиотек,
упомянутых в их зависимостях. Ниже показан один из кратчайших путей
в полной сборке Termin на Linux x86-64 с Vulkan и OpenGL.
Внизу можно развернуть обратный указатель.

## Зелёная проволока

На первом шаге [компонент сцены](../physics/scene.md) попадает
в библиотеку `termin_components_physics`. Чтобы рассчитать столкновение,
телу потребуется форма. В сцене ею ведает
[компонент коллайдера](../physics/collider.md).

У него есть и вторая обязанность. В редакторе вокруг коллайдера
можно увидеть зелёную проволочную клетку. Её рисуют даже для
невидимой формы. В методе
[`ColliderComponent::prepare_render`](https://github.com/mirmik/termin/blob/master/engine/termin-components/termin-components-collision/components/collider_component.cpp)
ящик превращается в вызов `wire_box`, сфера — в `wire_sphere`,
а у выпуклой оболочки рисуются отдельные рёбра.

Так в [составе библиотеки коллайдера](https://github.com/mirmik/termin/blob/master/engine/termin-components/termin-components-collision/CMakeLists.txt)
появился `termin_render`. Дальше путь лежит через
[ядро рендеринга](https://github.com/mirmik/termin/blob/master/graphics/termin-render-core/CMakeLists.txt)
к [графической библиотеке](https://github.com/mirmik/termin/blob/master/graphics/termin-graphics/CMakeLists.txt),
в которую в этой сборке вошёл Vulkan.

Это объясняет и момент появления библиотеки. До первого
`prepare_render` дело ещё не дошло. При импорте выполняется
[подготовка зависимостей модуля](https://github.com/mirmik/termin/blob/master/engine/termin-components/termin-components-physics/python/termin/physics_components/rigid_body_component.py).
Загрузчику уже нужны библиотеки, с которыми связан загружаемый код.
Отключение показа коллайдеров в редакторе этого списка не изменит.

## Что увидел процесс

[Проверочный сценарий](chain/imports.py) после каждого импорта
читает `/proc/self/maps` и выбирает относящиеся к вопросу файлы.
Для такого опыта важен свежий процесс. В давно запущенном редакторе
графические библиотеки уже на месте.

```bash
sdk/bin/termin_python -I docs/building/chain/imports.py
TERMIN_BACKEND=opengl sdk/bin/termin_python -I docs/building/chain/imports.py
```

С [выбором OpenGL](../render/devices.md) результат в проверенной
сборке тот же. Загрузка библиотеки Vulkan ещё ничего не говорит
о создании устройства, выборе видеокарты или выполнении команд
на ней. Если для работы достаточно самостоятельного
[`PhysicsWorld`](../physics/world.md), вводить в программу компоненты
сцены не требуется.

Для контроля мы собрали второй полный SDK командой
`task build -- --no-vulkan` в отдельном дереве исходников.
После тех же импортов в нём остались и коллайдер, и рендер, и
`libtermin_graphics2.so.0`. У последней есть запись для
`libOpenGL.so.0`. К `libvulkan.so.1` больше нет пути ни от одного
из 50 расширений. В самом процессе после второго импорта тоже нет
Vulkan. Так различаются [состав сборки](../build-system.md)
и выбор устройства в уже собранной программе.

## Что именно посчитано

У собранного расширения в динамической секции ELF есть записи
`NEEDED`. Они называют библиотеки, которые запросит загрузчик.
У каждой из них свой список. Например,
`termin.robotics._robotics_native` запрашивает `libtermin_robotics.so.0`,
а уже та — `libtermin_qopt.so.0`. В списке самого расширения второе
имя не встретится.

[Сборщик](https://github.com/mirmik/termin/blob/master/core/termin-build-tools/termin_build/sdk_artifact_publication.py)
ищет каждое имя сначала в `lib/` SDK, затем в `bin/`. Для найденного
файла запоминает путь, SHA-256 и продолжает обход. Пройденное имя
второй раз не раскрывает. В списке `runtime_dependencies` оказываются
все найденные библиотеки. В `external_runtime_dependencies` остаются
имена, для которых в этих двух каталогах файла нет. На таком имени
обход заканчивается.

| Имя в этой сборке | Сколько расширений называют его прямо | Сколько до него доходят с учётом всех путей |
| --- | ---: | ---: |
| `libnanobind-ft.so` | 50 | 50 |
| `libtermin_base.so` | 31 | 47 |
| `libtermin_scene.so` | 18 | 26 |
| `libvulkan.so.1` | 0 | 26 |

Например, при проверке отсутствующей библиотеки полезно установить,
кто **непосредственно** её запросил. В случае Vulkan просмотр
`NEEDED` всех пятидесяти расширений не даст ни одного совпадения.
На пути от физического компонента ответ нашёлся в
`libtermin_graphics2.so.0`. В другой части SDK такую же запись
имеет ещё и `libtermin_window.so`.

Сведения для карты собраны [вместе с побайтовым сравнением](bytes.md)
из `readelf -Wd`. Список достижимых имён для каждого расширения
сверен с `termin-artifacts.json`. Внутренних имён оказалось 68,
внешних 12. Плагины, которые программа сама открывает позднее,
вызовы `dlopen` и новые импорты Python на такой карте могут отсутствовать.
Какой файл в самом деле нашёл загрузчик, показывает уже сам процесс.

Если ищете место, где библиотека впервые названа в исходниках,
пригодится [карта прямых связей](../library-dependencies.md).
В ней можно разделить объявления CMake, требования установки
и импорты Python.
