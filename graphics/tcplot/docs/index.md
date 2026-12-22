# tcplot

`tcplot` строит плоские и пространственные графики. Для данных,
проекций и камеры достаточно самого пакета. Для встраивания графика
в документ есть отдельный [пакет виджетов](../../tcplot-gui-native/README.md).

- [График, его данные и область просмотра](../../../docs/interface/plots.md)
- [Восемь научных графиков и примеры Python](../../../docs/interface/plots.md#scientific-plots)
- [Галерея с 22 вариантами](../examples/demo_scientific.py) · [C# и WPF](../../../termin-csharp/docs/scientific-plots.md) · [JavaScript](../../../docs/platform/web-charts.md)
- [Пространственные графики](../../../docs/interface/plots3d.md)
- [Куда приехала кабина](../../../docs/interface/cabins.md) — один ряд измерений на двух графиках в узлах схемы
- [Module Map](../../../docs/modules.md#tcplot)
- [C# Retained Chart Composition](../../../docs/architecture/2026-07-30-csharp-retained-chart-composition.md)
- [RetainedChart2D в браузере: пример и JavaScript API](../../../docs/web-runtime-browser-gate.md#интерактивный-график-данных)
- [RetainedChart3D в браузере и автономное демо](../../../docs/web-runtime-browser-gate.md#интерактивная-3d-поверхность)
- [termin-graphics](../../termin-graphics/docs/index.md)
- [tcplot-gui-native](../../tcplot-gui-native/README.md)

`RetainedChart2D` и `RetainedMultiChart2D` собирают графики в публичной
`TcVisualScene`. Native composer вычисляет layout и проекцию, а потребитель
получает доступ к осям, сетке, сериям, легенде и слоям аннотаций.

## Основные области

- Public C++ headers в `include/tcplot/`.
- Implementation в `src/`.
- Python bindings в `python/bindings/`.
- Пакет Python `termin.plot` в `python/termin/plot/`.

## Научные графики

[scientific_data.hpp](../include/tcplot/scientific_data.hpp) содержит
вычисления, которые можно вызывать без окна и GPU. `PolarProjection`
переводит угол и радиус в пиксели и обратно. `histogram` и
`histogram_from_counts` возвращают границы, количества и высоты.
`extract_profiles` и `extract_contours` читают прямоугольное поле
`GridView{x, y, z}`, где `z[j * x.size() + i]` соответствует узлу
`(x[i], y[j])`. В 3D ту же сетку принимают `tc_retained_chart3d_add_mesh`
и `tc_retained_chart3d_add_waterfall` из [retained_chart3d.h](../include/tcplot/retained_chart3d.h).

В [scientific_series2d.h](../include/tcplot/scientific_series2d.h)
семейство `tc_retained_chart2d_add_*` возвращает дескриптор
`tc_chart_series_handle2d`. Все массивы достаточно держать до возврата
из вызова. Передача `NULL` вместо стиля при создании выбирает стандартный
стиль. Запросы копирования с `NULL` и нулевой ёмкостью возвращают
необходимое число элементов.

```c
#include <tcplot/scientific_series2d.h>

tc_chart_series_handle2d add_response(tc_retained_chart2d* chart) {
    const double x[] = {0, 2, 5};
    const double y[] = {-2, 1, 4};
    const tc_plot_stem_data2d data = {x, y, 3};
    tc_plot_stem_style2d style = tc_plot_stem_default_style2d();
    style.baseline = 1;
    return tc_retained_chart2d_add_stem(chart, "Response", true, &data, &style);
}
```

Для того же ряда доступны `tc_retained_chart2d_stem_set_data`,
`tc_retained_chart2d_stem_set_style`, `tc_retained_chart2d_series_set_visible`,
`tc_retained_chart2d_scientific_nearest` и `tc_retained_chart2d_remove_semantic_series`.
У группы сечений один дескриптор на все кривые. Отдельные профили
адресуются по индексу в результате выборки. В `Plot2D` C++ те же
описания данных и стилей принимают `add_polar`, `add_histogram`,
`add_stem`, `add_errorbar`, `add_cross_sections` и `add_contour`.

## C++ API

Минимальный consumer подключает один target:

```cmake
find_package(tcplot CONFIG REQUIRED)
target_link_libraries(my_plot PRIVATE tcplot::tcplot)
```

Готовый native UI chart поставляется отдельным необязательным мостом
[`tcplot-gui-native`](../../tcplot-gui-native/README.md). Runtime-тип
`termin.gui.Plot2D` можно положить прямо в `.uiscript`, а данные линий передать
из C++ через имя виджета. Интерактивный `termin.gui.Plot3D` оборачивает
`RetainedChart3D`, готовит его GPU-текстуру перед UI render pass и может
работать обычным дочерним виджетом или portal content, включая body узла
`termin-nodegraph`. Сам `tcplot` при этом не зависит от UI: вся integration
policy остаётся в leaf bridge.

`tc_retained_chart2d_projection()` возвращает handle проекции чарта.
Её detached snapshot включает viewport, plot area, data range и clip.
Преобразования между данными и пикселями доступны через `PlotProjection2D`.

`PlotProjection2D` — thread-confined generation-checked native projection,
принадлежащая одной `TcVisualScene`. Она хранит компактные viewport, plot area,
clip, data range и pixel scale, обновляется транзакционно и выдаёт immutable
snapshot с revision. Retained series/grid items используют один этот
контракт: pan, zoom и resize не требуют переносить проецированные массивы или
draw-команды через языковую границу. Создание и уничтожение projection явные;
projection следует уничтожать до либо сразу после owner scene.

`PlotGridItem2D` — первый самостоятельный retained chart part. Он принадлежит
обычной `TcVisualScene`, хранит копию major tick values и style, а актуальную
геометрию получает из `PlotProjection2D` во время native paint. Tick values за
пределами текущего range не попадают в draw path, поэтому pan/zoom/resize
передают только compact projection update. C API
`tc_plot_grid_item2d_create/set_*/snapshot/copy_ticks` использует scene и
graphic-item handles, проверяет тип, owner scene и stale state.

`PlotLineSeriesItem2D` и `PlotScatterSeriesItem2D` — самостоятельные native
series parts с обычным `TcVisualScene` lifetime. Они хранят data/style на C++
стороне, читают актуальный `PlotProjection2D`, поддерживают native
nearest-point query и добавляют в draw list только маленькую retained-команду.
Line data живёт в persistent VBO с tail upload для append; solid, styled и
colormap варианты рисуются одним draw call. Scatter хранит instance VBO и
рисуется одним instanced draw вместо Canvas-вызова на каждую точку.

C API в `tc_plot_series_item2d.h` принимает только generation handles,
detached arrays и value styles. Через него можно создать, заменить/добавить
data, изменить style/projection, получить snapshot/copy и выполнить nearest
query. Wrong-type, stale и cross-scene операции отклоняются явно.

`PlotHeatmapItem2D` добавляет равномерную прямоугольную сетку скалярных
значений. `tc_plot_heatmap_item2d.h` принимает копируемый row-major массив
`double`, число строк/столбцов и внешние границы ячеек. Первая строка находится
у `y_min`, первый столбец у `x_min`; `NaN` обозначает прозрачный пропуск,
бесконечности отклоняются. По умолчанию используется nearest sampling;
style может включить bilinear interpolation скаляров до применения палитры.
Веса пропущенных соседей исключаются из значения и уменьшают покрытие,
создавая полупрозрачную границу около `NaN`. Запрос `sample` всегда возвращает
исходное значение ячейки независимо от визуальной интерполяции.
Палитра, её инверсия и автоматический либо фиксированный цветовой диапазон
задаются отдельно от данных. Матрица хранится в GPU-текстуре; pan/zoom и
изменения палитры/диапазона/интерполяции не загружают матрицу повторно.

`RetainedSceneRenderer2D` сохраняет линейный цвет композиции в `RGBA16F`,
включая MSAA/resolve. Преобразование в экранный sRGB выполняет конечный
presentation sink. Промежуточная линейная `RGBA8_UNorm` здесь теряет тёмные
оттенки и создаёт заметные полосы на плавных градиентах.

Native composer размещает текст легенды, делений и подписей осей по
измеренным line boxes. У `TextAnchor2D::Left/Right` координата Y задаёт верх
строки, а `Center` вычитает половину запрошенного размера шрифта. Composer
явно переводит верх/центр измеренной строки в этот контракт; ascent повторно
к origin не прибавляется. Высота строки и отступы учитывают pixel scale.

`Chart2D.AddHeatmapSeries` включает карту в семантические серии: она участвует
в `Fit`, поддерживает видимость и удаление, располагается под сеткой и
line/scatter overlays. Прямой `PlotHeatmapItemRef2D` доступен для собственной
композиции. WPF-пример со шкалой цвета и проверкой пикселей находится в
`termin-csharp/examples/PlotDemoApp` (`--heatmap2d`, `--smoke-heatmap2d`).

Общий `tgfx2::DrawRetainedBatch2D` переносит в native renderer эффективные
transform, opacity, viewport и axis-aligned clip без копирования series
geometry. Для retained batches произвольный geometric clip сейчас явно
отклоняется; plot-area rectangle использует быстрый scissor contract.

`RetainedChart3D` владеет `PlotScene3DRenderItemSource`, доступным C++ consumer
через `plot_scene3d_render_item_source()`. Он публикует immutable surface,
scatter и grid identities в общий `termin_render_core` без `tc_scene`, entity
или component metadata. Каждый item также ссылается на snapshot-owned
`PlotScene3DRenderItemPayload`: item geometry/style переиспользуются через
immutable shared value до смены revision, а camera/axis/light/bounds/labels
копируются для конкретной публикации. Payload не заимствует retained slot и
остаётся читаемым после последующих mutations, slot reuse и уничтожения chart.
Surface, scatter и grid payloads дополнительно кэшируют encoder-ready vertex
stream по geometry и style revisions; grid stream также обновляется при смене
chart bounds и выбранных по камере задних граней. Вращение внутри
того же набора граней переиспользует stream; геометрия серий от камеры не зависит.
Tcplot-owned planners выбирают builtin tcplot3d shader, а
encoders загружают stream через общий transient vertex ring и рисуют его через
`submit_render_item_draw()`. `RetainedChart3D::render()` публикует snapshot и
передаёт его в `termin::RenderEngine`. Проход Geometry рисует поверхности,
сетку, линии и точки. Resolve сводит MSAA в одно изображение до того, как
Chrome добавит подписи осей и цветовую шкалу из того же снимка. Граф
экспортирует `PlotScene3DComposited` с содержимым `DisplayLinear` в текстуру
`RGBA8_UNorm`, заданную в `RenderTargetContext::output_color`. При ошибке
`render()` возвращает 0 и не продвигает GPU-ревизии элементов.

В декартовом `RetainedChart3D` три дальние грани сетки образуют открытый со стороны камеры
координатный объём. При вращении или панорамировании грани выбираются заново;
поддерживаются перспективная и ортографическая камеры и масштабы осей.
Линии сетки строятся только по числовым делениям, без отдельной внешней рамки.
Совпадающие линии соседних граней рисуются один раз.
Все линии декартовой сетки используют один grid RGBA.
Цвета осей в `tc_grid_item3d_style` относятся к сферическим угловым/радиальным шкалам.
Числа размещаются горизонтально за проекцией внешних рёбер с отступом в
пикселях. Названия осей находятся во втором внешнем ряду. Шаг числовых подписей
зависит от длины ребра на экране; пересекающиеся и выходящие за viewport подписи
пропускаются. Явные tick overrides сохраняют исходные значения привязки и также
участвуют в проверке пересечений. Сферическая сетка сохраняет угловую/радиальную
раскладку.

`fit_plot_range2d()`, `make_plot_ticks2d()` и `measure_plot_text2d()` образуют
value-only layout boundary. Tick spacing и font size задаются в logical pixels
и масштабируются через `pixel_scale`; возвращаемые ranges, values, labels и
text metrics не содержат borrowed backend pointers. Пересчитывать ticks нужно
при изменении range, plot-area extent или pixel scale; text metrics — при
изменении текста, font, logical size или pixel scale.

C ABI `tc_plot_layout2d.h` экспортирует fit, detached tick values и UTF-8
formatting без переноса layout policy в native composer. C# слой
`RetainedPlot2D` использует этот ABI вместе с typed handle-only wrappers для
`PlotProjection2D`, `PlotGridItem2D`, `PlotLineSeriesItem2D` и
`PlotScatterSeriesItem2D`. Измерение текста выполняется через тот же
`GpuHost`/`FontAtlas`, который будет рисовать подписи; managed-код не получает
font или backend pointer.

`PlotAnnotationLayer2D` используется native UI виджетом `Plot2D` и хранит semantic annotations
через generation handles. Одна annotation может проецироваться в несколько
visual items с независимыми фазами `Underlay`, `Overlay`, `Chrome` и clipping
к plot area либо viewport. Поддерживаются data anchors, series-point
references, axes fractions и viewport pixels.

Готовый `PlotDataMarker2D` создаётся через `create_data_marker()`. Он объединяет
data-anchored точку, plot-clipped leader, pixel-sized callout и text, hover,
captured drag с обновлением data position, optional snapping и semantic
действие `close`. Все visual-части маркера клипуются plot area; сама semantic
annotation продолжает существовать и проецироваться за её пределами. Input
annotation маршрутизируется перед plot navigation.

## Python API

Python package:

```python
import termin.plot
```

Пакет экспортирует toolkit-neutral `RetainedChart3D`, типы данных, палитры и
состояние камеры. Python
адаптеры `Plot2D` и `Plot3D` принадлежат отдельному пакету
`termin.plot.gui_native`. Примеры их создания и встраивания в native UI document
приведены в [README моста](../../tcplot-gui-native/README.md).
Запускаемая контрольная точка для installed SDK находится в
[graphics profile showcase](../../../examples/graphics-showcase/README.md) и
покрывает line/scatter/surface, colormap и композицию графиков внутри nodegraph.

`Plot2D.create_data_marker()` возвращает кортеж
`(layer_id, index, generation)`. Виджет управляет проекцией,
перетаскиванием и закрытием подписи. При удалении исходной линии
маркер сохраняется и теряет привязку к отсчётам.
[Проверка привязки](../../tcplot-gui-native/tests/python/test_plot2d_widget.py)
воспроизводит повторное использование номера линии.

## Python examples

The native bridge restores the complete plotting gallery that previously
belonged to the removed `tcgui` adapter. Every entry point uses the installed
graphics SDK, `termin.window`, and `termin-gui-native`:

```bash
examples=graphics/tcplot/examples
sdk/bin/termin_python --termin-site "$examples" "$examples/demo_sin.py"
```

The same command runs `demo_scatter.py`, `demo_multi.py`, `demo_marker.py`,
`demo_3d_helix.py` and `demo_3d_surface.py`. These cover scatter, side-by-side
plots, draggable markers, 3D lines, surface colormaps, a colorbar, wireframe,
shading and axis scale.
Set `TCPLOT_EXAMPLE_SECONDS` to a positive value to bound a window smoke.
