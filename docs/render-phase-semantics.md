# Метка фазы и выбор программы {#render-phase-semantics}

Надпись «Причал 5» можно видеть сквозь стекло и выбирать щелчком мыши.
В первом случае от неё нужны буквы с полупрозрачными краями. Во втором
нужен номер объекта под указателем. Один `WorldTextComponent` участвует
в обеих операциях. У непустой строки в обычной настройке маска фаз
равна **18**. Это сумма битов `transparent` (2) и `id` (16).

## Что обозначает phase_mark {#definition}

Метка фазы сообщает, **какое представление объекта запрашивает проход**.
У меша с материалом это может быть одна из фаз материала. У текста,
линии или специального компонента редактора может быть свой способ
подготовить геометрию для данного прохода.

В файлах проекта фаза записана по имени. В работающем движке
[реестр](https://github.com/mirmik/termin/blob/master/graphics/termin-graphics/src/resources/tc_phase.cpp)
сопоставляет имени один бит. Компонент возвращает маску всех своих
представлений. Таким образом, число 18 у надписи даёт ответ на два
отдельных запроса. У самой фазы со значением 18 нет имени.

## Встроенные имена {#built-in-labels}

| Метка | Бит | Значение | Где встречается |
| --- | ---: | ---: | --- |
| `opaque` | 0 | 1 | Основной цвет непрозрачной поверхности, исходная настройка `ColorPass` |
| `transparent` | 1 | 2 | Полупрозрачные материалы и [текст в мире](render/annotations.md) |
| `normal` | 2 | 4 | `NormalPass`, изображение нормалей |
| `depth` | 3 | 8 | `DepthPass` и `DepthOnlyPass` |
| `id` | 4 | 16 | [`IdPass`](https://github.com/mirmik/termin/blob/master/engine/termin-render-passes/include/termin/render/id_pass.hpp), выбор объекта |
| `shadow` | 5 | 32 | Геометрия, отбрасывающая [тень](render/shadows.md) |
| `ui` | 6 | 64 | Представление интерфейса |
| `editor` | 7 | 128 | Представление для редактора |
| `editor_debug` | 8 | 256 | Отладочная геометрия редактора |
| `editor_debug_transparent` | 9 | 512 | Полупрозрачная отладочная геометрия |

Биты 10–15 оставлены в запасе, 16–63 отданы [фазам проекта](render/items.md#фазы-проекта).
Числа в таблице определены в [`tc_phase.h`](https://github.com/mirmik/termin/blob/master/graphics/termin-graphics/include/tgfx/resources/tc_phase.h).
`tc_phase_find("id")` возвращает `TC_PHASE_ID`. У `tc_phase_find("pick")`
в пустом проекте результат равен нулю. Имя `pick` свободно. Если занять
им третью позицию в проекте, получится новая фаза со значением 262144.
`IdPass` по-прежнему будет запрашивать `id`.

## Какие решения зависят от метки {#allowed-responsibilities}

По метке проход находит участников, выбирает среди предложенных
материалом фаз, может получить особую геометрию части меша или
взять программу выбранной фазы за исходную. Например, у двери
в [снимке сцены](render/items.md#снимок-и-выбор-прохода) есть
два материала и две части. По запросу `opaque` одна часть даст
окрашенную поверхность, другая — латунную. При запросе `shadow`
сборщик найдёт по теневой фазе каждого из двух материалов.

[`tc_phase_mask_contains(mask, phase)`](https://github.com/mirmik/termin/blob/master/graphics/termin-graphics/src/resources/tc_phase.cpp)
проверяет один бит. Вызов с парой `(18, 16)` истинен, с `(18, 18)`
ложен. `tc_phase_is_single` проверяет наличие ровно одного бита
даже у пока безымянной фазы. `tc_phase_name` для нуля, нескольких
битов или свободной позиции возвращает `NULL`.

## Что определяет сам проход {#forbidden-responsibilities}

Из имени `id` нельзя узнать, где в буфере лежит номер объекта.
Для [обычного вызова](https://github.com/mirmik/termin/blob/master/engine/termin-render-passes/src/id_pass.cpp)
проход передаёт матрицу модели в `id_model` и цвет номера в `id_pick`.
При [объединении геометрии](render/visibility.md#когда-несколько-предметов-стали-одним)
у вершин могут быть разные номера. Во входах появляется `a_pick_id`
с семантикой `TEXCOORD7`. Метка остаётся прежней.

Формат вершин, преобразования для статических и скелетных мешей
или растительности, имена ресурсов, входы фрагментной программы
и назначение выходов описываются отдельно. Проход также решает,
нужен ли ему фрагментный код материала. Выбор регистров, наборов
дескрипторов и других мест привязки зависит от [целевого устройства](render/artifacts.md).

## Как фаза доходит до кадра {#current-consumers}

### У материала {#material-routing}

В [файле программы](render/shaders.md#программа-фаза-и-стадия)
`@phase` открывает одну фазу. Список после `@phases` позволяет
одной фазе выступать под разными метками. Если первая запись в
`material.phases` оказалась теневой, выбирать цветную по индексу 0
уже нельзя. Для самого материала важны также [приоритет и состояние
смешивания](render/materials.md#прозрачность-и-метки-фаз).

### У прохода {#pass-routing}

`ColorPass`, `DepthPass`, `DepthOnlyPass` и `NormalPass` дают менять
`phase_mark`. Смена строки у `DepthPass` меняет выбор участников.
Проход по-прежнему строит глубину.
[`GeometryPassBase`](https://github.com/mirmik/termin/blob/master/engine/termin-components/termin-components-render/src/geometry_pass_base.cpp)
проверяет имя и при сборе программ для поставки, и при сборе геометрии.
Пустая строка и незарегистрированное имя прерывают сбор с ошибкой.
Для отбора всей геометрии нужна отдельная политика прохода.

### У планировщика {#shader-contracts}

У `RenderItemTaskPlanningContract` есть поле `phase`. По соседству
раздельно заданы необходимость фазы материала, допустимые виды
преобразования вершин, обязательные данные и то, что предоставляет
проход. Поле `shader_contract` указывает на `MaterialPipelinePassContract`
с требованиями к программе. Эта ссылка нужна только на время планирования.

[Планировщик](https://github.com/mirmik/termin/blob/master/graphics/termin-render-core/include/termin/render/render_item_submission.hpp)
сопоставляет требования с возможностями обработчика данного типа
`RenderItem`. Обработчик выбирает окончательный вариант программы.
Готовая задача `RenderTask` уходит на исполнение. Если подходящий
вариант отсутствует, в [диагностике](render/items.md#что-проверяется-перед-рисованием)
можно различить отказ в самой фазе и отсутствие конкретного входа.

### У компонента {#drawable-abi}

В [`tc_drawable_vtable`](https://github.com/mirmik/termin/blob/master/engine/termin-render/include/core/tc_drawable_protocol.h)
есть три операции. `phase_mask` сообщает о возможных представлениях,
`collect_materials` перечисляет выбранные материалы, а
`collect_render_items` передаёт записи о геометрии. Для смены конечной
программы расширяют планирование соответствующего типа записи.
Компонент не отправляет команды графическому устройству через эту таблицу.

### В инспекторе и коде {#debug-and-editor}

Поле `Phase Mark` позволяет сверить имя с проектом. Для проверки
собственного имени у [компонента надписи](https://github.com/mirmik/termin/blob/master/engine/termin-components/termin-components-render/src/world_text_component.cpp)
достаточно отдельного процесса `termin_python` после `bootstrap_player()`.
В открытом редакторе такую проверку проводить нельзя без учёта текущих
настроек. `configure_project_render_phases` заменяет разом все 48 имён.

```python
from termin.render import configure_project_render_phases, find_render_phase
from termin.render_components import WorldTextComponent

names = [""] * 48
names[2] = "pier.sign"
configure_project_render_phases(names)
try:
    sign = WorldTextComponent()
    sign.phase_mark = "pier.sign"
    print(sign.phase_mask)
    sign.text = "Причал 5"
    print(sign.phase_mask)
    print(find_render_phase("pier.sign"), find_render_phase("id"))
    del sign
finally:
    configure_project_render_phases([""] * 48)
```

Сначала напечатается `0`. Пустая надпись не участвует в выборе.
После присваивания текста получится `262160`. Последняя строка
покажет слагаемые `262144 16`. У надписи пустое значение `phase_mark`
восстанавливает `transparent`. Это правило самого компонента.

**Длина имени.** Для своих фаз используйте до 31 символа ASCII.
Разрешены латинские буквы, цифры, `_`, `-` и точка. В [поле фазы](https://github.com/mirmik/termin/blob/master/graphics/termin-graphics/include/tgfx/resources/tc_phase.h)
последний из 32 байтов отведён под завершающий ноль. Реестр, материал
и компонент надписи отклоняют слишком длинное имя целиком.
Если хотя бы одна из 48 позиций недопустима, действующий реестр
остаётся прежним. При загрузке старого проекта сообщение об ошибке
указывает индекс в `render_phase_names`. Сократите имя в этой позиции
и во всех ссылках на него, сохранив саму позицию.

## Добавление нового представления {#rules-for-new-code}

У нового прохода следует отдельно задать непустую метку запрашиваемого
представления и требования к программе. Для нового вида геометрии нужен
обработчик, чьи возможности согласуются с маской компонента. Все варианты
программ, которые он может построить в кадре, должны быть учтены при
[подготовке поставки](render/artifacts.md).

Хорошая проверка независимости этих решений — дать тому же проходу
собственную метку проекта. Отбор должен измениться, а требования к
данным остаться в силе. Полезно проверить и обратный случай, когда
два прохода запрашивают одинаковое представление, но требуют разные
выходы. Отдельно проверяются [регистрация битов](https://github.com/mirmik/termin/blob/master/graphics/termin-graphics/tests/tests_phase.cpp),
[конфигурация компонентов](https://github.com/mirmik/termin/blob/master/engine/termin-components/termin-components-render/tests/python/test_render_components_api.py)
и [принятие задачи](https://github.com/mirmik/termin/blob/master/graphics/termin-render-core/tests/test_render_item_submission.cpp).

[История отделения фаз от требований к шейдеру](plans/2026-07-04-phase-contract-decoupling-plan.md)
