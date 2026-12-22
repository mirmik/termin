# Научные графики в C# и WPF

В [галерее PlotDemoApp](../examples/PlotDemoApp/ScientificPlots.cs) восемь типов
графиков. Первый список выбирает тип, второй меняет данные, выборку или стиль
уже созданной серии. У 2D-серий курсор показывает ближайшее значение.
Кнопка **Reset view** возвращает исходный диапазон или камеру.

После сборки SDK с C# и D3D11 запустите в Windows из корня репозитория

```powershell
dotnet run --project termin-csharp/examples/PlotDemoApp -c Release -- --scientific
```

В установленном Windows SDK исходники находятся в `csharp/examples/PlotDemoApp`.
Укажите абсолютный путь к SDK через `-p:TerminSdkRoot=C:\TerminSdk`.
Инструкции по сборке входят в [README примера](../examples/PlotDemoApp/README.md).

Аргумент `--smoke-scientific` последовательно проверяет все варианты, включая
изменение размера окна. Задайте `TERMIN_PLOT_DEMO_CAPTURE_DIR`, чтобы получить
в его подкаталоге `scientific` снимки WPF в PNG и файл `measurements.json`.
Имена кадров, интервалы и высоты гистограмм, координаты сечений и уровни
изолиний можно сравнить с [галереей Python](../../graphics/tcplot/examples/demo_scientific.py).
Тот же набор данных и вариантов проходит вне WPF в `Termin.PlotBindings.Test`
на Vulkan или D3D11. При заданном пути этот тест сохраняет только JSON.

## Общий API

В примерах `chart` — это `Chart2D`, `chart3D` — `RetainedChart3D` из
`Termin.Native`. Серию добавляют один раз. Вызов `SetData` заменяет данные
с сохранением дескриптора. Присваивание `Style` меняет внешний вид.
После изменений вызовите `RequestRender()` соответствующего WPF-хоста.
Конструкторы стилей, например `new PlotStemStyle2D()`, получают значения
по умолчанию из tcplot. Размеры линий, засечек и маркеров заданы в логических
пикселях. Нулевой размер отключает соответствующую часть.

2D-серии поддерживают `Name`, `Visible`, `ShowInLegend`, `DataBounds`,
`TryNearest(pixelX, pixelY, tolerancePx, out var hit)` и `chart.RemoveSeries(series)`.
Координаты для поиска берите из событий `FramebufferMouseMove`.
3D-объекты поддерживают `Snapshot` и `Destroy()`.
После удаления `IsValid` возвращает `false`.

## Polar

Первая полярная серия включает круговую шкалу. Декартовым сериям требуется
отдельная панель. При удалении последней полярной серии панель возвращается
к декартовым осям. Аргумент `degrees` задаёт единицы входных углов,
`LabelsInDegrees` управляет подписями, а `ZeroAngleRad` всегда задаётся
в радианах. Поиск возвращает исходный угол в `hit.X` и радиус в `hit.Y`.

```csharp
chart.PolarAxes = new PlotPolarAxes2D
{
    RadialMax = 2, ZeroAngleRad = Math.PI / 2, Clockwise = true,
    AngularTicks = 12, RadialTicks = 4,
};
var polar = chart.AddPolarSeries("R", new double[] { 0, 90, 180, 270 },
    new double[] { 1, 1.8, 0.6, 1.2 }, degrees: true,
    style: new PlotPolarStyle2D { Closed = true, MarkerPx = 6 });
chart.RemoveSeries(polar);
```

## Histogram

`FromSamples` принимает число интервалов с необязательным диапазоном или
массив границ. `FromCounts` принимает готовые счётчики, по одному на каждую
пару соседних границ. Внутренние границы относятся к правому интервалу,
последняя граница включена. `GetBins()` возвращает копию границ, исходных
счётчиков и высот после нормировки. Режимы — `Count`, `Probability` и
`Density`. Функция `TryNearest` возвращает номер интервала в `hit.Index`.

```csharp
var samples = new double[] { 0, 0.4, 1, 2.2, 3 };
var histogram = chart.AddHistogramSeries("Samples",
    PlotHistogramData2D.FromSamples(samples, bins: 6, range: (0, 3)));
histogram.SetData(PlotHistogramData2D.FromCounts(
    new double[] { 0, 1, 3 }, new ulong[] { 2, 3 },
    PlotHistogramNormalization.Density));
var bins = histogram.GetBins();
chart.Fit();
```

## Stem и Error bars

Stem соединяет отсчёты с базовым уровнем `Baseline`. Для погрешностей
передайте неотрицательные расстояния от точки, одно общее либо по одному
для каждой точки. При пропуске `plus` погрешность симметрична. Ось без
погрешности можно опустить. Границы интервалов доступны в `hit.XMin`,
`hit.XMax`, `hit.YMin` и `hit.YMax`.

```csharp
double[] x = { 0, 1, 2 };
double[] y = { 1, -0.5, 0.25 };
var stem = chart.AddStemSeries("Signal", x, y,
    new PlotStemStyle2D { Baseline = 0, WidthPx = 2, MarkerPx = 6 });
var bars = chart.AddErrorBarSeries("Measurement", x, y,
    yError: new PlotErrorDistances(new[] { 0.1, 0.2, 0.1 }, new[] { 0.3, 0.3, 0.2 }),
    xError: new PlotErrorDistances(0.05),
    style: new PlotErrorBarStyle2D { CapPx = 10, LineWidthPx = 1 });
chart.Fit();
```

## Общие данные для сечений, Contour, Waterfall и Mesh

`PlotGridData` хранит ссылки на массивы. Оси X и Y строго возрастают и
задают координаты узлов. Значению `z[row * x.Length + column]` соответствует
точка `(x[column], y[row])`. Вызов добавления или обновления копирует входные
данные в tcplot, поэтому после его возврата массивы можно менять.

```csharp
var field = new PlotGridData(
    new double[] { 0, 1, 3 }, new double[] { -1, 1 },
    new double[] { 0, 1, 3, 2, 3, 5 });
var slices = new PlotProfileSelection(coordinates: new double[] { -0.5, 0.5 });
```

По умолчанию профиль идёт вдоль X при фиксированном Y. Для профилей вдоль
Y укажите `PlotProfileAxis.AlongY`. Выберите один способ задания профилей
через `step` (каждый N-й узел, начиная с нулевого), `indices` (индексы узлов)
или `coordinates` (интерполяция между узлами).

### Overlaid cross-sections и Contour

`GetProfile(i)` возвращает снимок с координатой сечения, массивами аргумента и
значения, именем и стилем. Для смены цвета, имени и видимости одного сечения
используйте `SetProfileStyle`. Индекс профиля или уровня доступен в `hit.Part`,
координата сечения или высота изолинии — в `hit.Coordinate`.
Без явных уровней или их количества Contour запрашивает 10 автоматических
уровней. Для постоянного поля автоматический список будет пуст.

```csharp
var sections = chart.AddCrossSectionsSeries("Profiles", field, slices);
sections.SetProfileStyle(0, new PlotProfileStyle2D(new PlotSrgbColor2D(0.3f, 0.9f, 1)),
    name: "Y = −0.5");
var first = sections.GetProfile(0);
chart.RemoveSeries(sections);

var contour = chart.AddContourSeries("Z", field, levels: new[] { 0.5, 1.5, 2.5 },
    style: new PlotContourStyle2D { Labels = true, Precision = 3 });
contour.SetData(field, levelCount: 6);
var levels = contour.GetLevels();
chart.Fit();
```

### Waterfall и Mesh

Waterfall размещает профили на их координатах в 3D. `SetData(field)`
сохраняет выборку. `SetSelection` меняет её без повторной передачи поля.
`SetColors` задаёт цвета линий по порядку выбранных профилей.
При изменении их числа или вызове `SetColors(null)` цвета сбрасываются.

```csharp
var waterfall = chart3D.Scene.AddWaterfall(field, slices,
    new WaterfallItemStyle3D { Filled = true, Baseline = 0 });
waterfall.SetColors(new[] { new VisualSrgbColor(0, 0.9f, 1), new VisualSrgbColor(1, 0.6f, 0) });
chart3D.Camera.Fit();
waterfall.Destroy();

var mesh = chart3D.Scene.AddMesh(field,
    SurfaceItemStyle3D.Mesh(hideBackEdges: true, rowStep: 1, columnStep: 1));
mesh.Style = mesh.Style.WithMode(PlotSurfaceMode3D.Mesh);
chart3D.Camera.Fit();
```

Mesh — режим декартовой поверхности `SurfaceItemRef3D`. Режим `Mesh`
рисует строки и столбцы исходного поля, `MeshHidden` скрывает перекрытые
рёбра. В режиме `Wireframe` видны и диагонали треугольников. В режиме
`Filled` можно наложить линии поверх заливки через `surfaceGridVisible`.
Для изменения поля используйте `mesh.SetData(nextField)`.
