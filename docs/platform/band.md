# Кому принадлежит пиксель на краю ленты

На дальнем конце пристани стоит ящик, перехваченный тёмно-синей лентой.
В одном кадре на краю ленты видна синяя точка. В другом на её месте
видно жёлтое дерево. Если щёлкнуть по дереву, какой объект вернёт движок?

<link rel="stylesheet" href="band.css">
<div class="hb" id="port-band" markdown="1">
<div class="hb-fallback" markdown="1">

![Пристань. Ящик у дальнего края настила перехвачен синей лентой.](../engine/postcard/port.png)

</div>
<div class="hb-status">На снимке показана пристань. Для сравнения четырёх кадров нужен JavaScript и поддержка распаковки gzip.</div>
<div class="hb-interactive" hidden>
<div class="hb-mode" role="group" aria-label="Что показать на большом экране">
<button type="button">WebGPU</button>
<button type="button">WebGL2</button>
<button type="button">WebGL2 1×</button>
<button type="button">Vulkan</button>
<button type="button">Различия</button>
</div>
<div class="hb-frame">
<canvas width="960" height="540" tabindex="0" role="img" aria-label="Пристань, выбор пикселя"></canvas>
<span class="hb-aim" aria-hidden="true"></span>
</div>
<div class="hb-options">
<select class="hb-pair" aria-label="Сравнить два кадра">
<option value="0,1">WebGPU и WebGL2</option>
<option value="1,2">WebGL2 с 4× и 1×</option>
<option value="0,3">WebGPU и Vulkan</option>
</select>
<label>Δ больше
<select class="hb-threshold" aria-label="Порог разницы">
<option>0</option><option selected>1</option><option>7</option>
<option>20</option><option>50</option><option>100</option>
</select>
</label>
<span class="hb-count" aria-live="polite"></span>
</div>
<div class="hb-display" aria-live="polite" aria-atomic="true">
<b class="hb-coords"></b>
<span>Луч в Web · <b class="hb-entity"></b></span>
<span class="hb-value"></span>
</div>
<div class="hb-lenses">
<div class="hb-zoom"><b>WebGPU · 4×</b>
<div class="hb-facet"><canvas width="13" height="7" aria-hidden="true"></canvas></div>
<output aria-label="RGB · WebGPU · 4×"></output></div>
<div class="hb-zoom"><b>WebGL2 · 4×</b>
<div class="hb-facet"><canvas width="13" height="7" aria-hidden="true"></canvas></div>
<output aria-label="RGB · WebGL2 · 4×"></output></div>
<div class="hb-zoom"><b>WebGL2 · 1×</b>
<div class="hb-facet"><canvas width="13" height="7" aria-hidden="true"></canvas></div>
<output aria-label="RGB · WebGL2 · 1×"></output></div>
<div class="hb-zoom"><b>Vulkan</b>
<div class="hb-facet"><canvas width="13" height="7" aria-hidden="true"></canvas></div>
<output aria-label="RGB · Vulkan"></output></div>
</div>
<div class="hb-points" role="group" aria-label="Места на снимке">
<button type="button" data-x="451" data-y="210">Лента</button>
<button type="button" data-x="350" data-y="192">Фонарь</button>
<button type="button" data-x="417" data-y="269">Тень</button>
<button type="button" data-x="555" data-y="225">Мачта</button>
<button type="button" data-x="490" data-y="346">Катер</button>
<button type="button" data-x="33" data-y="33">Небо</button>
</div>
</div>
</div>
<script src="recordings.js" defer></script>
<script src="band.js" defer></script>

Щелчок по снимку перемещает все четыре лупы. В каждой видно 13 × 7
пикселей без интерполяции. Можно нажать и на соседний квадратик в лупе.
На большом снимке работают стрелки, с Shift — шаг в десять пикселей.
Home возвращает к ленте. В строке под каждой лупой стоят красный,
зелёный и синий каналы центрального пикселя.

## Перейти с ленты на ящик

Сначала по одному пикселю. От верхнего левого угла отсчитано 451 вправо
и 210 вниз, нумерация с нуля. Слева от этой точки оба браузерных
изображения тёмные. Справа оба жёлтые. Разошлись ровно в том столбце,
через который проходит край.

| Столбец в строке 210 | WebGPU | WebGL2 | Выбор в обоих случаях |
| ---: | --- | --- | --- |
| 450 | 6 · 16 · 34 | 6 · 15 · 34 | `Band` |
| 451 | **3 · 8 · 22** | **193 · 122 · 20** | `Band` |
| 452 | 223 · 167 · 3 | 223 · 167 · 3 | `Crate` |

[`pickEntity`](web-scene.md) получает точку, а не площадь пикселя.
Для таблицы я направил лучи через центры трёх соседних квадратов.
У среднего координаты `(451.5, 210.5)`. В обоих запусках плеер вернул
`f261395a-d49d-5721-85c5-3c503e450249`. Так зовут ленту в
[исходной сцене](https://mirmik.github.io/termin/termin-app/compass/Port.scene).

Можно двигаться и медленнее. При той же высоте `host.pickEntity(451.63, 210.5)`
ещё видит ленту, а `host.pickEntity(451.64, 210.5)` уже находит ящик.
Обе точки находятся **в одном пикселе**. Для него существует
единственная тройка RGB и по меньшей мере два правильных ответа
на вопрос о выборе.

## Если убрать сглаживание

В двух обычных браузерных запусках цвет и глубина действительно имели
по четыре отсчёта на пиксель. Это проверено при создании текстур
и буферов. В третьем запуске я оставил тот же WebGL2 и тот же пакет,
но при опросе возможностей сообщил, что у формата `RGBA16F` нет
многовыборочного режима. [Фабрика конвейера](web-frame.md)
выбрала один отсчёт. Это контрольный опыт. Именно его показывает
лупа **WebGL2 · 1×**.

В спорном столбце вместо `193 · 122 · 20` получилось `2 · 3 · 9`.
По всему кадру изменение коснулось только 5 147 пикселей.
На карте «WebGL2 с 4× и 1×» при пороге 0 жёлтой линией обведены
мачта, наклонная кромка настила и даже узкий шов между досками.
Контур получен из одного сравнения цветов. Сведений о том,
где лежат рёбра мешей, для этого рисунка не потребовалось.

Линия объясняет, почему интереснее всего смотреть на границы.
Точной причины каждого расхождения между разными графическими API
по двум PNG установить нельзя. В частности, оба штатных снимка
сделаны **со** сглаживанием. Положение отдельных отсчётов
внутри пикселя в этих записях не измерялось.

Четвёртая лупа показывает [открытку из C++](../engine/postcard.md).
У неё та же камера и другой путь от поверхности дисплея до PNG.
Программа сама переводит линейный RGB в sRGB, при этом обходится без
пространственного дизеринга браузерного плеера. Эту пару кадров
полезно сравнить у огня маяка. Под ним виден отблеск и на красном
козырьке.

## Как читать карту различий

Для каждой пары картинок выбирается наибольшая из трёх абсолютных
разностей каналов. Это и есть Δ. У среднего пикселя ленты сверху
`max(190, 114, 2) = 190`. Жёлтым отмечаются все точки, у которых
Δ **строго больше** выбранной границы. Изменение порога не влияет
на показания луп.

У WebGPU и WebGL2 при нулевом пороге различаются 315 543 пикселя
из 518 400. Стоит разрешить расхождение на единицу, как число падает
до 3 193. С разницей больше ста остаётся всего 61. А если вместо
цветов сравнить UUID, возвращённые по центрам пикселей, расхождений
не будет вообще.

Из трёх таблиц попаданий хватило одной. В ней 54 917 попаданий
по 41 сущности, в том числе 541 по ленте. В сцене есть ещё камера,
источник света и две сваи, в которые из этой точки ни разу не попал
луч. Их имена `Post1_0` и `Post1_1`. Ту же пару можно найти
[другим способом в редакторе](https://mirmik.github.io/termin/termin-app/lamp/).

## Откуда взяты числа

[Сборка пристани](web-package.md) даёт один `Port.html`.
[Программа измерения](harbor/measure.py) открывает его в Chromium
со SwiftShader. Перед каждым обходом она останавливает цикл.
[Короткая функция](harbor/pick.js) опрашивает `host.pickEntity`
по строкам, сохраняя серии одинаковых попаданий с правой границей
за последним пикселем. Все три обхода занимают 1 555 200 запросов.
Для Vulkan используется уже записанный PNG с llvmpipe. Отдельного
опроса геометрии Vulkan здесь нет.

В Linux после сборки просмотрщика опыт можно повторить из корня
репозитория. Программа использует тот же запуск Chromium и чтение PNG,
что [проверка автономного HTML](https://github.com/mirmik/termin/blob/master/platform/termin-web-core/tests/viewer_browser_smoke.py).

```bash
xvfb-run -a python3 -I docs/platform/harbor/measure.py build/Port.html --data build/band.js
```

[Запись для этой статьи](band/recordings.js) содержит исходные тройки
RGB всех четырёх кадров и таблицу попаданий. Снимки в других версиях
драйвера или браузера могут отличаться. Чтобы изучить единственную
тёмную точку на ленте, читателю достаточно этой страницы.
