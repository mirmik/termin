# Кто погасил маяк

С пристани пришли три сообщения. В первом сказано, что маяк погас.
Во втором дежурный разглядел огонёк у самого края окна. В третьем
утверждают, что свечение заметно в сорока пикселях от самого огня.

У всех троих была одна и та же сцена. Даже размеры окна удалось
восстановить точно. **960 × 129 пикселей**.

<link rel="stylesheet" href="signal.css">
<div class="light-study" id="port-signal" markdown="1">
<div class="light-reference" markdown="1">

![Открытка с пристанью. Жёлтое окно над полосатой башней выступает из-за красной площадки.](../../engine/postcard/port.png)

<div class="light-blind light-above" aria-hidden="true"></div>
<div class="light-blind light-below" aria-hidden="true"></div>
<div class="light-detail" aria-hidden="true"></div>
</div>
<div class="light-lab" hidden>
<div class="light-bar">
<label for="light-height">Размер кадра <strong id="light-size"></strong></label>
<div class="light-presets" role="group" aria-label="Выбрать высоту кадра">
<button type="button" data-h="540">Весь вид</button><button type="button" data-h="160">Полфонаря</button><button type="button" data-h="129">Край</button>
</div>
</div>
<div class="light-step">
<button type="button" aria-label="Ниже" id="light-down">−</button>
<input id="light-height" type="range" min="0" max="12" value="3" step="1">
<button type="button" aria-label="Выше" id="light-up">+</button>
</div>
<div class="light-inspect">
<div class="light-modes" role="group" aria-label="Свечение материала">
<button type="button" data-mode="0">Горит</button><button type="button" data-mode="1">Погашен</button><button type="button" data-mode="2">Разница</button>
</div>
<label><input id="light-zoom" type="checkbox" checked> Под лупой</label>
<label><input id="light-cutoff" type="checkbox"> Не считать Δ = 1</label>
</div>
<div class="light-optics" aria-live="polite">
<div><strong>WebGPU</strong><canvas role="img"></canvas><output></output></div>
<div><strong>WebGL2</strong><canvas role="img"></canvas><output></output></div>
<div><strong>Vulkan</strong><canvas role="img"></canvas><output></output></div>
</div>
<div class="light-legend"><span>Изменившихся пикселей во всём кадре ↑</span><span>Попаданий луча <b id="light-hits"></b></span></div>
</div>
<p class="light-state">На снимке показан полный кадр. Чтобы увидеть измерения, нужен JavaScript с поддержкой распаковки gzip.</p>
</div>
<script src="readings.js" defer></script>
<script src="signal.js" defer></script>

На большой открытке затенено то, что осталось за краями нового
кадра. В светлой рамке — место, которое рассматривают три лупы.
Под ними стоят результаты сравнения **двух полных кадров**.
В первом у жёлтого окна башни `u_emission_intensity` равно 1,65.
Во втором я поставил ноль. Осталась жёлтая краска. Геометрия,
камера и освещение причала те же.

В режиме **Разница** жёлтым отмечен каждый пиксель, где поменялся
хотя бы один из трёх восьмибитных каналов. Величина **Δ** — наибольшее
из трёх изменений по модулю. При высоте 129 в настольном кадре
можно увидеть 66 отличий. Стоит исключить изменения ровно
на единицу, и останется одно.

## Положение нижнего угла

У башни есть маленькая архитектурная особенность. Жёлтое окно
`Beacon5` начинается на высоте 1,285 м. Красная площадка `Beacon4`
под ним кончается на высоте 1,2925 м. Стекло на семь с половиной
миллиметров заходит внутрь площадки. Это заметно при
[измерении по вершинам](../editor/gap.md). Если просто взять восемь
вершин жёлтого куба и выбрать самую нижнюю на экране, получится
точка под красной краской.

Нижний **видимый** угол лежит на пересечении двух граней окна
с плоскостью площадки. Его мировые координаты — `(0.84, 1.16, 1.2925)`.
На [открытке](../../engine/postcard.md) проекция этого угла оказывается
в точке `(361.39056, 205.78840)`. Получить её можно без рендеринга.
Здесь `camera` — компонент `CameraComponent` сущности `Camera`
из [Port.scene](https://mirmik.github.io/termin/termin-app/compass/Port.scene).

```python
from termin.geombase import Rect2, Vec3

corner = Vec3(0.84, 1.16, 1.2925)
for h in (540, 130, 129, 128):
    p = camera.try_project_world_point(corner, Rect2(0, 0, 960, h))
    if p is not None:
        print(h, p.screen.x, p.screen.y)
```

У камеры задан [горизонтальный угол](../../render/field-of-view.md)
64° в режиме `FixHorizontal`. При постоянной ширине масштаб проекции
сохраняется. Центр изображения остаётся на середине высоты. Снимем
с окна две строки. Верхний и нижний края приблизятся к центру на одну
строку каждый. Точка окажется на один пиксель ближе к верхнему краю.

Отсюда её координата по вертикали для любой высоты `h` при ширине 960.

```text
y = 205,78840 + (h − 540) / 2
```

Строки нумеруются сверху с нуля. Центр первого пикселя по высоте
лежит на 0,5. У этого, казалось бы, безобидного соглашения есть
неожиданное следствие.

| Высота | До верхнего края, пикс. | Сколько центров видят окно | WebGPU | WebGL2 | Vulkan |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 540 | 205,788 | 1 160 | 1 225 | 1 222 | 14 755 |
| 160 | 15,788 | 535 | 562 | 560 | 7 543 |
| 131 | 1,288 | 3 | 9 | 6 | 850 |
| 130 | 0,788 | 2 | 3 | 3 | 416 |
| **129** | **0,288** | **0** | **1** | **0** | **66** |
| 128 | −0,212 | 0 | 0 | 0 | 0 |

В трёх правых столбцах посчитаны пиксели, в которых видно действие
свечения, при Δ больше нуля. В столбце перед ними для каждого центра
проверялся [луч в сцене](../../platform/web-scene.md). Оба браузерных
запуска совпали во всех точках выбора.

## Треугольник, в который трудно попасть

Уменьшим высоту со 130 до 129. В кадре ещё есть треугольник жёлтого
стекла. Его нижняя вершина на 0,288 пикселя ниже верхнего края
и на 0,212 пикселя выше ближайшего ряда центров. Вызов
`host.pickEntity(361.5, 0.5)` находит красную площадку.
У точки `(361.375, 0.125)` ответ другой. Она уже на стекле.
Из 1 024 лучей через середины клеток сетки 32 × 32 внутри пикселя
`(361, 0)` в стекло попали 150.

<div class="light-study" id="port-density" hidden>
<div class="light-bar">
<span>Плотность экрана</span>
<div class="light-dpr" role="group" aria-label="Пикселей буфера на один пиксель CSS по каждой оси">
<button type="button">1×</button><button type="button">2×</button><button type="button">3×</button><button type="button">4×</button>
</div>
</div>
<svg viewBox="0 0 640 320" role="img" aria-label="Две соседние клетки CSS и кончик фонаря в их верхней части" xmlns="http://www.w3.org/2000/svg">
<rect x="0" y="0" width="640" height="320" fill="#c73521"/>
<path id="light-pane" fill="#ffe169"/>
<path d="M320 0V320" stroke="#fff9de" stroke-dasharray="6 6" stroke-width="2"/>
<g id="light-grid"></g>
</svg>
<div class="light-legend"><span>360</span><span>361</span><span>362</span></div>
<div class="light-reading" aria-live="polite"></div>
</div>

На схеме две соседние клетки верхней строки в [пикселях CSS](../../platform/web-input.md).
По горизонтали виден участок от 360 до 362. Наклонные края окна
пересекают верхнюю границу кадра в 360,407 и 361,784. Точки показывают
центры пикселей буфера. Тёмные пришлись на стекло. При удвоении плотности
ближайший ряд уже достаточно высоко, но один из лучей проходит
чуть левее стекла, следующий — правее. При утроении попадают
сразу два.

| Масштаб | Буфер | Столбцы с попаданием в первой строке | Изменилось в WebGPU | В WebGL2 |
| ---: | ---: | --- | ---: | ---: |
| 1× | 960 × 129 | — | 1 | 0 |
| 2× | 1 920 × 258 | — | 2 | 2 |
| 3× | 2 880 × 387 | 1083, 1084 | 3 | 3 |
| 4× | 3 840 × 516 | 1443, 1444, 1445 | 6 | 6 |

Схема построена по проекциям рёбер. Для таблицы я действительно
менял плотность в Chromium, вызывал `input.syncCanvasSize()`,
проверял размер буфера и снова запускал лучи. Увеличение картинки
на странице после съёмки оставило бы всё в первой строке таблицы.

## Три донесения

Край окна делит пиксель [на две части](../../platform/band.md).
В жёлтую могут попасть лишь некоторые из отсчётов сглаживания. Для ответа на щелчок движку нужна
одна точка. Для цвета пикселя он объединяет несколько отсчётов.
Их положение и результат на границе треугольника могут различаться.

В этих снимках **WebGL2** перестал видеть свечение первым.
В **WebGPU** в столбце 361 над площадкой оставалась яркая точка.
Без свечения у неё было RGB `(220, 99, 2)`, со свечением —
`(240, 205, 6)`. В **Vulkan** в том же месте менялось
`(233, 90, 4)` на `(240, 173, 7)`.

В настольном [конвейере](../../render/pipelines.md) между объединением
отсчётов и тональной кривой стоит `BloomPass`. Он разносит свечение
на соседние пиксели. У [стандартного конвейера Web](../../platform/web-frame.md)
этого прохода нет. Отсюда и последнее донесение. Самое далёкое
по вертикали изменение нашлось в строке 48. Там один канал дрогнул
на единицу.

Снимки сделаны на Linux с программными устройствами SwiftShader
в Chromium и lavapipe в Vulkan. Имена столбцов относятся к этим трём
запускам и их конвейерам. На другом устройстве последним может
погаснуть другой пиксель. Место нижнего угла в кадре можно вычислить
заранее для всех трёх.

## Как повторить измерение

Внутри одного браузерного запуска я менял размер уже открытой
страницы и в конце вернул 960 × 540. Первый и последний PNG совпали.
Настольный [пример на C++](../../engine/postcard.md) начинает каждый
кадр с нового дисплея. Размеры в командной строке относятся к буферу.

Для всех трёх серий нужны полный SDK, [сборка Web](../../platform/web-package.md),
Chromium с поддержкой обоих способов вывода и Linux с Vulkan.
Команды из корня репозитория создают проектную пару в **новом** каталоге.

```bash
tools=docs/districts/platform/signal
work=build/port-light
python3 -I "$tools/pair.py" "$work"
for scene in lit dim; do
    task package:web:project -- --project "$work/$scene" --entry-scene Scenes/Port.scene "$work/$scene.html"
    sdk/bin/termin_builder build linux-dev --project "$work/$scene"
done
cmake -S docs/engine/postcard -B "$work/native" -DCMAKE_PREFIX_PATH="$PWD/sdk"
cmake --build "$work/native"
xvfb-run -a python3 -I "$tools/measure.py" "$work" --postcard "$work/native/postcard" --out "$work/shots"
xvfb-run -a python3 -I "$tools/measure.py" "$work" --density
```

[Подготовка сцен](signal/pair.py) · [Измерение](signal/measure.py) ·
[Таблицы для луп](signal/frames.py) ·
[Матрица камеры](https://github.com/mirmik/termin/blob/master/engine/termin-components/termin-components-render/src/camera_component.cpp) ·
[Состав проходов](https://github.com/mirmik/termin/blob/master/engine/termin-engine/src/default_pipeline_factory.cpp)

Без `--postcard` остаются только браузерные измерения. В каталоге
снимков `results.json` содержит номера пикселей по строкам подряд,
`y × ширина + x`. [Границу между областью вывода и поверхностью](../../render/viewports.md)
стоит проверить и на собственной сцене. Если у неё фиксировано
разрешение цели или задан другой режим камеры, изменение высоты
окна даст другую задачу.
