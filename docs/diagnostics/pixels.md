# Два разных синих по 255

Верхняя и передняя грани правого куба освещены по-разному. Синий канал
у обеих в PNG равен 255. Разница сохранилась в текстуре, из которой
сделан снимок. Её можно прочитать в любой точке изображения.

<link rel="stylesheet" href="meter.css">
<div class="term-meter" id="term-meter" markdown="1">
<div class="meter-tabs" role="group" aria-label="Способ показа цвета" hidden>
<button type="button" aria-pressed="true">Экспорт графа</button>
<button type="button" aria-pressed="false">Подсветка HDR</button>
<button type="button" aria-pressed="false">Перевод в sRGB</button>
</div>
<div class="meter-frame" markdown="1">

![Два куба в диагностическом PNG. У правого куба ярко-синяя верхняя грань.](graph/forward.png)
![Пурпурным отмечены пиксели правого куба, у которых синий канал больше единицы.](graph/highlight.png)
![Тот же выход графа после перевода линейного RGB в sRGB. Пол и тени светлее.](../render/plates/forward.png)

<span class="meter-mark" aria-hidden="true" hidden></span>
</div>
<div class="meter-bottom" hidden>
<div class="meter-picks" role="group" aria-label="Положение на изображении">
<button type="button" data-xy="620,200">Верх</button>
<button type="button" data-xy="620,290">Фасад</button>
<button type="button" data-xy="680,217">Максимум</button>
<button type="button" data-xy="320,220">Левый куб</button>
<button type="button" data-xy="450,326">Тень</button>
</div>
<div class="meter-readout" aria-live="polite">
<b id="meter-position"></b><b>R</b><b>G</b><b>B</b>
<span>В текстуре</span><strong></strong><strong></strong><strong></strong>
<span>PNG графа</span><span></span><span></span><span></span>
<span>PNG sRGB</span><span></span><span></span><span></span>
</div>
<div class="meter-tools"><span id="meter-range"></span> <a download="forward.npy">Скачать RGBA · 7,9 МиБ</a></div>
</div>
<small class="meter-error" hidden>Не удалось распаковать измерения. Ниже приведены значения для обеих граней.</small>
</div>
<script src="frame.js" defer></script>
<script src="meter.js" defer></script>

Кнопки **Верх** и **Фасад** выбирают точки (620, 200) и (620, 290).
Начало координат в левом верхнем углу. Положение можно менять щелчком
или стрелками, с Shift — по десять пикселей. При переключении снимка
точка остаётся на месте. Строка «В текстуре» всегда относится к
исходному изображению размером 960 × 540.

## Что стало с синим

Верхняя грань дала 1,8311 в синем канале, передняя — 1,3066.
Когда обычный восьмибитный PNG пишется с отсечением значений за
границами 0…1, обе величины превращаются в 255. Восстановить из этого
файла разницу в пол-единицы уже нельзя. Найти границу между гранями
помогает зелёный канал. В PNG графа у него остались 242 и 154.

**Подсветка HDR** отмечает пиксели, у которых хотя бы одна из трёх
цветовых составляющих больше единицы. В этой текстуре таких 21 006,
около 4,05 % изображения. Максимум 1,9248 достигнут в точке (680, 217).
Узкая боковая грань того же куба почти всюду укладывается в единичный
диапазон. Поэтому у неё сохранился исходный цвет.

Подсветка добавляет к цвету пурпурный, начиная с доли в половину
сразу за единицей. При максимуме RGB, равном трём или больше, остаётся
чистый пурпурный. Это условная окраска для поиска участков изображения.
По ней нельзя судить о цвете материала.

## Почему потемнела тень

Выберите **Тень** и переключайтесь между экспортом графа и sRGB.
В первом случае красный канал равен 16, во втором — 72.
На входе у обеих операций одно число 0,0651855.

[Сервис отладчика](graph.md) показывает значения каналов. Для
обычного цветного PNG он умножает их на 255, ограничивает результат
пределами 0…255 и отбрасывает дробную часть. Такой способ одинаково
применим к карте шероховатости и к изображению с освещением.

[Снимок линейного цвета](screenshot.md) перед записью кодирует RGB
в sRGB и округляет. Этим объясняется большая разница на тёмных
участках. Отсечение за единицей сохраняется и здесь. В оба PNG
попала одна и та же стадия расчёта до свечения и тональной компрессии.

В [готовом кадре](../render/deferred.md) весь правый куб уже укладывается
в единичный диапазон. Между этими изображениями есть ещё проходы
`Bloom` и `ColorGrading`. Выход `UIWidgetPass_20_output_res` той же сцены
имеет максимум около 0,943. Он гораздо лучше подходит для просмотра
окончательного цвета.

## Данные опыта

Взята [исходная сцена](https://github.com/mirmik/termin/blob/master/test-projects/deferred-prototype-showcase/Scenes/Main.scene)
с её камерой. `FrameGraphDebugger` скопировал `ColorPass_13_output_res`
из [DeferredPrototype](https://github.com/mirmik/termin/blob/master/engine/termin-stdlib/python/termin/stdlib/resources/pipelines/DeferredPrototype.pipeline)
при исполнении на программном Vulkan. Содержимое исходной текстуры
`RGBA16F` прочитано в массив `float32`. В этом кадре все значения
альфа-канала равны единице.

Кнопка скачивания сохраняет этот массив в формате NumPy. После загрузки
он занимает 7,9 МиБ. В файле сохранены четыре исходных канала, в том
числе значения выше единицы.

```python
import numpy as np

rgba = np.load("forward.npy", allow_pickle=False)
rgb = rgba[:, :, :3]
print(rgba.shape, rgba.dtype)
print(rgb[200, 620, 2], rgb[290, 620, 2])
print(np.count_nonzero((rgb > 1).any(axis=2)))
```

Получатся `(540, 960, 4) float32`, `1.8310547 1.3066406` и `21006`.
В индексах массива первой идёт строка, затем столбец.

[Чтение цветов](https://github.com/mirmik/termin/blob/master/graphics/termin-render-core/src/frame_graph_capture.cpp) ·
[Экспорт и подсветка](https://github.com/mirmik/termin/blob/master/editor/termin-app/termin/editor_core/framegraph_debugger_service.py) ·
[Запись с переводом в sRGB](https://github.com/mirmik/termin/blob/master/graphics/termin-graphics-mcp/termin/graphics/mcp/screenshot.py)
