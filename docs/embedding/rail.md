# Куда пропали 250 миллиметров

У каретки есть четверть метра свободного хода. На стенде в мастерской
датчик показывает каждый миллиметр. Стенд переносят к месту установки,
вводят в программу геодезические координаты, и вдруг показания идут
скачками по 62,5 мм. На следующей площадке датчик вовсе перестаёт
замечать движение.

У нашего датчика одна строка в программе. Он читает
`head.WorldMatrix.Translation.X`.

<link rel="stylesheet" href="rail.css">
<div class="pier-rail" id="pier-rail" hidden>
<div class="rail-place">
<span>Начало рельса по X</span>
<div role="group" aria-label="Расстояние от начала координат">
<button type="button" value="0">0</button>
<button type="button" value="10000">10 км</button>
<button type="button" value="100000">100 км</button>
<button type="button" value="1000000">1 000 км</button>
<button type="button" value="5000000">5 000 км</button>
</div>
</div>
<svg viewBox="0 0 480 346" role="img" aria-labelledby="rail-title rail-desc">
<title id="rail-title">Каретка на рельсе и показания двух датчиков</title>
<desc id="rail-desc">Бирюзовая метка показывает локальное смещение. Оранжевая — смещение по мировой матрице одинарной точности. График внизу показывает все 251 измерение.</desc>
<defs>
<pattern id="rail-ticks" width="16" height="19" x="48" y="46" patternUnits="userSpaceOnUse">
<path d="M.6 0V12M3.8 0V5M7 0V5M10.2 0V5M13.4 0V5" stroke="#88a4b7"/>
</pattern>
<pattern id="rail-grid" width="80" height="32" x="48" y="143" patternUnits="userSpaceOnUse">
<path d="M80 0H0V32" fill="none" stroke="#385064" stroke-width="1.5"/>
</pattern>
<g id="rail-slide">
<rect x="-17" y="26" width="34" height="18" rx="3" fill="#68e4d3"/>
<path d="M-8 43H8L0 55Z" fill="#68e4d3"/>
<path d="M0 26V43" stroke="#103e4b" stroke-width="2"/>
<circle cx="-10" cy="35" r="3" fill="#103e4b"/>
<circle cx="10" cy="35" r="3" fill="#103e4b"/>
</g>
</defs>
<rect width="480" height="346" rx="10" fill="#122636"/>
<rect x="34" y="26" width="428" height="19" rx="4" fill="#3c5261"/>
<path d="M36 31H460M36 39H460" stroke="#879cab" stroke-width="1.5"/>
<rect x="48" y="46" width="400" height="18" fill="url(#rail-ticks)"/>
<path d="M48 46v13M128 46v13M208 46v13M288 46v13M368 46v13M448 46v13" stroke="#d8e5ee" stroke-width="1.5"/>
<use href="#rail-slide" id="rail-head"/>
<path id="rail-read" fill="#ffb258" d="M0 50l-7 11h14Z"/>
<g fill="#e1ecf3" font-size="13" text-anchor="middle">
<text x="48" y="78">0</text><text x="128" y="78">50</text><text x="208" y="78">100</text>
<text x="288" y="78">150</text><text x="368" y="78">200</text><text x="448" y="78">250</text>
</g>
<text x="48" y="115" fill="#d7e2ea" font-size="14">Что видит датчик, мм</text>
<text id="rail-count" x="448" y="115" fill="#ffb258" font-size="14" text-anchor="end"/>
<rect x="48" y="143" width="400" height="160" fill="url(#rail-grid)" stroke="#385064"/>
<g fill="#b5cbd9" font-size="13" text-anchor="end">
<text x="39" y="148">250</text><text x="39" y="180">200</text><text x="39" y="212">150</text>
<text x="39" y="244">100</text><text x="39" y="276">50</text><text x="39" y="308">0</text>
</g>
<path d="M48 303L448 143" stroke="#68e4d3" stroke-width="2.7"/>
<path id="rail-curve" stroke="#ffb258" stroke-width="2.7" fill="none" stroke-linejoin="round"/>
<path id="rail-guide" stroke="#e1ecf3" stroke-dasharray="3 4"/>
<circle id="rail-local" r="6.8" fill="#68e4d3" stroke="#122636" stroke-width="1.5"/>
<circle id="rail-sample" r="4.3" fill="#ffb258" stroke="#122636" stroke-width="1.5"/>
<g font-size="13" fill="#b5cbd9" text-anchor="middle">
<text x="48" y="325">0</text><text x="128" y="325">50</text><text x="208" y="325">100</text>
<text x="288" y="325">150</text><text x="368" y="325">200</text><text x="448" y="325">250</text>
</g>
<path id="rail-touch" fill="transparent" d="M35 12H463V334H35Z"/>
</svg>
<div class="rail-control">
<label for="rail-step">Ход по рельсу</label>
<output for="rail-step" id="rail-mm"></output>
<button type="button" id="rail-back" aria-label="Назад на один миллиметр">−</button>
<input type="range" min="0" max="250" step="1" value="32" id="rail-step">
<button type="button" id="rail-next" aria-label="Вперёд на один миллиметр">+</button>
</div>
<div class="rail-result" aria-live="polite">
<span>По мировой матрице <b id="rail-world"></b></span>
<span>При вычитании в double <b id="rail-relative"></b></span>
</div>
</div>
<script src="rail.js" defer></script>

Бирюзовая метка едет с кареткой. Оранжевая показывает смещение,
вычисленное по мировой матрице C#. Установите начало рельса в
1 000 км от нуля и переключайтесь между 31 и 32 мм. На этом участке
вся разница между двумя показаниями приходится на **один**
миллиметр пути. В обе стороны от него есть по нескольку десятков
миллиметров, на которых показание вовсе не меняется.

## Два способа взять разность

В [сцене](csharp.md) всего две сущности. Корневой `rail` сдвинут
на целое число метров вдоль X. Его дочерняя сущность `head` движется
вдоль той же оси. Поворотов нет, оба масштаба единичны. В этих
условиях разность мировых координат должна давать попросту
`head.Position.X`.

На практике вот что вернуло [приложение .NET](pier/Program.cs)
в 251 положении, по одному на каждый целый миллиметр с обоими
концами отрезка.

| Начало рельса | Шаг соседних `float` вблизи рельса | Различимых положений по `WorldMatrix` | Самая большая ошибка |
| --- | ---: | ---: | ---: |
| 0 | Зависит от точки | 251 | меньше 0,00001 мм |
| 10 км | 0,9765625 мм | 251 | 0,484375 мм |
| 100 км | 7,8125 мм | 33 | 3,875 мм |
| 1 000 км | 62,5 мм | 5 | 31 мм |
| 5 000 км | 500 мм | 1 | 250 мм |

При `X = 1 000 000` в мировом положении каретки можно записать
`1 000 000,0000` или `1 000 000,0625` метра. Между ними нет
значения типа `float`. На отметке в 31 мм ближе первое число,
на 32 мм — второе. Перевод уже прочитанного результата в `double`
точность не восстановит.

У последней строки есть тонкость. Ровно 250 мм приходятся на
середину между соседними значениями. При округлении к ближайшему
с выбором чётного на середине остаётся нижнее число. Все положения,
**включая конец пути**, попали в одну точку.

## Где остаются миллиметры

[Нативное преобразование](https://github.com/mirmik/termin/blob/master/engine/termin-scene/src/tc_entity_pool.c)
составляется в двойной точности. Дробные биты исчезают при
[создании Matrix4x4](https://github.com/mirmik/termin/blob/master/termin-csharp/Termin.Native/EntityPool.cs).
Если мировые точки всё-таки нужны, можно сначала вычесть начало
локальной системы в `double` и лишь затем перейти к `float`.

```csharp
var m = new double[16];
TerminCore.EntityPoolGetWorldMatrix(head.Pool.Handle, head.Id, m);
double relative = m[12] - origin;
```

Массив передаётся нативному коду, поэтому в нём нужны все 16 мест,
даже когда интересует одна координата. В
[порядке по столбцам](https://github.com/mirmik/termin/blob/master/core/termin-base/include/geom/tc_affine3.h)
перенос по X находится под индексом 12. Здесь `origin` — точная
координата начала рельса в метрах. На каждой из пяти площадок датчик различил
все 251 положение. Наибольшее отклонение от заданного хода оказалось
меньше восьми нанометров. Оно уже присутствовало в локальной
координате `mm / 1000f`.

Для повёрнутого рельса одна разность по X будет только проекцией
перемещения на мировую ось. Если нужны деления шкалы самого рельса,
естественное место измерения — в его [локальной системе](https://mirmik.github.io/termin/termin-scene/transforms/).

[Таблица всех измерений](rail/rail.csv) получена в режиме `rail`
[программы Pier](nuget.md). Схема повторяет округления двух
преобразований с помощью `Math.fround`. Значения сверены с файлом
на всех 1 255 шагах. В этом опыте нет камеры и видеокарты.
Точность переноса вершины на экране — уже следующий вопрос.
