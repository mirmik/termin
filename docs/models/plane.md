# Куда уходит точка пересечения

Если одну из двух прямых медленно повернуть, их пересечение уйдёт
за правый край листа. Чуть позже оно вернётся с левого края.
Между этими событиями у прямых было общее направление. В библиотеке
`termin.ga201` все три положения можно записать одним типом `Point2`.

<link rel="stylesheet" href="../model.css">
<div id="termin-plane" class="termin-model" hidden>
<svg viewBox="0 0 432 350" role="img" aria-label="Прямая вращается вокруг точки на высоте 3. Сверху видно пересечение с горизонталью на высоте 1, снизу обратная координата пересечения">
<defs>
<pattern id="plane-net" width="31" height="31" x="216" y="188" patternUnits="userSpaceOnUse">
<path d="M31 0H0V31" stroke="#c4dbec" stroke-opacity=".14" fill="none"/>
</pattern>
<clipPath id="plane-paper"><rect x="30" y="18" width="372" height="201" rx="5"/></clipPath>
</defs>
<rect width="432" height="350" fill="#172736" rx="8"/>
<g clip-path="url(#plane-paper)">
<rect x="30" y="18" width="372" height="201" fill="url(#plane-net)"/>
<path d="M30 188H402M216 18V219" stroke="#7f9cac" stroke-width="1.5"/>
<path d="M30 157H402" stroke="#7cf2cf" stroke-width="3"/>
<path id="plane-line" stroke="#ffbc7b" stroke-width="3"/>
<circle cx="216" cy="95" r="5" stroke="#ffbc7b" stroke-width="2.5" fill="#172736"/>
</g>
<circle id="plane-cross" cy="157" r="7" stroke="#101e2b" stroke-width="2" fill="#f3f8fd"/>
<path id="plane-arrow" stroke="#f3f8fd" stroke-width="3" fill="none"/>
<g fill="#e4eff4" font-size="17">
<text x="193" y="210">0</text><text x="24" y="210">−6</text><text x="397" y="210">6</text>
<text x="11" y="163" fill="#7cf2cf">1</text>
<text x="11" y="101" fill="#ffbc7b">3</text>
<text x="216" y="253" text-anchor="middle">Обратная координата z / x</text>
<path d="M30 286H402M30 279V293M216 275V297M402 279V293" stroke="#7f9cac" stroke-width="2"/>
<circle id="plane-ratio" cy="286" r="7" fill="#ffbc7b"/>
<g text-anchor="middle"><text x="32" y="321">−0,5</text><text x="216" y="321">0</text><text x="402" y="321">0,5</text></g>
</g>
</svg>
<div class="model-controls">
<div class="model-b">y = 1</div>
<div class="model-a">k · x + y = 3</div>
<label for="plane-k">Коэффициент k <strong id="plane-value"></strong></label>
<input id="plane-k" type="range" min="-1" max="1" step="0.001" value="0.5">
<div class="model-row" role="group" aria-label="Задать коэффициент k">
<button type="button" data-k="-0.5">−0,5</button>
<button type="button" data-k="0">0</button>
<button type="button" data-k="0.5">0,5</button>
</div>
<div class="model-values" aria-live="polite">
<div>x / z <strong id="plane-x"></strong></div>
<div>z / x <strong id="plane-inverse"></strong></div>
<div><strong id="plane-state"></strong></div>
</div>
</div>
</div>
<script src="plane.js" defer></script>

На верхнем рисунке виден участок плоскости шириной 12 единиц.
Наклонная прямая проходит через точку `(0, 3)`. С горизонталью
`y = 1` она встречается при `x = 2 / k`. При `k = 0,001` до места
встречи пришлось бы отложить две тысячи клеток. На нижней шкале
отложена обратная величина. Пока точка уходит за край, метка
преспокойно проходит через нуль.

## Три числа для двух координат

`Point2(x, y, z=1)` хранит однородные координаты. При `z ≠ 0`
положение на листе равно `(x / z, y / z)`. Умножение всей тройки
на одно и то же ненулевое число его сохраняет. Метод `unitized()`
возвращает новую точку с последней координатой 1.

`Line2(a, b, c)` из `termin.ga201.line` задаёт прямую
`a x + b y + c z = 0`. Конструктор делит все три коэффициента
на длину нормали `(a, b)`. Нужна ненулевая нормаль.
`line.parameter_point(t)` отсчитывает расстояние от основания
перпендикуляра, опущенного из начала координат, в направлении
`(−b, a)` после нормировки.

| Операция из `termin.ga201.join` | Результат |
| --- | --- |
| `join_point_point(p, q)` | Прямая через две разные конечные точки. Перемена порядка меняет знак нормали |
| `meet(l, k)` | Точка пересечения, возможно с нулевым `z` |
| `projection_point_line(p, l)` | Основание перпендикуляра в однородных координатах |
| `oriented_distance(p, l)` | Знаковое расстояние в виде отношения `Magnitude`. У конечной точки число даёт `to_float()` |

Для прямых с рисунка `meet` даёт тройку, пропорциональную
`(−2, −k, −k)`. При `k = 0` остаётся `(−2, 0, 0)`. Это бесконечно
удалённая точка горизонтальных прямых. `is_infinite()` проверяет
**точное равенство** `z` нулю. Вызывать `unitized()` в этом случае
нельзя. У совпавших прямых получится тройка нулей. Для неё
`is_infinite()` тоже истинно, хотя сама тройка вообще не задаёт точку.

## Что можно перенести

Направление можно повернуть. Перенос ему безразличен, поскольку
слагаемые переноса в `Motor2.transform_point` умножаются на `z`.

```python
from math import pi
from termin.ga201 import Motor2
from termin.ga201.join import join_point_point, meet
from termin.ga201.point import Point2

rail = join_point_point(Point2(0, 1), Point2(4, 1))
other = join_point_point(Point2(0, 3), Point2(4, 3))
horizon = meet(rail, other)
print(horizon, horizon.is_infinite())

move = Motor2.translation(5, 0) * Motor2.rotation(pi / 2)
print(move.transform_point(Point2(2, 0)).unitized())
print(move.transform_point(horizon))
```

Две параллельные прямые дали `(−2, 0, 0)`. Поворот на четверть оборота
и перенос на пять единиц вправо превратили точку `(2, 0)` в `(5, 2)`.
У направления осталась только вертикальная составляющая −2 с точностью
до округления. В произведении движений первым срабатывает правое.

`Motor2.rotation` принимает радианы. `Motor2.translation` принимает
полный перенос, а в самом объекте хранится его половина для чистого
сдвига. Соседний `Screw2(m, v)` отдаёт через `as_array()` тройку
`[m, vₓ, vᵧ]`. В [уравнениях ротора](rotor.md) угловая составляющая,
наоборот, последняя.

## Границы библиотеки

`termin-pga` сохраняет исследовательские модули Python. У сценовых
[преобразований](https://mirmik.github.io/termin/termin-scene/transforms/) и
[запросов столкновений](https://mirmik.github.io/termin/termin-collision/rays/) свои типы и правила.
Помимо проективной алгебры в пакете есть функции над массивами NumPy.

* [`termin.geomalgo.project`](https://github.com/mirmik/termin/blob/master/physics/termin-pga/python/termin/geomalgo/project.py)
  проецирует точку на плоскость, прямую или AABB. В первых двух
  случаях нужны ненулевые нормаль или направление.
* [`baricoords_of_point_simplex`](https://github.com/mirmik/termin/blob/master/physics/termin-pga/python/termin/geomalgo/baricenter.py)
  принимает точку длины `n` и `n + 1` аффинно независимых вершин
  строками. Сумма весов равна единице и за пределами симплекса.
* [`termin.closest`](https://github.com/mirmik/termin/blob/master/physics/termin-pga/python/termin/closest.py)
  ищет ближайшие точки отрезков и капсул.
  [`termin.algeom`](https://github.com/mirmik/termin/blob/master/physics/termin-pga/python/termin/algeom.py)
  подбирает квадрику по точкам, а
  [`termin.solve.linear_solve`](https://github.com/mirmik/termin/blob/master/physics/termin-pga/python/termin/solve.py)
  возвращает только вектор из `numpy.linalg.lstsq`.

[Точка](https://github.com/mirmik/termin/blob/master/physics/termin-pga/python/termin/ga201/point.py) ·
[Прямая](https://github.com/mirmik/termin/blob/master/physics/termin-pga/python/termin/ga201/line.py) ·
[Пересечение и расстояние](https://github.com/mirmik/termin/blob/master/physics/termin-pga/python/termin/ga201/join.py) ·
[Движение](https://github.com/mirmik/termin/blob/master/physics/termin-pga/python/termin/ga201/motor.py)
