# Два желания одного шарнира

Рычаг длиной в метр стоит под углом 45°. Хотим, чтобы его конец
двигался со скоростью метр в секунду вправо и метр в секунду вверх.
При одинаковой важности обеих просьб решатель оставляет рычаг
неподвижным. Если попросить сначала выполнить первую, конец движется
вправо и **вниз**. В обоих случаях расчёт успешен.

<link rel="stylesheet" href="../model.css">
<div id="termin-priority" class="termin-model" hidden>
<svg viewBox="0 0 434 414" role="img" aria-label="Шарнир на плоскости XY, запрошенная и достижимая скорости точки на конце рычага">
<defs>
<pattern id="joint-grid" width="32.5" height="32.5" x="166" y="220" patternUnits="userSpaceOnUse">
<path d="M32.5 0H0V32.5" stroke="#a8d7e2" fill="none" stroke-opacity=".15"/>
</pattern>
<marker id="joint-want" markerWidth="12" markerHeight="11" refX="10" refY="5.5" orient="auto" markerUnits="userSpaceOnUse"><path d="M0 0L12 5.5L0 11Z" fill="#ffbc7b"/></marker>
<marker id="joint-get" markerWidth="12" markerHeight="11" refX="10" refY="5.5" orient="auto" markerUnits="userSpaceOnUse"><path d="M0 0L12 5.5L0 11Z" fill="#7cf2cf"/></marker>
</defs>
<rect width="434" height="414" rx="8" fill="#172736"/>
<rect width="434" height="414" rx="8" fill="url(#joint-grid)"/>
<g fill="none">
<path d="M20 220H412L405 214M412 220L405 226M166 353V20L160 27M166 20L172 27" stroke="#698497" stroke-width="1.5"/>
<path d="M166 90A130 130 0 0 1 296 220" stroke="#c3d4df" opacity=".8" stroke-dasharray="4 5" stroke-width="1.5"/>
<path id="joint-sector" fill="#a2c6fc18" stroke="#aac3db" stroke-width="1.6"/>
<path id="joint-arm" stroke="#bacedc" stroke-width="13" stroke-linecap="round"/>
<circle cx="166" cy="220" r="13" fill="#182634" stroke="#bacedc" stroke-width="4"/>
<circle cx="166" cy="220" r="3" fill="#bacedc"/>
<path id="joint-reach" stroke="#577688" stroke-width="8" stroke-linecap="round"/>
<path id="joint-edge" stroke="#deecf2" stroke-width="2.4" stroke-linecap="round"/>
<g id="joint-vectors">
<path id="joint-error" stroke="#91afc0" stroke-dasharray="3 5" stroke-width="1.7"/>
<path d="M0 0L66 -66" stroke="#ffbc7b" stroke-width="3.3" marker-end="url(#joint-want)"/>
<path id="joint-actual" stroke="#7cf2cf" stroke-width="4.3"/>
<circle r="6.3" id="joint-tip" fill="#12242d" stroke="#f1f8fb" stroke-width="2.5"/>
</g>
</g>
<g font-size="17" fill="#d2e6ef">
<text x="400" y="247">X</text><text x="141" y="30">Y</text>
<text x="42" y="380" fill="#ffbc7b">Запрос</text><text x="167" y="380" fill="#7cf2cf">Ответ</text>
<text x="281" y="380">Пределы</text>
</g>
<path d="M20 375H34" stroke="#ffbc7b" stroke-width="4"/>
<path d="M145 375H159" stroke="#7cf2cf" stroke-width="4"/>
<path d="M259 375H273" stroke="#6689a0" stroke-width="7" stroke-linecap="round"/>
</svg>
<div class="model-controls">
<label for="joint-angle">Угол <strong id="joint-degrees"></strong></label>
<input id="joint-angle" type="range" min="0" max="90" value="45">
<div class="model-row" aria-label="Угол рычага" role="group">
<button type="button" data-degree="0">0°</button>
<button type="button" data-degree="45">45°</button>
<button type="button" data-degree="90">90°</button>
</div>
<label for="joint-mode">Как выбирать скорость</label>
<select id="joint-mode">
<option value="equal">Поровну между X и Y</option>
<option value="heavy">Вес X втрое больше</option>
<option value="firstX" selected>Сначала X, затем Y</option>
<option value="firstY">Сначала Y, затем X</option>
</select>
<div>Предел скорости, рад/с</div>
<div class="model-row" role="group" aria-label="Максимальная угловая скорость в радианах в секунду">
<button type="button" data-cap="0.6">0,6</button>
<button type="button" data-cap="1">1</button>
<button type="button" data-cap="1.5">1,5</button>
<button type="button" data-cap="2" aria-pressed="true">2</button>
</div>
<div class="model-values" aria-live="polite">
<div>Поворот <strong id="joint-speed"></strong></div>
<div>По X <strong id="joint-x"></strong></div>
<div>По Y <strong id="joint-y"></strong></div>
</div>
</div>
</div>
<script src="priority.js" defer></script>

Пунктирная дуга показывает, где может находиться точка. Серый отрезок
касательной — какие скорости она может иметь сейчас. Длина отрезка
меняется с ограничением скорости шарнира. Цветные стрелки — скорости
в один момент времени. Они не показывают, где окажется рычаг через
секунду. Если зелёной стрелки нет, ответ равен нулю или близок к нему.

## Одно число на два направления

Пусть угол рычага равен `q`, угловая скорость равна `ω`. Из
[Якобиана точки](articulation.md) следуют две строки одного уравнения.

```text
vₓ = −sin(q) · ω
vᵧ =  cos(q) · ω
```

При 45° обе скорости равны по модулю и противоположны по знаку.
Записав одну из них как `u`, другую приходится записать как `−u`.
Квадрат ошибки по двум осям равен
`(u − 1)² + (−u − 1)² = 2u² + 2`. Самое выгодное значение `u`
действительно ноль. Оранжевая стрелка направлена вдоль рычага,
а он не может удлиняться.

## Вес и приоритет

В пределах одного уровня решатель минимизирует взвешенную сумму
квадратов ошибок. Увеличение веса X втрое меняет баланс, и теперь
оптимально значение `u = 0,5`. Чем важнее X, тем большей ошибкой
по Y можно за него заплатить.

При разных приоритетах старший уровень выбирает своё лучшее решение.
Младший распоряжается только той свободой, которая осталась после
этого выбора. Ниже — четыре ответа для одного и того же угла 45°
с пределом 2 рад/с.

| Задачи | Скорость шарнира, рад/с | По X, м/с | По Y, м/с |
| --- | ---: | ---: | ---: |
| Равные веса, один уровень | 0 | 0 | 0 |
| У X втрое больший вес | −0,707 | 0,5 | −0,5 |
| X имеет старший приоритет | −1,414 | 1 | −1 |
| Y имеет старший приоритет | 1,414 | −1 | 1 |

Предел 0,6 рад/с оставит от последней строки всего `−0,424`
и `+0,424` м/с. Допустимая скорость здесь задана жёстким ограничением.
Наилучшая достижимая скорость по Y уменьшилась, а у младшего
уровня по-прежнему нет свободы улучшить результат по X.

## Зачем смотреть на ноль градусов

В положении 0° запрос на движение по X невыполним при любой скорости.
Если это старшая задача, она одинаково недовольна всеми допустимыми
решениями. Выдаётся редкий случай, когда у младшей задачи остаётся
весь выбор. Ей достаточно `ω = 1` рад/с, чтобы получить метр в секунду
по Y. В положении 90° роли осей меняются.

При угле 1° задача по X уже различает направления движения. Она может
улучшить результат совсем немного, развернув рычаг по часовой стрелке
с предельной скоростью. Для жёсткой иерархии этого достаточно, чтобы
лишить Y всякого выбора. Отсюда скачок ответа при переходе от 0° к 1°.

## Тот же расчёт в Termin

У [`ArticulationComponent`](frames.md) в этом опыте одно звено
с `RotatorComponent` и осью Z. Точка находится на локальной оси X.
Чем меньше число `priority`, тем раньше решается задача.

```python
from termin.robotics import (
    JointVelocityLimitConstraint3D, PointVelocityTask3D, VelocityHqpController3D,
)

controller = VelocityHqpController3D(model)
tip = (1.0, 0.0, 0.0)
request = (1.0, 1.0, 0.0)
tasks = [
    JointVelocityLimitConstraint3D([], [-2.0], [2.0]),
    PointVelocityTask3D(0, tip, request, priority=0, diagonal_weight=[1, 0, 0]),
    PointVelocityTask3D(0, tip, request, priority=1, diagonal_weight=[0, 1, 0]),
]
result = controller.solve(tasks, time_step=0.01)
if not result.ok:
    raise RuntimeError((result.diagnostic, result.failed_task_name))
_, J = model.point_kinematics(0, tip)
print(result.generalized_velocity, J @ result.generalized_velocity)
```

У `level_task_residual_l2` на этом примере есть неожиданное свойство.
При 45° он равен примерно `[2, 2]`, хотя старшая задача выполнила
своё требование в точности. В диагностику входит **полный** вектор
ошибки каждой задачи, даже его строки нулевого веса. На первом
уровне этот вектор равен `(0, −2, 0)`. Для оценки успеха по одной
оси нужно смотреть именно на её строку.

Рисунок вычисляет ответ по приведённым уравнениям. Все положения
сверены с `VelocityHqpController3D`. Как устроены [уровни и
ограничения](tasks.md) и как из их результата получается
[движение манипулятора](tracking.md), разобрано отдельно.
