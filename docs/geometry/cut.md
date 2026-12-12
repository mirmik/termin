# Когда вычитание добавляет материал

В плите размером 6 × 3 нужно вырезать проём 2 × 1,5. Пока проём
лежит в середине, можно выдавить готовую рамку или прорезать уже
готовую плиту. Но стоит сдвинуть проём за край, и у первой детали
появится кусок, которого в заготовке никогда не было.

Пунктиром показан прямоугольник проёма. На рисунке можно двигать
его вдоль X. Вид вдоль оси Z, толщина обеих деталей 0,4.

<link rel="stylesheet" href="cut.css">
<div id="termin-cut" hidden>
<form autocomplete="off">
<div class="cut-choice">
<label for="cut-x">Центр проёма по X · <output for="cut-x" id="cut-position"></output></label>
<div>
<button type="button" value="0">Внутри</button>
<button type="button" value="2.5">На краю</button>
<button type="button" value="4.5">Снаружи</button>
</div>
</div>
<input type="range" min="0" max="5" step="0.05" id="cut-x" value="2.5">
</form>
<div class="cut-projections">
<div>
<div class="cut-head"><b>Вычитание контуров</b><span>V = <output id="cut-volume-0"></output></span></div>
<svg viewBox="-3.45 -2 9.95 4" role="img" aria-label="Вычитание контуров. Проекция вдоль оси Z.">
<defs>
<pattern id="grid0" width=".5" height=".5" patternUnits="userSpaceOnUse">
<path d="M.5 0H0V.5" fill="none" stroke="#698E90" stroke-opacity=".6" stroke-width=".023"/>
</pattern>
<pattern id="sliver0" width=".22" height=".22" patternUnits="userSpaceOnUse" patternTransform="rotate(32)">
<rect width=".22" height=".22" fill="#F5BA6F"/>
<path d="M0 0V.22" stroke="#9D4D27" stroke-width=".075"/>
</pattern>
</defs>
<rect x="-3.45" y="-2" width="9.95" height="4" fill="url(#grid0)"/>
<path d="M0 -1.9V1.9M-3.4 0H6.35" stroke="#638786" stroke-width=".022" stroke-opacity=".8"/>
<path class="cut-area" fill-rule="evenodd" stroke="#76E5CE" stroke-width=".038" fill="#267479"/>
<rect class="cut-piece" y="-.75" height="1.5" fill="url(#sliver0)"/>
<rect class="cut-tool" y="-.75" height="1.5" width="2" fill="none" stroke="#FFBE8B" stroke-width=".066" stroke-dasharray=".17 .085"/>
</svg>
</div>
<div>
<div class="cut-head"><b>Вычитание тел</b><span>V = <output id="cut-volume-1"></output></span></div>
<svg viewBox="-3.45 -2 9.95 4" role="img" aria-label="Вычитание тел. Проекция вдоль оси Z.">
<defs>
<pattern id="grid1" width=".5" height=".5" patternUnits="userSpaceOnUse">
<path d="M.5 0H0V.5" fill="none" stroke="#698E90" stroke-opacity=".6" stroke-width=".023"/>
</pattern>
<pattern id="sliver1" width=".22" height=".22" patternUnits="userSpaceOnUse" patternTransform="rotate(32)">
<rect width=".22" height=".22" fill="#F5BA6F"/>
<path d="M0 0V.22" stroke="#9D4D27" stroke-width=".075"/>
</pattern>
</defs>
<rect x="-3.45" y="-2" width="9.95" height="4" fill="url(#grid1)"/>
<path d="M0 -1.9V1.9M-3.4 0H6.35" stroke="#638786" stroke-width=".022" stroke-opacity=".8"/>
<path class="cut-area" fill-rule="evenodd" stroke="#76E5CE" stroke-width=".038" fill="#267479"/>
<rect class="cut-piece" y="-.75" height="1.5" fill="url(#sliver1)"/>
<rect class="cut-tool" y="-.75" height="1.5" width="2" fill="none" stroke="#FFBE8B" stroke-width=".066" stroke-dasharray=".17 .085"/>
</svg>
</div>
</div>
<p class="cut-status" aria-live="polite"></p>
</div>
<script src="cut.js" defer></script>

## Что именно вычли

В `termin.csg.cad` выражение `panel - window` для двух **контуров**
добавляет к профилю ещё одну замкнутую линию. При выдавливании
библиотека строит поперечное сечение по правилу чётности
(`EvenOdd`). Точка, попавшая внутрь одного из двух прямоугольников,
принадлежит сечению. Точка внутри обоих оказывается в отверстии.

Пока маленький прямоугольник целиком внутри большого, этого достаточно.
За правой границей плиты меняется самое интересное. Там точка внутри
маленького прямоугольника снова охвачена **ровно одним** контуром.
Так появляется заштрихованная часть.

У двух [тел](solids.md) знак минус задаёт разность объёмов. Любая
точка результата должна принадлежать исходной плите. За её краем
материала не появится, куда бы мы ни подвинули второй брусок.

```python
from termin.csg.cad import box, rect

def parts(x):
    panel = rect(6, 3)
    window = rect(2, 1.5).move(x, 0)
    by_profile = (panel - window).extrude(0.4)
    slab = box(6, 3, 0.4).move(0, 0, 0.2)
    tool = box(2, 1.5, 1).move(x, 0, 0.2)
    return by_profile, slab - tool

for x in (0, 2.5, 4.5):
    a, b = parts(x)
    print(x, round(a.volume, 2), round(b.volume, 2))
```

У обеих заготовок нижняя грань на Z = 0. Прямоугольник выдавливается
вверх. У `box` начало координат по умолчанию в центре, поэтому центр
плиты смещён вверх на половину толщины. Высота вычитаемого тела взята
с запасом, чтобы обе его торцевые грани оказались снаружи.

| X центра проёма | Объём после выдавливания профиля | Объём после вычитания тел |
| --- | --- | --- |
| 0 | 6,0 | 6,0 |
| 2,5 | 6,6 | 6,3 |
| 4,5 | 8,4 | 7,2 |

При X = 2,5 за край выходит полоса шириной 0,5. Разница объёмов
составляет ровно 0,5 × 1,5 × 0,4 = 0,3. В последней строке от плиты
уже ничего не отрезано. У первого результата при этом две отдельные
части, суммарный объём которых на 1,2 больше исходного.

## Как выбрать операцию

Сквозные отверстия, целиком лежащие внутри контура, удобно хранить
прямо в [эскизе](document.md). При нескольких отверстиях правило
чётности действует на все линии сразу. Там, где два отверстия
наложились друг на друга, в пределах внешнего контура снова будет
материал. Чтобы перекрывающиеся вырезы всегда удаляли вещество,
можно вычитать инструменты по очереди либо сначала объединить их.

Рисунок вычисляет границы прямоугольников на странице. Все 101 положение
ползунка сверены с объёмами, которые возвращает `Solid.volume`.
[Операция над контурами](https://github.com/mirmik/termin/blob/master/engine/termin-csg/python/termin/csg/cad.py)
видна в `Contour.__sub__`, а правило заполнения и разность тел —
в [реализации CSG](https://github.com/mirmik/termin/blob/master/engine/termin-csg/src/csg.cpp).
