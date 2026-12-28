# Что показывает Framegraph Debugger {#что-видит-отладчик-графа}

На первом изображении у площадки один куб. На втором их два.
Оба снимка показывают глубину из одной камеры. Между ними в рамках
[одного конвейера](../render/deferred.md) успел исполниться проход
`Forward Opaque`.

<div class="termin-plates" data-start="0" data-label="Глубина и шероховатость" markdown="1">

<figure data-label="Глубина G-buffer" markdown="1">

![На серой площадке различим левый куб. Правого ещё нет.](graph/depth.png)

<figcaption markdown="span">Главный снимок ресурса `StandardGBufferPass_9_depth_res`. Геометрия правого куба будет нарисована позже.</figcaption>
</figure>

<figure data-label="Глубина после Forward" markdown="1">

![В правой половине площадки появилась вторая фигура.](graph/forward-depth.png)

<figcaption markdown="span">Сопутствующая глубина `ColorPass_13_output_res`. Правый куб закрыл часть площадки.</figcaption>
</figure>

<figure data-label="Шероховатость" markdown="1">

![Поверхности площадки и левого куба залиты постоянными оттенками серого. Небо чёрное.](graph/roughness.png)

<figcaption markdown="span">Канал A у `StandardGBufferPass_9_normal_rough_res`. Здесь записана шероховатость. По самому серому изображению его трудно отличить от других скалярных данных.</figcaption>
</figure>

</div>

У запроса на снимок есть два независимых выбора. **Какой ресурс**
должен появиться при исполнении графа и **какую часть полученной
копии** нужно записать в файл. Для первого изображения выбрана
глубина как самостоятельный ресурс и основная копия `main`.
Для второго — цветовой выход с глубиной и дополнительная копия `depth`.

## Цель и конвейер

`FrameGraphDebugger` наблюдает за `RenderingManager`. Среди доступных
исполнений могут оказаться области вывода редактора, игровой экран
и отдельная [цель рендеринга](../render/viewports.md). У одного
исполнения бывает несколько получателей. Идентификатор
`RenderExecutionTargetId` различает виды `Viewport` и `RenderTarget`
и содержит дескрипторы с поколениями. Для запроса должны совпасть
выбранная цель и экземпляр конвейера.

Метод `refresh()` заново получает список целей. При первом выборе
используется начальная строка. Если выбранная цель исчезает,
отладчик сохраняет её идентичность и приостанавливает наблюдение.
Новая цель на том же месте в списке может вести уже в другую сцену.
Явное `connect()` позволяет начать сеанс с доступной целью заново.

| Состояние | Что известно |
| --- | --- |
| `Unbound` | Цель не выбрана |
| `Bound` | Цель и конвейер доступны |
| `WaitingFrame` | Для нового запроса ещё нужна подходящая отрисовка |
| `Captured` | Получена копия |
| `Suspended` | В `suspend_reason` различаются исчезновение цели, отсутствие конвейера и невозможность отрисовать цель |
| `Error` | Подходящее исполнение завершилось без запрошенного результата |

По `revision` можно заметить изменения модели, по `request_generation` —
смену запроса. При смене поколения прежние копии теряют статус готовых.
Завершение от предыдущего запроса не удовлетворит новый.

## Три номера одного прохода

В имени `ColorPass_13_output_res` число 13 пришло из описания графа.
В проверенной версии `DeferredPrototype` проход `Forward Opaque`
стоит под индексом 7 в списке проходов конвейера. В расписании
его индекс тоже 7. Последнее совпадение случайно.

| Проход | `index` | `schedule_index` | `schedule_reason` |
| --- | ---: | ---: | --- |
| `Skybox` | 2 | 3 | `dependency` |
| `Standard G-buffer` | 3 | 2 | `dependency` |
| `Forward Opaque` | 7 | 7 | `dependency` |
| `UIWidgets` | 12 | 12 | `color export` |

`passes()` описывает состав конвейера. `schedule()` даёт выбранное
[расписание](../render/frame-graph.md) в порядке исполнения.
У прохода, который в него не попал, `schedule_index` отсутствует
или равен `null` в JSON. В числе причин встречаются выключение
`disabled`, пропуск с передачей входа `passthrough` и невостребованный
выход `unused output`. Если сам граф ещё не построен или в нём ошибка,
причины из исходного списка не доказывают, что проход можно опустить.

`resources()` перечисляет входы, записи, объявления и известные
представления. В нашем запуске вышло 25 имён при 13 проходах.
В `alias_groups()` имена `scene_target`, `ColorPass_13_output_res`,
`ColorPass_14_output_res` и `World2DPass_15_output_res` оказались
в одной группе. Нельзя восстановить все стадии, прочитав это хранилище
после окончания кадра. Нужна копия в определённой точке исполнения.

## Между проходами и внутри одного

В режиме `BetweenPasses` метод `request_resource(name)` делает
для графа востребованным нужный результат. Часть работы, которая
в обычном кадре была бы исключена, может вернуться в расписание.
Поэтому открытый отладчик влияет и на [измерения времени](cadence.md).

В режиме `InsidePass` точку копирования задаёт сам проход. У
[ColorPass](https://github.com/mirmik/termin/blob/master/engine/termin-render-passes/src/color_pass.cpp)
это имя из списка отрисованных объектов. Для захвата он завершает
текущий участок рисования, копирует цвет и продолжает работу
с уже полученным изображением. Видны и все предшествующие объекты.

Например, у `Forward Opaque` в нашем кадре один внутренний символ
`Forward Cube`. Снимок сразу после него и снимок цветового выхода
прохода дали побайтово одинаковые PNG. Сопутствующая глубина появилась
только у выхода. Внутренний вызов копировал одну цветовую текстуру.

Список символов может зависеть от последнего кадра. Для `request_internal`
нужны индекс прохода в конвейере и **строка** символа. Если несколько
отрисовок получили одно имя, индекс в списке поможет выбрать строку,
но до самого прохода дойдёт всё то же имя. Надёжно различить эти
отрисовки по индексу символа нельзя.

## Стадии одного кадра в Player {#player-stages}

Чтобы найти этап, на котором потерялись детали в светах, сравните
выходы графа до и после цветокоррекции. В [управляемом Player](https://mirmik.github.io/termin/termin-app/source-player/#controlled-player)
метод `capture_stages()` ставит все запросы до одной принудительной
отрисовки. Игровое время при этом стоит. Граф копирует каждую стадию
до того, как следующий проход перезапишет общее хранилище.

Этот пример запускается из корня репозитория через `sdk/bin/termin_python`
в графической сессии или под Xvfb.

```python
from pathlib import Path

from termin.image import write_exr_file
from termin.player import PlayerRuntime
from termin.player.screenshot import capture_player_screenshot
from termin.stdlib import sync_stdlib

root = Path("test-projects/deferred-prototype-showcase").resolve()
sync_stdlib(root)
with PlayerRuntime.controlled(root, "Scenes/Main.scene", size=(640, 400)) as player:
    player.wait_for_resources()
    targets = player.capture_targets()
    for target in targets:
        print(target.label, target.renderable)
        for p in target.passes:
            print(p.name, p.outputs, p.writes)

    main, = targets  # В этом проекте одна цель.
    frame = player.capture_stages({
        "albedo": ("Standard G-buffer", "base_ao_res"),
        "depth": ("Standard G-buffer", "depth_res"),
        "lighting": ("Deferred Lighting", "output_res"),
        "hdr": ("Bloom", "output_res"),
        "graded": ("ColorGrading", "output_res"),
        "ui": ("UIWidgets", "output_res"),
    }, target=main)
    capture_player_screenshot(player, output_path="/tmp/display.png")

write_exr_file("/tmp/bloom.exr", frame.stages["hdr"])
for name, image in frame.stages.items():
    print(name, frame.resources[name], image.shape)
print(frame.stages["hdr"][:, :, :3].max(), frame.display.shape)
```

В `bloom.exr` сохранён [линейный HDR](screenshot.md#exr) до
цветокоррекции, в `display.png` — итоговый экран той же отрисовки.
Записать EXR можно и после закрытия Player.

* Ключ словаря задаёт имя снимка. Значение — пара `(имя прохода, поле выхода)`
  или точное имя ресурса из `target.resources`. Например, здесь для `"albedo"`
  можно указать `"StandardGBufferPass_9_base_ao_res"`. В `outputs` видны
  поля, связанные с записью, в `writes` — все имена записей прохода.
* При нескольких целях передайте в `target` полную строку `label` или объект
  из `capture_targets()`. Объект различает одноимённые цели по дескрипторам
  с поколениями. После замены цели или конвейера получите список заново.
  Выключенный проход, `passthrough` и пропущенная точка копирования
  дают ошибку. При ошибке чтения весь запрос завершается исключением.
* У каждого снимка свой массив NumPy `float32`. Формат цвета — `(H, W, 4)`,
  глубины — `(H, W)`. Первая строка верхняя. Данные сохраняют исходный
  диапазон, в том числе значения выше единицы. Их можно использовать
  после следующей отрисовки и после закрытия Player.
* `frame.display` содержит композицию всех областей игрового экрана
  той же отрисовки. Размеры отдельной цели и экрана могут различаться.
  При `include_display=False` чтение экрана пропускается, поле равно `None`.
  Для PNG того же кадра используйте `capture_player_screenshot` сразу после
  захвата. `player.capture(path)` запустит ещё одну отрисовку.

В `DeferredPrototype` граница интерфейса проходит между `ColorGrading`
и `UIWidgets`. В игровом конвейере ChronoSquad между ними есть
`InteractionHints`. Чтобы сохранить подсказки без виджетов, нужен выход
`("InteractionHints", "output_res")`. Имена зависят от проекта.

## Запрос из Python

В редакторе служба `framegraph_debugger` и окно локальной отладки
используют общую модель. У собственного приложения модель можно
создать через `termin.engine.FrameGraphDebugger(rendering_manager)`.
Запрос действует и в следующих подходящих кадрах до изменения,
паузы или отмены. Графический дескриптор снимка принадлежит модели.
Долгоживущая копия для анализа должна иметь собственное хранилище.

```python
debugger.request_resource("ColorPass_13_output_res")
```

Этот вызов выполняют перед кадром. Следующий фрагмент относится
к моменту **после** отрисовки тем же менеджером. Здесь `device` —
графическое устройство приложения.

```python
import numpy as np

capture = debugger.capture
if capture.error:
    raise RuntimeError(capture.error)
if capture.has_capture() and not capture.is_depth:
    rgba = np.empty((capture.height, capture.width, 4), dtype=np.float32)
    if not device.read_texture_rgba_float(capture.capture_tex, rgba):
        raise RuntimeError("Не удалось прочитать цвет")
    print(debugger.analyze_hdr())
```

В [опыте с двумя синими](pixels.md) доступны именно эти данные. Для одного
лишь анализа на CPU достаточно массива `rgba`. `analyze_hdr()` ещё раз
читает текстуру для собственной сводки.

`set_paused(True)` сохраняет последний снимок и приостанавливает
наблюдение. При `set_paused(False)` прежний снимок активного запроса
сбрасывается и нужен новый кадр. `cancel_request()` прекращает захват.
Для своего экземпляра отладчика нужен `close()` до разрушения
менеджера и графического устройства.

Для [снимка нескольких стадий одного кадра](../analysis/2026-12-20-player-capture.md)
можно заранее подключить по одному экземпляру отладчика на каждый
выход. В примере с Player пять запросов используют одну отрисовку.

## Запрос через MCP

`inspect_framegraph` доступен и при закрытом окне. Поля `targets`,
`current_target_index` и `current_target_label` описывают выбор.
`target_index` относится к текущему списку и меняет выбор.
Несуществующий индекс даёт ошибку. При `include_pass_json: true`
у каждого элемента `passes` появляется `serialized` либо
`serialize_error`. Поле `duplicate_pass_names` помогает увидеть
неоднозначные имена, `fbo_keys` повторяет `resources`.

Аргументы `capture_framegraph_resource` для второго снимка в начале
статьи при единственной цели имеют такой вид.

```json
{
  "target_index": 0,
  "resource": "ColorPass_13_output_res",
  "capture_kind": "depth",
  "include_image": true
}
```

Для `capture_framegraph_pass_symbol` в том же конвейере используются
аргументы другого вида.

```json
{
  "target_index": 0,
  "pass_index": 7,
  "pass_name": "Forward Opaque",
  "symbol": "Forward Cube",
  "capture_kind": "main"
}
```

| Параметр | Выбор |
| --- | --- |
| `resource` | По умолчанию первое имя в `resources`. Для воспроизводимого снимка лучше указать его явно |
| `pass_index`, `pass_name` | Нужен хотя бы один. Вместе проверяют, что проход в этой позиции по-прежнему так называется. Одного имени достаточно при его уникальности |
| `symbol_index`, `symbol` | При отсутствии обоих выбирается последний символ. Совместное указание проверяет совпадение строки |
| `capture_kind` | `main` по умолчанию, `depth` для дополнительной копии, если она есть |
| `channel_mode` | У ресурса 0 показывает RGB, 1…4 повторяют R, G, B или A в трёх каналах. Выходной PNG непрозрачен |
| `highlight_hdr` | Добавляет [подсветку](pixels.md) по максимуму исходных RGB даже при показе одного канала |
| `path`, `include_image` | Имя PNG и возврат картинки в ответе. По умолчанию запись в `termin-framegraph-captures` системного временного каталога, картинка в ответ не включена |
| `timeout` | На ожидание результата по умолчанию отводится 30 секунд |

Сервер разделяет подготовку запроса и экспорт готовой копии. Пока
`export_capture` возвращает `ready: false`, он даёт редактору выполнить
кадр и повторяет проверку с паузой 50 мс. Когда дополнительной копии
вообще нет, увеличение времени ожидания её не создаст.

При экспорте глубины `FrameGraphPresenter` находит минимум и максимум
конкретного изображения и растягивает их на 0…255. Однотонный буфер
становится чёрным. Одинаковая яркость в двух файлах может соответствовать
разной глубине. Для многовыборочной глубины в Vulkan и D3D11
прямой захват останавливается со статусом `UnsupportedDepthResolve`.

[Модель и выбор исполнения](https://github.com/mirmik/termin/blob/master/engine/termin-engine/src/frame_graph_debugger.cpp) ·
[Контракт захвата](https://github.com/mirmik/termin/blob/master/graphics/termin-render-core/include/termin/render/frame_graph_capture.hpp) ·
[Служба редактора](https://github.com/mirmik/termin/blob/master/editor/termin-app/termin/editor_core/framegraph_debugger_service.py) ·
[Клиент и удалённая цель](graph-remote.md)
