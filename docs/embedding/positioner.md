# Где на снимке каретка

У испытательного стенда в [примере для Avalonia](https://github.com/mirmik/termin/blob/master/termin-csharp/examples/AvaloniaPositioner/PositionerScene.cs)
есть поворотный стол, подъёмник и синий щуп. Программа сообщает, что
центр каретки лежит на отметке 360,8 пикселя по горизонтали.
Камера помещает его на отметку 359,9. Оба расчёта верны.

<link rel="stylesheet" href="positioner.css">
<div class="carriage" id="carriage" hidden>
<div class="car-stages" role="group" aria-label="Состояние станка и камеры">
<button type="button" value="initial">Начало</button>
<button type="button" value="azimuth">Поворот</button>
<button type="button" value="lift">Подъём</button>
<button type="button" value="camera">Камера</button>
<button type="button" value="resize">Окно</button>
</div>
<div class="car-views">
<svg id="car-full" role="img" aria-label="Полный снимок станка. Рамкой отмечен фрагмент для увеличения.">
<image/>
<rect id="car-area" fill="none" stroke="#ffe772" stroke-width="1.5" vector-effect="non-scaling-stroke"/>
</svg>
<svg id="car-zoom" role="img" aria-label="Увеличение. Жёлтое перекрестие показывает проекцию, маленькая белая окружность — результат измерения по цвету.">
<defs>
<pattern id="car-square" patternUnits="userSpaceOnUse" width="1" height="1">
<path d="M1 0H0V1" fill="none" stroke="white" stroke-width=".08"/>
</pattern>
</defs>
<image/>
<path id="car-mask" fill-rule="evenodd" fill="#030f18"/>
<rect id="car-grid" width="800" height="600" fill="url(#car-square)"/>
<g id="car-projected">
<path d="M-1.6 0H1.6M0-1.6V1.6" stroke="#243340" stroke-width=".34"/>
<path d="M-1.6 0H1.6M0-1.6V1.6" stroke="#ffe772" stroke-width=".17"/>
</g>
<g id="car-observed">
<circle r=".49" stroke="#10223a" fill="none" stroke-width=".3"/>
<circle r=".49" stroke="white" fill="none" stroke-width=".16"/>
</g>
</svg>
</div>
<div class="car-tools">
<div class="car-lenses" role="group" aria-label="Увеличенный фрагмент">
<button type="button" value="wide">Весь узел</button>
<button type="button" value="carriage">Каретка</button>
<button type="button" value="p1">Метка P1</button>
</div>
<label><input id="car-shade" type="checkbox">Только синие пиксели</label>
</div>
<div class="car-data" aria-live="polite">
<div class="car-key">＋ <span id="car-name"></span><b id="car-point"></b></div>
<div>○ <span id="car-what"></span><b id="car-center"></b></div>
<div class="car-coords"><span>В сцене <strong id="car-world"></strong></span><span>Расстояние <strong id="car-error"></strong></span></div>
</div>
<div class="car-footer"><span id="car-pixels"></span><a id="car-open" href="positioner-initial.png">Снимок</a></div>
<div id="car-caption"></div>
</div>
<script src="samples.js" defer></script>
<script src="positioner.js" defer></script>

На [первом снимке](positioner/positioner-initial.png) стойка
частично заслоняет каретку. В [следующем кадре](positioner/positioner-azimuth.png)
платформа повернулась на четверть оборота. Теперь с другой стороны
из-за стойки выглядывает ещё и крепление щупа. Оно тоже синее.

[Проверка окна](https://github.com/mirmik/termin/blob/master/termin-csharp/examples/AvaloniaPositioner/PositionerWindow.Smoke.cs)
читает три байта каждого пикселя. Если `B > 85`, `B − R > 25`
и `G − R > 18`, пиксель идёт в зачёт. Средние значения столбца
и строки для всех отобранных пикселей и есть первая пара координат.
В этом измерении у каретки меняется форма при движении камеры.
Достаточно даже закрасить крепление серым, чтобы она сдвинулась.

## Точка на чертеже

У второй пары координат есть точное определение в
[иерархии сцены](csharp.md). Начало `Z lift` находится в центре
большого синего параллелепипеда. Его положение относительно стола
равно `(0,85; 0; 0,6 + h)` в метрах. Стол вращается вокруг Z,
а вместе с ним поворачивается радиус длиной 85 см. После поворота
на 90° и подъёма на метр центр оказывается в точке `(0; 0,85; 1,6)`.

Вторая примечательная точка — `P1`. Она лежит дальше от оси стола
на 42 см. Конструктор закрепил её на узле `Roll` и повернул узел
на 20° вокруг собственной оси X. Крепление наклонилось. Точка
`(0,42; 0; 0)` лежит на самой оси и потому осталась на месте.

```csharp
var center = _carriage.WorldMatrix.Translation;
var p1 = Vector3.Transform(new Vector3(0.42f, 0, 0), _roll.WorldMatrix);
```

Обе точки проходят через одну [камеру](../render/projection.md).
В [расчёте проекции](positioner/PositionerScene.Readout.cs)
сначала применяется `get_view_matrix()`, затем
`compute_projection_matrix((double)width / height)`. После
перспективного деления левый верхний угол имеет координаты
`(−1, −1)`. Ось Y на этом этапе уже направлена вниз.

```csharp
var x = (0.5 + 0.5 * ndc.x) * width  - 0.5;
var y = (0.5 + 0.5 * ndc.y) * height - 0.5;
```

Вычитание половины пикселя нужно именно для этого сравнения. В
цикле по снимку центр первого пикселя получает адрес `(0, 0)`.
В непрерывных координатах от края изображения он лежит в `(0.5, 0.5)`.

| Что изменилось | Центр по камере, X и Y | Среднее по цвету, X и Y | Расстояние, пикс. |
| --- | ---: | ---: | ---: |
| Исходная поза | 359,90 · 266,23 | 360,76 · 266,33 | 0,87 |
| Стол повернулся | 261,10 · 266,23 | 259,41 · 265,94 | 1,71 |
| Каретка поднялась | 257,42 · 188,48 | 255,60 · 188,62 | 1,83 |
| Камера сменила ракурс | 334,39 · 180,86 | 332,28 · 180,22 | 2,21 |
| Окно стало больше | 368,84 · 197,39 | 366,69 · 196,70 | 2,26 |

Поэтому у теста два независимых свидетельства. В мире он проверяет
поворот радиуса и высоту подъёма с допуском в два сантиметра.
На экране после поворота ему достаточно смещения синего пятна
по горизонтали больше чем на три пикселя. При подъёме средняя
строка должна уменьшиться больше чем на три. Так можно поймать
и ошибку родительского преобразования, и старый кадр в окне.

## Кольцо поверх стойки

У модели есть ещё один способ указать место. Программа передаёт
`P1` в [команду аннотации](../render/annotations.md) вместе с радиусом
кольца 5 DIP и толщиной 2 DIP. Зелёная надпись с размером
шрифта 12 DIP отнесена на 8 DIP вправо и на 17 вверх.
Обе команды привязаны к **одной** мировой точке.

Увеличьте метку P1 после поворота стола. Малиновое кольцо заходит
на серую стойку. [AnnotationPass](https://github.com/mirmik/termin/blob/master/engine/termin-render-passes/src/annotation_pass.cpp)
рисует поверх цвета с отключённой проверкой глубины. По кольцу можно
судить о проекции точки, по видимой части крепления — о том, что
закрывает его от камеры.

У малиновых пикселей (`R` и `B` выше 100, `G` меньше каждого из них
более чем на 60) возьмём крайние строки и столбцы. Середина полученной
рамки во всех пяти кадрах отстоит от расчётной проекции `P1` меньше
чем на 0,28 пикселя. Это оценка по пяти
конкретным снимкам. Один шаг границы на целый пиксель сдвигает
середину рамки на половину пикселя.

## Как кадр попадает в Avalonia

[Программа](https://github.com/mirmik/termin/blob/master/termin-csharp/examples/AvaloniaPositioner/PositionerWindow.cs)
открывает обычное окно Avalonia. У Termin внутри него одна текстура
для готового изображения. Отдельного окна для неё не требуется.

1. В [полном профиле](nuget.md) после `TerminCore.InitFull()`
   приложение берёт устройство через `Tgfx2Host.Acquire`. На Linux
   пример выбирает Vulkan, на Windows — D3D11. `RenderEngine`
   получает это устройство, а `RenderingManager` из `EngineCore` —
   ссылку на `RenderEngine`.
2. У [цели отрисовки](../render/viewports.md) есть сцена, камера
   и конвейер. `ColorPass` рисует непрозрачные объекты, затем идут
   манипулятор и аннотации. Экспорт `annotated` помечен как
   `DisplayLinear`. Область `Viewport` занимает весь `OffscreenDisplay`.
   В менеджере зарегистрирован дисплей.
3. Окно вычисляет физический размер по каждой оси как
   `ceil(Bounds × RenderScaling)`. При смене размера или плотности
   оно обновляет дисплей и `WriteableBitmap`, передаёт плотность
   аннотациям и запрашивает новый кадр. Адрес буфера действителен
   внутри `_bitmap.Lock()`.
4. После `render_display` синхронный
   [ReadBgra](https://github.com/mirmik/termin/blob/master/termin-csharp/Termin.Native/OffscreenDisplay.cs)
   записывает непрозрачные пиксели BGRA8888 в sRGB, начиная
   сверху. Расстояние между строками задаёт `RowBytes`. Оно может
   быть больше `4 × width`. Промежутки остаются у владельца памяти.
   Сняв блокировку, окно вызывает `InvalidateVisual()`.

При закрытии окна останавливается таймер. Прежде чем освободить
дисплей, `PositionerScene.Dispose` снимает его с регистрации,
отсоединяет и освобождает область вывода и цель.

### Почему у прохода два вызова освобождения

У `ColorPass` есть две обязанности перед разными владельцами.
Пока конвейер рисует, проход должен быть жив. Когда рендер окончен,
кто-то должен удалить объект C++, выделенный конструктором SWIG.

В [биндингах C#](https://github.com/mirmik/termin/blob/master/termin-csharp/termin.i) проход регистрирует
`GCHandle` на собственную оболочку. При `add_pass` конвейер получает
указатель и функцию `_cs_pass_delete`. Когда вызывают
`pipeline.destroy()`, [конвейер](https://github.com/mirmik/termin/blob/master/graphics/termin-render-core/src/tc_pipeline.c)
завершает работу прохода и вызывает эту функцию. Она **снимает
ссылку** на оболочку. Удаление самого C++-объекта остаётся
обязанностью `colorPass.Dispose()`. Порядок в примере такой.

```csharp
_pipeline?.destroy();
_pipeline?.Dispose();
_colorPass?.Dispose();
_annotationPass?.Dispose();
```

Если обернуть создание прохода в короткий `using` в конструкторе
окна, к первому кадру конвейер останется с указателем на удалённый
объект. Если отказаться от владения через `swigCMemOwn = false`,
удалять его будет некому. В старом варианте позиционера за два
открытия и закрытия получалось два вызова конструктора `ColorPass`
и ни одного удаления. В нынешнем варианте за каждым `destroy()`
следует ровно один `delete_ColorPass`.

Этот порядок предполагает, что присоединение состоялось.
У вовсе не присоединённых объектов есть отдельное
[ограничение обёрток](csharp.md#swig).

## Откуда взяты снимки

```bash
task smoke:avalonia-positioner -- --capture-dir build/positioner-frames
```

Нужны [полный SDK с C#](nuget.md), .NET 8 и оконное окружение.
В этом запуске использованы Linux x64, Xvfb и программный Vulkan.
`RenderTargetBitmap.Render(_viewport)` снимает именно элемент
Avalonia, уже получивший картинку от Termin. При запуске из SDK
и из [самостоятельной поставки](nuget.md) совпали все восемь PNG,
включая кадр из повторно открытого окна.

Для повторения расчёта достаточно добавить
[часть класса](positioner/PositionerScene.Readout.cs) в каталог
примера и строку `_scene!.Readout(stage, size.Width, size.Height);`
в `CaptureFrame` сразу после `var size = _bitmap!.PixelSize;`.
[Обработка снимков](positioner/measure.py) принимает журнал запуска
и каталог с PNG. Ей нужны Python и Pillow. Первые пять кадров дают
[числа и маски](positioner/samples.js) для этой страницы.

У самого приложения есть дополнительный ключ `--verify-line-renderer`
в режиме `--smoke`. Между двумя вызовами `Render` оно добавляет
отрезок на высоте 2,5 м. Здесь у 828 пикселей все три канала стали
ярче более чем на 32 и превысили 150. Этот опыт проверяет весь путь
от [возможности рисовать](csharp.md) до видимой линии в буфере
дисплея, ещё до передачи кадра в Avalonia.
