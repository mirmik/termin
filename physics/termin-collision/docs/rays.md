# Откуда начинается луч

У сферы и капсулы одинаковый радиус. Луч проходит через обе по
диаметру, слева направо. Пока начало луча снаружи, ответы совпадают.
Стоит сдвинуть начало чуть глубже первой стенки, и точка попадания
на сфере перескакивает на противоположную сторону. У капсулы она
поедет вместе с началом луча.

На рисунке два независимых запроса в плоскости XZ. В обоих случаях
центр формы в начале координат, радиус 1, направление луча +X.
Концы осевого отрезка капсулы лежат на высотах Z = ±0,65.

<link rel="stylesheet" href="ray.css">
<div id="termin-ray-study" hidden>
<form autocomplete="off">
<div class="ray-selection">
<label for="ray-origin">Начало луча по X · <output id="ray-value" for="ray-origin"></output></label>
<div class="ray-controls">
<button type="button" value="-3">Слева</button>
<button type="button" value="-1">У входа</button>
<button type="button" value="-0.5">Внутри</button>
<button type="button" value="1.5">За телом</button>
</div>
</div>
<input type="range" min="-3" max="2.5" step="0.05" id="ray-origin" value="-0.5">
</form>
<div class="ray-figures">
<div class="ray-unit">
<div class="ray-reading ray-title"><span>Сфера</span><output class="ray-where"></output></div>
<svg viewBox="0 0 420 252" role="img" aria-label="Сфера в разрезе. Луч вправо по диаметру.">
<defs>
<pattern id="ray-grid-0" width="30" height="30" x="10" y="28" patternUnits="userSpaceOnUse">
<path d="M30 0H0V30" stroke="#628592" stroke-opacity=".38" fill="none"/>
</pattern>
</defs>
<rect x="10" y="7" width="400" height="218" fill="url(#ray-grid-0)"/>
<rect x="160" y="58" width="120" height="120" rx="60" fill="#26636c" stroke="#87c7cd" stroke-width="2.4"/>
<path d="M220 109V127" stroke="#8bd3cb" stroke-width="2.2"/>
<path d="M14 118H404M160 214V225M220 214V225M280 214V225" stroke="#98b5be" stroke-width="1.6"/>
<g fill="#e1eff4" font-size="18" text-anchor="middle">
<text x="160" y="246">−1</text><text x="220" y="246">0</text><text x="280" y="246">1</text><text x="399" y="246">X</text>
</g>
<line class="ray-axis" x2="397" y1="118" y2="118" stroke="#ffc078" stroke-width="2.8" stroke-dasharray="7 5"/>
<path d="M390 110L406 118L390 126Z" fill="#ffc078"/>
<path class="ray-segment" stroke="#ffc078" stroke-width="4.3"/>
<circle class="ray-start" r="6.5" cy="118" fill="#ffc078" stroke="#112833" stroke-width="2"/>
<circle class="ray-contact" cy="118" r="10" fill="none" stroke="#9affdb" stroke-width="3.6"/>
<g class="ray-arrow">
<path d="M0 -12V-26H52M44 -34L55 -26L44 -18" fill="none" stroke="#9affdb" stroke-width="3"/>
</g>
</svg>
<div class="ray-reading"><span>Путь от начала луча</span><output class="ray-travel"></output></div>
<div class="ray-reading"><span>Зазор до формы</span><output class="ray-gap"></output></div>
<div class="ray-reading"><span>Нормаль</span><output class="ray-normal"></output></div>
</div>
<div class="ray-unit">
<div class="ray-reading ray-title"><span>Капсула</span><output class="ray-where"></output></div>
<svg viewBox="0 0 420 252" role="img" aria-label="Капсула в разрезе. Луч вправо по диаметру.">
<defs>
<pattern id="ray-grid-1" width="30" height="30" x="10" y="28" patternUnits="userSpaceOnUse">
<path d="M30 0H0V30" stroke="#628592" stroke-opacity=".38" fill="none"/>
</pattern>
</defs>
<rect x="10" y="7" width="400" height="218" fill="url(#ray-grid-1)"/>
<rect x="160" y="19" width="120" height="198" rx="60" fill="#26636c" stroke="#87c7cd" stroke-width="2.4"/>
<path d="M220 79V157" stroke="#8bd3cb" stroke-width="2.2" stroke-dasharray="6 4"/>
<path d="M14 118H404M160 214V225M220 214V225M280 214V225" stroke="#98b5be" stroke-width="1.6"/>
<g fill="#e1eff4" font-size="18" text-anchor="middle">
<text x="160" y="246">−1</text><text x="220" y="246">0</text><text x="280" y="246">1</text><text x="399" y="246">X</text>
</g>
<line class="ray-axis" x2="397" y1="118" y2="118" stroke="#ffc078" stroke-width="2.8" stroke-dasharray="7 5"/>
<path d="M390 110L406 118L390 126Z" fill="#ffc078"/>
<path class="ray-segment" stroke="#ffc078" stroke-width="4.3"/>
<circle class="ray-start" r="6.5" cy="118" fill="#ffc078" stroke="#112833" stroke-width="2"/>
<circle class="ray-contact" cy="118" r="10" fill="none" stroke="#9affdb" stroke-width="3.6"/>
<g class="ray-arrow">
<path d="M0 -12V-26H52M44 -34L55 -26L44 -18" fill="none" stroke="#9affdb" stroke-width="3"/>
</g>
</svg>
<div class="ray-reading"><span>Путь от начала луча</span><output class="ray-travel"></output></div>
<div class="ray-reading"><span>Зазор до формы</span><output class="ray-gap"></output></div>
<div class="ray-reading"><span>Нормаль</span><output class="ray-normal"></output></div>
</div>
</div>
<div class="ray-legend"><span class="ray-gold">● Начало луча</span> · <span class="ray-mint">○ Попадание</span> · Светлая стрелка показывает нормаль</div>
</div>
<script src="ray.js" defer></script>

В положении X = −0,5 до выхода из сферы остаётся 1,5. Нормаль
на правой стенке направлена **вдоль луча**. У капсулы начало луча
уже принадлежит телу, ответ получен на месте. Поверхности в этой
точке нет, нормаль нулевая. Код, который ставит предмет на пол
по нормали попадания, должен проверить её длину.

## Два расстояния

У `termin.colliders.RayHit` и `termin.collision.RayHit` поле
называется одинаково. Разница заметна ещё до входа в сферу.

```python
from termin.colliders import SphereCollider
from termin.collision import CollisionWorld
from termin.geombase import Ray3, Vec3

sphere = SphereCollider(1)
ray = Ray3(Vec3(-2, 0, 0), Vec3(1, 0, 0))
world = CollisionWorld()
world.add(sphere)
a = sphere.closest_to_ray(ray)
b = world.raycast_closest(ray)
assert a.hit() and b.hit()
assert a.distance == 0 and b.distance == 1
assert b.point.x == -1 and b.normal.x == -1
```

Запрос к примитиву ищет две точки, одну на луче и одну на форме.
Его `distance` измеряет **зазор между ними**. При пересечении точки
совпадают, даже если само пересечение в километре отсюда. Проверка
`hit()` у примитива допускает зазор меньше 10⁻⁸.

[Мир](collision-world.md) оставляет только попадания и измеряет
**путь от начала луча** до `point_on_ray`. Эта точка становится
`point` в ответе мира. `raycast_closest` при промахе возвращает
пустой `RayHit`, у которого `collider` равен `None` в Python,
`hit()` ложно и `distance` тоже равен нулю. Поэтому ни один из двух
нулей сам по себе не означает «мы уже на поверхности».

| Начало по X | Зазор до обеих форм | Путь до попадания на сфере | Путь до попадания на капсуле |
| --- | --- | --- | --- |
| −3 | 0 | 2 | 2 |
| −1 | 0 | 0 | 0 |
| −0,5 | 0 | 1,5 | 0 |
| 1,5 | 0,5 | промах | промах |

## Поверхность и нормаль

Нормаль попадания задана в мировых координатах и направлена наружу.
У повёрнутого ящика все лучи, встретившие одну и ту же грань вдали
от рёбер, получают одинаковую нормаль. Направление из центра ящика
к точке попадания менялось бы у каждого луча.

* У сферы выбирается первый неотрицательный корень квадратного уравнения.
  Луч изнутри пересекает поверхность при выходе.
* У ящика за вход и выход отвечают разные грани. Изнутри берётся
  выход. У выпуклой оболочки выбирается ближайшее пересечение с одним
  из треугольников. И там и там при неравномерном масштабе направление
  нормали требует обратного транспонированного преобразования.
* У капсулы с ненулевой осью сначала проверяется расстояние от начала
  луча до осевого отрезка. Изнутри возвращается само начало, на границе
  сохраняется нормаль. Когда длина оси меньше 10⁻¹⁰, код переходит к
  пересечению со сферой. С этой сменой меняется и ответ изнутри.

Конструктор `Ray3(origin, direction)` нормирует конечное направление
длиной больше 10⁻¹⁰. Если записать поле `direction` напрямую, это
условие становится ответственностью вызывающего. В частности, расчёт
пересечения со сферой предполагает единичный вектор.

Рисунок воспроизводит одномерный случай с шагом 0,05. Для наклонной
поверхности, неоднородного масштаба и выхода изнутри см.
[проверки нормалей](https://github.com/mirmik/termin/blob/master/physics/termin-collision/tests/test_raycast_normals.cpp).
Связь луча с пикселем разобрана в статье
[об области вывода](https://mirmik.github.io/termin/render/viewports/).
