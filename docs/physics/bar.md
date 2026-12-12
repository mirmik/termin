# Почему левый торец поехал назад

Однородный брусок лежит вдоль оси X, от 0 до 4. Его толкнули в
направлении +Y за правый торец. Центр масс пошёл вперёд. Начало
координат модели, которое конструктор поместил на левом торце,
в первое мгновение поехало **назад**.

На рисунке можно выбрать место толчка и время после него. Стрелка
отмечает точку приложения импульса в начальный момент. Сплошные линии
показывают уже пройденный путь, пунктиром намечено продолжение
до конца второй секунды. Вид сверху, ось Z направлена к читателю.

<link rel="stylesheet" href="bar.css">
<div id="termin-bar" hidden>
<svg viewBox="0 0 430 432" role="img" aria-label="Брусок в плоскости XY. Две траектории показывают движение центра и левого торца.">
<defs>
<pattern id="bar-grid" x="35" y="13" width="60" height="60" patternUnits="userSpaceOnUse">
<path d="M60 0H0V60" fill="none" stroke="#90b5c3" stroke-opacity=".33" stroke-width="1.5"/>
<path d="M30 0V60M0 30H60" fill="none" stroke="#90b5c3" stroke-opacity=".13"/>
</pattern>
</defs>
<rect width="430" height="432" rx="8" fill="#132c35"/>
<rect width="430" height="432" rx="8" fill="url(#bar-grid)"/>
<g fill="none" stroke="#8bb0bb" stroke-width="1.3">
<path d="M15 313H413M405 308L413 313L405 318M95 413V19L90 27M95 19L100 27"/>
<rect x="95" y="283" width="240" height="60" rx="2" stroke-dasharray="6 6" stroke-width="2"/>
</g>
<g fill="#cde3e7" font-size="16">
<text x="390" y="339">X</text><text x="70" y="31">Y</text>
<text x="88" y="366">0</text><text x="207" y="366">2</text><text x="330" y="366">4</text>
</g>
<g fill="none" stroke-width="2.4" stroke-linecap="round">
<path d="M215 313V143" stroke="#83e5cf" stroke-dasharray="3 7" opacity=".8"/>
<path id="bar-trail" stroke="#f8a6ac" stroke-dasharray="3 7" opacity=".8"/>
</g>
<g id="bar-body">
<rect x="-120" y="-30" width="240" height="60" rx="2" fill="#e1ae6e" stroke="#ffd19e" stroke-width="2"/>
<path d="M-112 -23H112M-112 -17H-46M-112 14H-51M-31 14H112M30 -17H112M-58 20H112" stroke="#845734" stroke-width="1.5" opacity=".55"/>
<path d="M-119 0H119" stroke="#674222" stroke-width="1.6" stroke-dasharray="6 5" opacity=".7"/>
</g>
<g fill="none" stroke-width="3.3" stroke-linecap="round">
<path id="bar-center-path" stroke="#83e5cf"/>
<path id="bar-origin-path" stroke="#ff9da5"/>
</g>
<g id="bar-push" stroke="#ffe0a6" stroke-width="3.5" stroke-linejoin="round">
<path d="M0 0V-75M-8 -64L0 -76L8 -64" fill="none"/>
<circle r="4" fill="#132c35"/>
</g>
<g id="bar-center">
<circle r="9" stroke="#0f3036" stroke-width="2" fill="#83e5cf"/>
<path d="M-5 0H5M0 -5V5" stroke="#132c35" stroke-width="2"/>
</g>
<circle id="bar-origin" r="8" fill="#ff9da5" stroke="#522736" stroke-width="2.5"/>
</svg>
<form autocomplete="off">
<label for="bar-x">Место толчка · X = <output id="bar-x-n" for="bar-x"></output></label>
<input id="bar-x" min="0" max="4" step="0.1" type="range" value="4">
<div class="bar-buttons">
<button value="0" type="button">Слева</button>
<button value="2" type="button">В центре</button>
<button value="4" type="button">Справа</button>
</div>
<label for="bar-time">Время · <output id="bar-t-n" for="bar-time"></output> с</label>
<input id="bar-time" min="0" max="120" step="1" type="range" value="15">
<button type="button" id="bar-play">Показать движение</button>
<div class="bar-point"><span class="bar-green">⊕</span> Центр масс</div>
<output class="bar-readout" id="bar-coords-c"></output>
<div class="bar-point"><span class="bar-pink">●</span> Начало координат</div>
<output class="bar-readout" id="bar-coords-o"></output>
<output class="bar-speed" id="bar-speed"></output>
<div class="bar-point">Угловая скорость</div>
<output id="bar-spin" class="bar-readout"></output>
</form>
</div>
<script src="bar.js" defer></script>

## Как прочитать движение

Масса бруска 12, размеры 4 × 1 × 1. Внешних сил, тяжести и
сопротивления нет. Каждый раз брусок получает один и тот же импульс
`J = (0, 17, 0)`. Скорость центра масс во всех опытах одинакова
и равна 17/12 вдоль Y. Прямая, по которой движется центр, тоже
остаётся на месте.

А вот угловой импульс зависит от плеча. Вокруг Z момент инерции
равен `12 · (4² + 1²) / 12 = 17`. Для точки приложения с координатой
`x` плечо равно `x − 2`. Угловой импульс `17 · (x − 2)`, а угловая
скорость в радианах в секунду численно равна `x − 2`. Поэтому при
толчке в середину брусок вообще не поворачивается.

У левого торца в первый момент скорость вдоль Y складывается из
переноса и вращения. Она равна `17/12 − 2 · (x − 2)`.

| Место толчка | Угловая скорость | Начальная скорость левого торца по Y |
| --- | --- | --- |
| Слева, X = 0 | −2 | +5,417 |
| По центру, X = 2 | 0 | +1,417 |
| X = 2,7 | +0,7 | +0,017 |
| Справа, X = 4 | +2 | −2,583 |

Ровно при X = 2 + 17/24 начальная скорость торца равна нулю.
Шарнира там нет. Мгновение спустя брусок повернётся и направление
касательной изменится. Торец уйдёт с места.

## Два положения в API

В [`RigidBody`](body.md) мировое положение центра масс возвращают
`position()` и `pose.lin`. Положение начала исходной модели возвращает
`shape_pose().lin`. Для нашей геометрии центр масс смещён от этого
начала на две единицы вдоль локальной X. После поворота смещение
надо повернуть вместе с телом, прежде чем вычитать из мировой
координаты центра.

```python
from termin.colliders import BoxCollider
from termin.geombase import GeneralPose3, Vec3
from termin.physics import RigidBody, compute_mass_properties

box = BoxCollider.from_size(Vec3(4, 1, 1), GeneralPose3(lin=Vec3(2, 0, 0)))
props = compute_mass_properties(box, Vec3(1, 1, 1), mass=12)
body = RigidBody.create_with_mass_properties(props)
body.linear_damping = 0
body.angular_damping = 0
body.apply_impulse_at_point(Vec3(0, 17, 0), Vec3(4, 0, 0))
body.integrate_forces(0.25, Vec3(0, 0, 0))
body.integrate_positions(0.25)
print(body.position())
print(body.shape_pose().lin)
```

За первую четверть секунды брусок повернулся на 0,5 радиана.
Вызовы напечатают две разные точки.

```text
Vec3(2.000000, 0.354167, 0.000000)
Vec3(0.244835, -0.604684, 0.000000)
```

На рисунке показано решение для свободного движения в плоскости.
Оно совпадает с шагами `RigidBody` по 1/60 секунды, поскольку скорость
центра и угловая скорость вокруг главной оси здесь постоянны.
Скорость в произвольной мировой точке даёт `point_velocity(p)`.

Если вместо `shape_pose()` передать сущности `pose`, началом
модели станет центр масс. Тогда и прикреплённая к модели форма
переедет ещё на две единицы. В [игровой сцене](scene.md) обратное
преобразование выполняет `RigidBodyComponent`.
