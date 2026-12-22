# Проверки и демонстрации Web

В Linux у Termin есть три разных проверки запуска в браузере.
Первая исполняет WebAssembly в Node без экрана. Вторая открывает
набор контрольных страниц и игр в Chromium. Третья берёт **ваш**
готовый HTML, переносит его в пустой каталог и отключает сеть страницы.
Последняя проверка обнаружит, например, ссылку на шейдер, оставшийся
на машине сборки.

[Состав поставки](platform/web-package.md) ·
[Плеер](platform/web-host.md) ·
[Кадр](platform/web-frame.md) ·
[Ввод](platform/web-input.md) ·
[Связь со сценой](platform/web-scene.md) ·
[Графики](platform/web-charts.md)

## Запуск

Все команды приведены для корня репозитория. При первом запуске
`--setup` устанавливает инструменты сборки. Если они уже есть,
достаточно `task build:web`. Для браузерных тестов нужны Chromium
и Xvfb. Путь к исполняемому файлу браузера можно передать в
`TERMIN_WEB_BROWSER`.

```bash
task build:web -- --setup
task test:web
xvfb-run -a task test:web:browser
```

Если Chromium в сеансе Wayland выбирает `--ozone-platform=wayland` и обходит
Xvfb, запустите проверку с явным выбором X11
(`xvfb-run -a env -u WAYLAND_DISPLAY XDG_SESSION_TYPE=x11 task test:web:browser`).

Для проверок автономных страниц `task test:web:browser` создаёт пустые
временные каталоги в дереве сборки. У Chromium из Snap отдельный
`/tmp`. Если сам каталог сборки недоступен браузеру по `file://`,
в отчёте будет ошибка открытия страницы. Выберите доступное обоим
процессам дерево сборки или браузер через `TERMIN_WEB_BROWSER`.

`task test:web` проверяет в том числе жизненный цикл, отмену загрузки,
целостность пакета и преобразование событий. Успех обозначается
`TERMIN_WEB_CORE_NODE_SMOKE_PASSED`. Проверка Chromium заканчивается
маркером `TERMIN_WEB_CORE_SMOKE_PASSED` и пишет отчёт.

Для проверки одного файла из
[экспорта проекта](platform/web-package.md) служит отдельная команда.
Она запускает собственный Xvfb. Ни работающий сервер, ни исходный
каталог проекта ей не нужны.

```bash
task test:web:viewer -- build/Port.html --captures build/port-frames
```

Варианты `--backend webgpu` и `--backend webgl2` проверяют только
один путь вывода. Снимки сохраняются как `webgpu.png` и `webgl2.png`.
В [сравнении кадров пристани](platform/band.md) можно изучить отдельные
пиксели из такой пары.

## Поддерживаемая матрица

В [CI](https://github.com/mirmik/termin/blob/master/.github/workflows/ci.yml) обязательна проверка Chromium
на Linux. Оконный браузер работает на виртуальном дисплее. Для WebGPU
используется программный адаптер SwiftShader. Прикладные пробы отдельно
запрашивают WebGL2. Проверки с аппаратным адаптером и Firefox выполняются
отдельно. Safari в обязательную матрицу не входит.

### WebGPU canvas в headless Chromium на Linux

Chrome for Testing `153.0.8010.12` с `--headless=new` и Chrome Headless Shell
`156.0.8078.4` теряли устройство при выводе в canvas с флагами
`--enable-unsafe-webgpu --enable-unsafe-swiftshader --use-angle=swiftshader
--enable-dawn-features=allow_unsafe_apis`. До потери устройства Chromium
записывал `Could not find SharedImageBackingFactory` для `WebgpuSwapChainTexture`.
Та же конфигурация рисовала в отдельную GPU-текстуру и читала пиксели из неё.
Аналогичное воспроизведение описано в
[Chromium issue #575926500](https://issues.chromium.org/issues/575926500).

Для проверки сохраните страницу и откройте её в Chromium с указанными флагами.
Параметр `?offscreen` переключает тот же проход на отдельную текстуру.

```html
<!doctype html>
<canvas width="64" height="64"></canvas>
<pre></pre>
<script type="module">
  const output = document.querySelector('pre');
  try {
    const adapter = await navigator.gpu.requestAdapter();
    const device = await adapter.requestDevice();
    const params = new URLSearchParams(location.search);
    const format = params.get('format') ?? navigator.gpu.getPreferredCanvasFormat();
    const context = params.has('offscreen')
      ? null : document.querySelector('canvas').getContext('webgpu');
    const config = {device, format};
    if (params.has('format')) {
      config.usage = GPUTextureUsage.RENDER_ATTACHMENT | GPUTextureUsage.COPY_DST;
      config.viewFormats = [format + '-srgb'];
      config.alphaMode = 'opaque';
    }
    context?.configure(config);
    const texture = context ? null : device.createTexture({
      size: [64, 64], format, usage: GPUTextureUsage.RENDER_ATTACHMENT,
    });
    const count = params.has('format') ? 60 : 8;
    for (let frame = 1; frame <= count; frame++) {
      await new Promise(resolve => requestAnimationFrame(resolve));
      const encoder = device.createCommandEncoder();
      encoder.beginRenderPass({colorAttachments: [{
        view: (context?.getCurrentTexture() ?? texture).createView(),
        loadOp: 'clear', storeOp: 'store', clearValue: [0, 0.75, 0, 1],
      }]}).end();
      device.queue.submit([encoder.finish()]);
      await device.queue.onSubmittedWorkDone();
      output.textContent = `Frames: ${frame}`;
    }
  } catch (error) {
    output.textContent = String(error);
  }
</script>
```

Под Xvfb штатный выбор `--use-webgpu-adapter=swiftshader` дал рабочий кадр,
а принудительный `--use-angle=swiftshader` воспроизвёл ту же ошибку. В headless
с `--use-webgpu-adapter=swiftshader` холст остался пустым. Добавление
`--use-vulkan=swiftshader --enable-features=Vulkan` к конфигурации ANGLE
SwiftShader восстановило изображение на обеих проверенных версиях.
При потере активного WebGPU-устройства плеер останавливает цикл и переходит в
`error`. Для проверки вывода в canvas сверяйте пиксели и сообщения GPU-процесса
вместе со статусом плеера.

## Автономный HTML со сценой

Для готового **браузерного** пакета есть короткий путь к переносимой странице.

```bash
task package:web:scene -- path/to/package.trpkg Scene.html
task test:web:viewer -- Scene.html
```

Контейнер должен уже содержать шейдеры выбранных устройств.
Для пакета с одной целью передайте тесту `--backend`.
В [разборе файла](platform/web-package.md) приведены команды
для экспорта проекта и извлечения данных без запуска страницы.

### Батискаф «Чёрный ящик»

После `task build:web` откройте `build/web-core/bin/Termin-Salvage.html`.
За минуту нужно достать оранжевый самописец из обломков судна. Стрелки или
WASD управляют тягой, пробел цепляет и отпускает груз. На телефоне доступны
экранные органы управления. Подведите трос к ящику, поднимите его, пройдите
через пролом и отцепите над приёмной площадкой справа.

Аппарат и ящик — динамические тела Termin. Контакты с палубой, переборкой и
приёмной площадкой рассчитывает `PhysicsWorldComponent`. Игровой C++-компонент
прикладывает тягу, сопротивление воды и силы натяжения троса на фиксированном
шаге сцены, отсчитывает время и определяет доставку. Он слинкован с веб-движком
в отдельный модуль `termin_web_salvage.wasm`. Страница передаёт ввод и читает
состояние для приборов. [Код игровой механики](https://github.com/mirmik/termin/blob/master/platform/termin-web-core/examples/salvage/web_salvage.cpp).

Проверка `task test:web:salvage` открывает отдельную копию HTML без сети и
проходит миссию в Chromium на WebGPU и WebGL2.

### Игра на память «Батискаф»

После `task build:web` откройте `build/web-core/bin/Termin-Bathyscaphe.html` с диска.
Запомните порядок вспышек на пульте и повторите сигнал щелчками по лампам,
касаниями или клавишами `1`–`4`. Для победы пройдите пять раундов.

Сцену отрисовывает Termin Web. Страница переключает источники света
через `host.setLightEnabled`, а при нажатии определяет лампу в 3D-сцене
через `host.pickEntity`. Правила игры и управление находятся
в [bathyscaphe-scene.html](https://github.com/mirmik/termin/blob/master/platform/termin-web-core/web/bathyscaphe-scene.html).

### Покадровая анимация спрайтов

Из исходного проекта с установленным SDK и собранным веб-плеером можно
сразу получить один HTML. Например, для [сцены со слизнем](https://github.com/mirmik/termin/blob/master/test-projects/sprite-flipbook/README.md)
выполните из корня репозитория

```bash
task package:web:project -- --project test-projects/sprite-flipbook --entry-scene Scenes/Main.scene build/web-core/bin/Termin-SpriteFlipbook.html
```

Откройте полученный файл с диска. Встроенный пакет содержит клип, его
спрайты и текстуру атласа. В сцене работает тот же `SpriteAnimator2D`,
что и в настольном плеере. В стандартном фреймграфе `World2DPass`
рисует текущую позу поверх непрозрачной геометрии до тональной коррекции.

### Экранный UI из пакета сцены

После `task build:web` откройте `build/web-core/bin/Termin-UiScene.html` с диска.
Щёлкните по флажку «Отметить сцену» или коснитесь его, чтобы поставить или снять галочку.
Флажок и подпись рисует движок внутри canvas. Их описание лежит в
[`hud.ui-document.json`](https://github.com/mirmik/termin/blob/master/platform/termin-web-core/examples/ui-scene/hud.ui-document.json).

Для своей панели укажите UI-документ в поле `ui_layout` компонента `UIComponent`.
Экспортёр помещает скомпилированный ресурс `ui_document` в пакет. В стандартном
фреймграфе `UIWidgetPass` рисует документ после `ColorGradingPass`, до преобразования
цвета для вывода в canvas. Для подписей веб-сборка содержит шрифт Droid Sans.
Размеры и отступы виджетов задаются в логических пикселях, а позиция мыши
или касания пересчитывается с учётом плотности canvas.

### Сцена с физикой

После `task build:web` откройте `build/web-core/bin/Termin-PhysicsScene.html`.
Нажмите «Отпустить шар» внутри canvas. Это кнопка из UI-документа сцены.
Её сигнал запускает падение и включает HTML-кнопку «Вернуть шар» рядом
с заголовком страницы. Нажмите её, чтобы снова подвесить шар над платформой.
Обе кнопки работают в автономном файле через `file://`.

Рядом со сценой находится `RetainedChart2D`. Он показывает мировую координату Z
центра массы шара в метрах и время симуляции в секундах. Замер содержит
начальную точку и первые 300 шагов физики (5 секунд при 60 Гц). После
«Вернуть шар» график возвращается к исходному масштабу и новой точке при t = 0.
На узком экране график располагается под сценой.

[Наблюдение за падением](platform/web-scene.md) объясняет, как читать
отсчёты и как отключать подписку на нативную кнопку. Возврат шара
сохраняет движение камеры, графический контекст и загруженную сцену.

Симуляцию выполняет нативный `PhysicsWorldComponent` в WebAssembly
на фиксированном шаге сцены (по умолчанию 1/60 секунды). Шар и платформа
имеют `RigidBodyComponent` и `ColliderComponent`. У шара сферический
коллайдер, у статической платформы — коробчатый. После шага физики
движок переносит положение тела в трансформ сущности, который использует
рендерер.

Направленный свет отбрасывает тень от шара на платформу. Каждый кадр
`ShadowPass` рисует шар с точки зрения источника в карту глубины 512×512.
`ColorPass` читает эту карту при расчёте прямого света на платформе.
При падении и отскоке пятно смещается вместе с шаром. Материал демо
использует одну карту и один каскад через модуль `termin_single_shadow`.
Стандартное освещение на WebGPU также использует одну карту глубины и
сэмплер сравнения через этот модуль. Если проход теней выдал несколько карт,
освещение использует первую.

### Сглаживание 3D-сцены

В WebGL2 число отсчётов зависит от поддержки форматов цвета и глубины.
[Устройство конвейера](platform/web-frame.md) и
[сравнение четырёх кадров](platform/band.md) позволяют проверить
обе ветви на одной сцене.

### Цвет сцены в canvas

В штатном пути последними рисуются виджеты, затем общий для WebGPU
и WebGL2 `OutputTransformRenderer` кодирует цвет для экрана.
Различие между линейной яркостью и кодом можно измерить
[на снимке текстуры](diagnostics/pixels.md).

### Нажатия на объекты сцены

`task build:web` также создаёт `build/web-core/bin/Termin-InteractiveScene.html`.
Откройте файл в браузере и нажмите на одну из двух цветных ламп. Каждая
переключает собственный точечный источник света. Проведите по сцене, чтобы
повернуть камеру и нажать на лампу с нового ракурса.

Чтобы обработать нажатие в своей странице, передайте `onTap` адаптеру ввода.
Он различает щелчок, одиночное касание и жест камеры и передаёт координаты
в пикселях буфера canvas. `host.pickEntity` возвращает UUID ближайшего
доступного для выбора меша в этой точке либо `null` при промахе. Выбор
учитывает текущую камеру, флаг `pickable` и треугольники статического меша.

```js
let amberEnabled = true;
const input = createTerminWebInputAdapter(core, {
    canvas,
    onTap({x, y}) {
        if (host.pickEntity(x, y) === "lamp-amber") {
            const next = !amberEnabled;
            host.setLightEnabled("lamp-amber", next);
            amberEnabled = next;
        }
    },
}).attach();
await host.load(packageUrl);
input.setEnabled(true);
```

## Интерактивный график данных

`chart2d.html` строит линейный график через C API `tc_retained_chart2d`
библиотеки `tcplot`. JavaScript передаёт координаты, а оси, подписи,
деления и сам ряд рисует Termin. Для запуска из корня репозитория выполните

```bash
task build:web
python3 -m http.server 8000 --bind 127.0.0.1 --directory build/web-core/bin
```

Откройте `http://127.0.0.1:8000/chart2d.html`. Без HTTP-сервера можно
открыть `build/web-core/bin/Termin-Chart2D.html` прямо в браузере.
Меню переключает линию, полярную диаграмму, гистограмму, дискретный
сигнал, точки с погрешностями, сечения и изолинии. Кнопка меняет данные
на том же графике. Перетаскивание сдвигает видимую область, колесо меняет
масштаб вокруг курсора. Для проверки конкретного бэкенда добавьте
`?backend=webgpu` или `?backend=webgl2`.

Размер холста задаётся в CSS. Ниже полный пример с одним рядом.

```html
<canvas id="signal" style="display:block;width:100%;height:360px;touch-action:none"></canvas>
<script type="module">
    import {createTerminChart2D} from "./termin-web-chart2d.mjs";

    const chart = await createTerminChart2D(document.querySelector("#signal"), {
        xLabel: "Time (s)", yLabel: "Voltage (V)", seriesName: "V(t)",
    });
    chart.setData([0, 1, 2, 3], [0, 0.5, 0.2, 1]);
</script>
```

`setData(x, y)` принимает обычные и типизированные числовые массивы
одинаковой длины. Первый непустой ряд задаёт диапазон автоматически.
Следующие вызовы заменяют точки и сохраняют текущий вид. Для повторной
подгонки передайте третий аргумент `{fit: true}`. Явный диапазон задаётся
через `chart.setRange({xMin, xMax, yMin, yMax})` или параметр `range`
при создании. При удалении графика вызовите `await chart.dispose()` для
освобождения GPU-ресурсов и обработчиков ввода.

Для публикации разместите рядом с приложением `termin-web-chart2d.mjs`, `termin-web-chart.mjs`,
`termin-web-core.mjs`, `termin-web-assets.mjs`, `termin-web-host.mjs`, `termin-web-input.mjs`,
сгенерированные `termin_web_core.mjs`, `termin_web_core.wasm` и
`graphics.trpkg` из одной сборки. Шрифт встроен в Wasm.
`graphics.trpkg` содержит каталог и готовые шейдеры обоих бэкендов.
График работает с собственным canvas без загрузки сцены и обновляет кадр
при изменении данных, области просмотра или размера.

## Интерактивная 3D-поверхность

После `task build:web` откройте `build/web-core/bin/Termin-Chart3D.html`
прямо в браузере. Меню переключает залитую поверхность, сетку Mesh
и каскад профилей Waterfall. В файле собраны демо, Wasm со шрифтом и шейдеры.
Для встраивания в приложение та же сборка содержит ES-модуль и страницу
`chart3d.html`, доступную через описанный выше локальный HTTP-сервер.

```html
<canvas id="surface" style="display:block;width:100%;height:400px;touch-action:none"></canvas>
<script type="module">
    import {createTerminChart3D} from "./termin-web-chart3d.mjs";

    const chart = await createTerminChart3D(document.querySelector("#surface"), {
        xLabel: "X (m)", yLabel: "Y (m)", zLabel: "Height (m)",
    });
    const x = [-1, 0, 1], y = [-1, 0, 1];
    chart.setSurface(x, y, [0, 1, 0, 1, 2, 1, 0, 1, 0]);
</script>
```

`setSurface(x, y, z)` принимает координаты прямоугольной сетки и высоты
по строкам. Высота точки `(x[i], y[j])` лежит в `z[j * x.length + i]`.
Каждая ось содержит хотя бы две точки. Первая поверхность помещается в кадр
автоматически. Повторный вызов заменяет данные и сохраняет положение камеры.
Чтобы подобрать вид при обновлении, передайте четвёртым аргументом `{fit: true}`.

Левая кнопка мыши или движение одним пальцем вращает поверхность.
Shift с левой кнопкой или движение двумя пальцами сдвигает камеру.
Колесо мыши и щипок меняют масштаб. Вызов `await chart.dispose()`
освобождает ресурсы графика. На HTTP-странице можно задать бэкенд через
`?backend=webgpu` или `?backend=webgl2`.

Подробности управления и границы передачи массивов приведены
в [справочнике по графикам](platform/web-charts.md).

## Проверки Chromium

[Основной тест](https://github.com/mirmik/termin/blob/master/platform/termin-web-core/tests/browser_smoke.py)
выбирает свободный порт на `127.0.0.1` и запускает браузер с временным
профилем. Сравнение кадров дополняет проверку состояний и исключений.
Например, при проверке камеры счётчик событий может вырасти, но тест
останется красным, если изображение не изменилось.

| Сценарий | Что измеряется |
| --- | --- |
| Загрузка и графика | Защищённый контекст, адаптер, создание устройства и поверхности, один запрос контейнера, первый текстурированный кадр, ошибки пути и контрольной суммы |
| Повторный запуск | Замена устройства при перезагрузке, остановка при потере устройства, ответ от уже отменённого запроса, завершение и повторная инициализация |
| Область вывода | Вращение камеры, колесо, клавиатура, фокус, изменение размеров, совпадение координат ввода с изображением |
| `visual-scene.html` | Дерево `TcVisualScene`, [список рисования](render/visual-scene.md) и характерные пиксели после `Canvas2DRenderer` |
| `chart2d.html`, `chart3d.html` | Смена ряда и поверхности, подписи, положение камеры, масштаб, размер и повторное создание на том же холсте |
| `Termin-Chart2D.html`, `Termin-Chart3D.html` | Переключение видов графика в двух автономных файлах без сети |
| `Termin-InteractiveScene.html` | Цвет сферы после выключения ламп, промах, выбор объекта после движения камеры |
| `Termin-Bathyscaphe.html` | Воспроизведение сигнала, правильный и ошибочный ход |
| `Termin-UiScene.html` | Подпись и галочка, щелчок и касание, неизменность камеры при жесте на виджете, попадание при двойной плотности |
| `Termin-PhysicsScene.html` | Падение, отскок, покой, возврат, вклад света в двух точках платформы, цвет шара, интервалы измерений и линия графика |

У игры `Termin-Salvage.html` своя команда `task test:web:salvage`.
Для проверки истечения времени миссии служит `--check-timeout`.
Отдельные проверки проектов принимают путь к подготовленной странице.

```bash
task test:web:salvage -- --check-timeout
task test:web:sprite-flipbook -- build/web-core/bin/Termin-SpriteFlipbook.html
task test:web:deferred-showcase -- build/Deferred.html
```

Например, `build/Deferred.html` получается из
[образца отложенного освещения](render/deferred.md).
Для экспорта нужен полный SDK.

```bash
task package:web:project -- --project test-projects/deferred-prototype-showcase --entry-scene Scenes/Main.scene build/Deferred.html
```

## Как читать отчёт

Обычное место отчёта — `build/web-core/bin/browser-gate-report.json`.
Другой путь задаёт `TERMIN_WEB_GATE_REPORT`. В GitHub Actions задача
`web-runtime-chromium` публикует его как `web-runtime-chromium-gate`.
При неудаче самой сборки новый отчёт может ещё не существовать.
У старого файла стоит проверить время `generated_at`.

В версии `schema_version: 1` на верхнем уровне лежат `status`,
`duration_ms` и разделы проверок. `artifacts` содержит размеры
исходных и сжатых файлов. Для автономного HTML важен
`artifacts.standalone_html_bytes`. Сведения о запуске и о первых
кадрах находятся в `smoke` и `viewer`. У `viewer.late_device`
после отмены должны быть `lateStatus = 0` и `reloaded = "running"`.

`retained_chart2d`, `retained_chart3d`, `standalone_chart2d` и `standalone_chart3d`
содержат замеры графиков. В `physics_scene` есть `initial_srgb`
и результаты наблюдения за падением. `initial` и `rebound` здесь
получены по видимой высоте шара, с дискретностью проб по вертикали.
Они могут немного отличаться от координат
[центра масс после шага](platform/web-scene.md). Для сверки графика
тест делает оба измерения.

## Ручная проверка Firefox

Для проверки именно WebGPU откройте `viewer.html?backend=webgpu`
на HTTPS или локальном HTTP-сервере либо автономную страницу
`Termin-PhysicsScene.html?backend=webgpu`. При `auto` на машине без
доступного адаптера может успешно запуститься WebGL2.
Проверьте выбранное устройство, переход в `running`, вращение
камеры левой кнопкой, сдвиг правой, колесо и изменение размера окна.
При отказе пригодятся первая ошибка консоли, версия браузера,
операционная система и сведения о доступности `navigator.gpu`
и результате `requestAdapter()`.

### Сообщение SharedTexture в Firefox для Linux

Откройте [пример с пустым холстом](#webgpu-canvas-в-headless-chromium-на-linux)
по очереди с `?format=bgra8unorm` и `?format=rgba8unorm`. В этих двух
режимах пример задаёт те же флаги, непрозрачный фон и дополнительное
представление sRGB, что и `WebGpuRenderDevice`. Проверьте зелёный
прямоугольник, счётчик 60 кадров и журнал браузера. Для этого опыта
движок и WebAssembly не нужны.

В Firefox 157 на Linux (Wayland, RTX 5090) в новом профиле
`navigator.gpu` отсутствовал. При включённом в тестовом профиле
`dom.webgpu.enabled` браузер предложил `bgra8unorm`. С ним оба шага,
настройка и показ, прошли без сообщения SharedTexture. С `rgba8unorm`
в журнале появилось `WebGPU: disabling SharedTexture swapchain`
с причиной `canvas configuration format not supported`. В обоих
случаях браузер показал все 60 кадров.

В автономной сцене с шаром та же запись сопровождала успешную
отрисовку, падение, возврат, перезагрузку и повторный запуск.
По одной этой записи нельзя судить о потере устройства. Отдельно
проверьте `device.lost`, вывод в холст и состояние процесса браузера.

## Размещение на сервере

Для публичной страницы используется HTTPS. При локальной разработке
подходит адрес на петле обратной связи. Для раздельных файлов нужны
типы `application/wasm` у `.wasm`, JavaScript у `.mjs`,
`application/json` у JSON и соответствующие форматы изображений.

Для изменяемого HTML и манифеста полезна перепроверка версии
(`Cache-Control: no-cache`). Долгое хранение с `immutable` годится
для файлов, URL которых меняется вместе с содержимым.
Текущий однопоточный вариант Termin не требует `SharedArrayBuffer`.
Для него не нужно настраивать COOP и COEP только ради запуска движка.
