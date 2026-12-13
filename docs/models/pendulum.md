# Один маятник, две траектории

На пятидесятой секунде между концами двух маятников чуть больше
пяти метров. Мы дважды запустили одну и ту же сцену. Массы, длины,
углы и начальные скорости одинаковы. У обоих маятников энергия
отличается от начальной меньше чем на тысячную джоуля. Различается
длительность шага.

<link rel="stylesheet" href="../model.css">
<div id="termin-pendulum" class="termin-model" hidden>
<svg viewBox="0 0 448 440" role="img" aria-label="Два положения маятника в плоскости XZ, следы концов звеньев и график расстояния между концами за две минуты">
<defs>
<pattern id="pend-grid" width="34" height="34" x="224" y="94" patternUnits="userSpaceOnUse">
<path d="M34 0H0V34" stroke="#abd3e7" fill="none" stroke-opacity=".16"/>
</pattern>
</defs>
<rect width="448" height="440" rx="8" fill="#172736"/>
<rect width="448" height="318" rx="8" fill="url(#pend-grid)"/>
<g fill="none">
<path d="M224 16V302M13 94H435M15 33H49M15 28V38M49 28V38" stroke="#69899c" stroke-width="1.5"/>
<circle cx="224" cy="94" r="102" stroke="#bbd4e4" stroke-opacity=".35" stroke-dasharray="3 5"/>
<g stroke="#ffbc7b">
<polyline id="pend-a-tail" stroke-opacity=".6" stroke-width="2.5"/>
<path id="pend-a-rod" stroke-width="8.5" stroke-linecap="round" stroke-linejoin="round"/>
<circle id="pend-a-joint" r="7" stroke-width="3" fill="#182939"/>
<circle id="pend-a-end" r="7" fill="#ffbc7b"/>
</g>
<g stroke="#7cf2cf">
<polyline id="pend-b-tail" stroke-opacity=".7" stroke-width="2.5"/>
<path id="pend-b-rod" stroke-width="4" stroke-linecap="round" stroke-linejoin="round"/>
<circle id="pend-b-joint" r="5" stroke-width="2.5" fill="#182939"/>
<circle id="pend-b-end" r="5" fill="#7cf2cf"/>
</g>
<circle cx="224" cy="94" r="9" stroke="#dce8f1" stroke-width="3" fill="#16293a"/>
<path id="pend-ruler" stroke="#f1f5fb" stroke-width="2" stroke-dasharray="5 5"/>
<path d="M23 351H425M23 381H425M23 411H425" stroke="#6b879b" stroke-opacity=".55"/>
<polyline id="pend-graph" stroke="#b1d1ef" stroke-width="1.1"/>
<path id="pend-cursor" stroke="#ffbc7b" stroke-width="2"/>
<circle id="pend-spot" r="4.3" stroke="#182939" fill="#ffbc7b"/>
</g>
<g fill="#e1eff8" font-size="15">
<text x="16" y="54">1 м</text>
<text x="23" y="335">Расстояние между концами</text>
<text x="425" y="335" text-anchor="end">10 м</text>
<text x="23" y="430">0 с</text>
<text x="224" y="430" text-anchor="middle">60 с</text>
<text x="425" y="430" text-anchor="end">120 с</text>
</g>
</svg>
<div class="model-controls">
<label for="pend-pair">Длительность шага</label>
<select id="pend-pair">
<option value="100-200" selected>10 мс и 5 мс</option>
<option value="200-400">5 мс и 2,5 мс</option>
<option value="100-400">10 мс и 2,5 мс</option>
</select>
<label for="pend-frame">Время <strong id="pend-time"></strong></label>
<input id="pend-frame" type="range" min="0" max="3000" value="1250">
<div class="model-row" role="group" aria-label="Выбрать момент в записи">
<button type="button" data-second="0">0 с</button>
<button type="button" data-second="20">20 с</button>
<button type="button" data-second="50">50 с</button>
<button type="button" data-second="120">120 с</button>
</div>
<div class="model-row"><button type="button" id="pend-play" class="model-play">Пуск</button></div>
<div class="model-values" id="pend-numbers" aria-live="polite">
<div>Между концами <strong id="pend-distance"></strong></div>
<p class="model-readings">Изменение энергии</p>
<div class="model-a"><span id="pend-a-step"></span><span id="pend-a-energy"></span></div>
<div class="model-b"><span id="pend-b-step"></span><span id="pend-b-energy"></span></div>
</div>
</div>
</div>
<script src="recordings.js" defer></script>
<script src="pendulum.js" defer></script>

Цветом обозначен опыт. У каждого маятника два звена длиной по три
метра. Тонкий след оставляет свободный конец за последние 0,64 с.
Внизу показано расстояние между концами на всём интервале записи.
Линии сетки на графике проведены через пять метров.

## Что увидит наблюдатель

В начальный момент виден один маятник. Через двадцать секунд
картина на глаз всё ещё та же. Чтобы заметить расхождение, нужна
линейка с миллиметровыми делениями. Ещё через двадцать секунд
расхождение заметно и без линейки.

| Время | Между расчётами с шагом 10 и 5 мс | Между расчётами с шагом 5 и 2,5 мс |
| ---: | ---: | ---: |
| 20 с | 4,71 мм | 1,18 мм |
| 40 с | 15,46 см | 4,42 см |
| 50 с | 5,036 м | 1,979 м |
| 60 с | 7,674 м | 6,689 м |
| 120 с | 7,537 м | 5,440 м |

Расстояния в таблице измерены до округления углов. Рисунок хранит
углы с точностью до микрорадиана и по ним заново находит концы звеньев.
На двадцатой секунде это заметно по последней цифре. В первом столбце
расстояний мы округлили 4,714053 мм до 4,71 мм. На рисунке вы увидите
4,72 мм.

На отметке 50 с свободный конец первого маятника оказался на высоте
6,63 м, выше неподвижной опоры. Второй в тот же момент висит концом
на высоте 2,68 м. Сумма кинетической и потенциальной энергии у каждого
близка к 128,202 Дж. Сколько этой энергии приходится на движение,
сколько на высоту и как она распределена между звеньями, по одной
сумме восстановить невозможно.

## Два угла

В [проекте](https://github.com/mirmik/termin/blob/master/test-projects/fem-double-pendulum/Scenes/Main.scene)
заданы два положения `RotatorComponent`. Верхний шарнир повёрнут
на 71,59° от вертикали вниз. Нижний добавляет **ещё** 59,03° к
повороту верхнего. В мировых осях начальное направление второго
стержня составляет 130,62° с вертикалью вниз. Поэтому его свободный
конец в начале уже выше опоры. Положительные повороты вокруг +Y
уводят стержень из направления −Z в сторону −X.

В [расчётной модели](articulation.md) остаются две координаты,
`q₁` и `q₂`, в радианах. При положении опоры `(0, 0, 5,5)` м
координаты конца получаются сложением двух векторов.

```text
x =     − 3 sin(q₁) − 3 sin(q₁ + q₂)
z = 5,5 − 3 cos(q₁) − 3 cos(q₁ + q₂)
```

Значения ±180° рядом с показанием в файле задают шкалу компонента.
У этого маятника нет `FEMJointLimitComponent`. Второму шарниру
ничто не мешает совершить полный оборот, а в записи угол может
выйти далеко за пределы одного круга.

## Что проверяет энергия

Массы стержней равны 1,5 и 1 кг, приводы и затухание отсутствуют.
Начальные скорости равны нулю. Уже по двум высотам центров масс
можно независимо проверить начальную энергию. При `g = 9,81 м/с²`
получим `9,81 · (1,5 · 5,02628 + 1 · 5,52911) ≈ 128,202 Дж`.

Наибольшее абсолютное отклонение от неё за две минуты составило
0,161 Дж при шаге 10 мс, 0,048 Дж при 5 мс и 0,010 Дж при 2,5 мс.
Это максимумы по **всем принятым шагам**. На рисунке одно показание
в выбранное мгновение, в миллиджоулях.

Для проверки [интегратора](dynamics.md) полезны оба измерения.
На коротких интервалах видно, как при уменьшении шага сближаются
траектории. На длинных малые различия состояний могут успеть вырасти
до размеров самого механизма. Время их заметного расхождения
зависит от начальных условий и численной реализации. Траектория
с наиболее частым шагом здесь тоже результат численного расчёта.

## Откуда взята запись

[Сборщик данных](pendulum/measure.py) запускает проект в
`HeadlessRuntime` в трёх отдельных процессах SDK. В каждом процессе
меняется только `scene.fixed_timestep` в памяти. На шаг приходится
один вызов `run.step(dt)` с тем же интервалом. Программа проверяет
счётчик `successful_steps` и сверяет положение конца по формуле выше
с `point_position` модели. В [записи](pendulum/recordings.js) сохранено
25 отсчётов в секунду, углы округлены до микрорадиана, изменение
энергии — до микроджоуля. Рисунок воспроизводит эти отсчёты.

```bash
sdk/bin/termin_python docs/models/pendulum/measure.py test-projects/fem-double-pendulum recordings.js
```

[Устройство узлов](frames.md) · [Сцена и расчётный мир](world.md) ·
[Как сцена отсчитывает шаги](https://mirmik.github.io/termin/termin-scene/architecture/)
