# Два метра за ноль секунд

Два одинаковых катера идут со скоростью четыре метра в секунду.
От старта прошла ровно секунда. «Север» прошёл положенные четыре
метра, а «Юг» только два.

Оставим всё как есть и передадим движку **0 с**.

<link rel="stylesheet" href="cutters.css">
<div class="cutters">
<svg viewBox="0 0 760 348" role="img" aria-labelledby="launch-label" xmlns="http://www.w3.org/2000/svg">
<title id="launch-label">Замер пути от носа судна. Катер «Север» прошёл 4 м, «Юг» прошёл 2 м и ещё 2 м отложено.</title>
<defs>
<linearGradient id="launch-sky" x2="0" y2="1">
<stop stop-color="#6f9eae"/><stop offset="1" stop-color="#ffce91"/>
</linearGradient>
<linearGradient id="launch-harbour" x2="0" y2="1">
<stop stop-color="#4f838b"/><stop offset="0.5" stop-color="#174856"/><stop offset="1" stop-color="#103645"/>
</linearGradient>
<pattern id="launch-ripples" width="117" height="43" patternUnits="userSpaceOnUse">
<path d="M2 5h18m2 0h8M64 9h43M18 29h30m28 6h12M54 21h7" fill="none" stroke="#adecdb" stroke-width="1.6" opacity=".19"/>
</pattern>
<g id="launch-crane" stroke="currentColor" fill="none" stroke-linejoin="round">
<path stroke-width="4" d="M0 0L7-38H12L19 0M3-20H16M4-24L14-34M6-33L14-23M9-40L-1-57L-16-29L9-40L50-67L-1-57"/>
<path stroke-width="1.8" d="M2-27L48-61L50-67M42-61V-36h3M-14-35L50-67"/>
<path stroke-width="6" d="M-17-31l8-1"/>
</g>
<g id="launch-bridge" stroke-width="2.6" stroke="#27505a" fill="none">
<path d="M0 0Q52-58 126 0M0 0H126M15 0V-12M28 0V-20M42 0V-26M56 0V-29M70 0V-28M84 0V-24M98 0V-18M112 0V-10"/>
</g>
<g id="launch-cutter">
<path d="M-164 4l46-3 8-5 11 2 9-6 10 14h35l-25 3-10-2-26 3-4-3-15 2-4-2Z" fill="#c1ece6" opacity=".8"/>
<path d="M-142 12h26m6 0h20M-115-8l13 3M-122-5l7-1" stroke="#c1ece6" stroke-width="2" fill="none"/>
<path d="M-108-17h69l37-5L-15 2H-95Z" fill="#0c2530" stroke="#0c2530" stroke-width="4" stroke-linejoin="round"/>
<path d="M-109-17H-39L0-23L-6-10L-46-7H-102Z" fill="currentColor"/>
<path fill="#fff1c8" d="M-94-17V-25H-73L-70-39H-42L-38-25H-29L-20-17Z"/>
<path stroke="#102c3b" fill="none" stroke-width="2" d="M-30-18V-28H-8V-22M-23-18V-28M-14-20V-28M-100-17V-36M-58-42V-62M-65-54h14"/>
<path fill="currentColor" d="M-58-62v9l-22-5ZM-100-35v9l-16-5Z"/>
<path d="M-74-41H-39M-80-27v-10" fill="none" stroke="#152e38" stroke-width="5"/>
<path fill="#204958" d="M-67-36h5v8h-5zM-59-36h6v8h-6zM-50-36h6l2 8h-8Z"/>
<path stroke="#fffbce" stroke-width="2" fill="none" d="M-110-17H-39L1-23"/>
<g stroke="#0e2732" stroke-width="3.6" fill="#476e7a">
<circle cx="-91" cy="-12" r="5"/><circle cx="-64" cy="-12" r="5"/><circle cx="-37" cy="-12" r="5"/>
</g>
<circle cx="-84" cy="-22" r="5" stroke="#ea714b" stroke-width="3" fill="none"/>
<path d="M-102 5l52 0 26-2 17 2-21 1-27 4-23-2Z" fill="currentColor" opacity=".72"/>
<path d="M-107 3H-24M-24 0Q-12-9 5-6M-57 13h22" stroke="#d0f0d9" stroke-width="1.6" fill="none"/>
</g>
</defs>
<path fill="url(#launch-sky)" d="M0 0H760V117H0Z"/>
<circle cx="556" cy="68" r="39" fill="#fff4b6"/>
<path fill="#fff5c3" opacity=".52" d="M276 26h124l-63-4h-29ZM386 36h93l-14-3h-48ZM66 22h159l-47-5h-66ZM456 69h136l-33-4H490ZM642 18h88l-65-3Z"/>
<path fill="#768e91" d="M0 84l72-21 95 26 45-14 40 2 77-20 41 16 31-4 49 15 34-4 65 15 123-28 48 10 40-7v56H0Z"/>
<path fill="#41636b" d="M0 79h85V58l25 9V58l24 9V58l24 9V58l24 9v23h24V77h28v13h10V79h47v16h47v-8h6v8h43v-9h42v8h15v-9h23v10h25v-3h15v17H0ZM600 99l41-7v-8h62V68h8v16h29v-7h20v34H591Z"/>
<g fill="none" stroke="#fdd897" stroke-width="3.5" stroke-dasharray="5 7"><path d="M87 73h92M90 81h84M213 84h18M252 87h30M390 92h25M651 90h67"/></g>
<use href="#launch-crane" transform="translate(255 100) scale(1.05)" color="#1e4551"/>
<use href="#launch-crane" transform="translate(328 100) scale(.8)" color="#305765"/>
<use href="#launch-bridge" transform="translate(348 99) scale(1.4 1)"/>
<path fill="#223f4c" d="M0 100H493l6 8H0ZM511 96h78l-8 9h-59ZM522 95V84h22V78h6V95ZM619 101l20-6 76-2 45-9v25H600Z"/>
<g transform="translate(680 99)">
<path d="M-15 0l6-55H9l6 55Z" fill="#f3e4bc"/>
<path d="M-12-27H12L10-44H-10ZM-15-5H15l-1-11H-14Z" fill="#c35138"/>
<path fill="#143543" d="M-14-53h28v-5h-4v-13h4L0-81l-14 10h4v13h-4Z"/>
<path d="M-7-68H7v9H-7Z" fill="#fff88b"/>
<path d="M0-80v-8" stroke="#193d4a" stroke-width="2"/>
</g>
<path stroke="#244954" fill="none" stroke-width="2" stroke-linecap="round" d="M39 32q6 0 9 5q2-6 9-6M69 43q4-2 8 3q2-4 6-4M443 30q6-1 10 4q2-5 10-6M399 53q6-2 9 3q4-5 8-4"/>
<path fill="url(#launch-harbour)" d="M0 106H760V348H0Z"/>
<path fill="#ffdf91" opacity=".56" d="M498 106h95l-10 4h-65l12 5h71l-28 4H506l25 3h47l-16 5h-50l16 5h73l-42 5h-33l18 6h33l-19 4h-46l14 5h54l-14 3h-37l5 8h37l-21 5h-37l37 4h15l-21 3h-25l21 8h21l-34 4h8l18 8h-42l30 5h11l-20 5-24-5-7-16-10-8-10-11 13-7-22-9 17-11-18-9 19-9Z"/>
<path fill="url(#launch-ripples)" d="M0 106H760V348H0Z"/>
<g stroke="#b3d9d4" fill="none">
<path d="M120 210H728" stroke-width="1.2" opacity=".58"/>
<path d="M120 111V333M272 111V333M424 111V333M576 111V333M728 111V333" stroke-dasharray="1 6" stroke-linecap="round" opacity=".67" stroke-width="1.8"/>
<path d="M120 211v-11m38 11v-6m38 6v-6m38 6v-6m38 6v-11m38 11v-6m38 6v-6m38 6v-6m38 6v-11m38 11v-6m38 6v-6m38 6v-6m38 6v-11m38 11v-6m38 6v-6m38 6v-6m38 6v-11" stroke-width="2"/>
</g>
<g fill="#e1f4eb" stroke="#1b4856" stroke-width="4" paint-order="stroke" font-size="21" font-family="sans-serif" font-weight="600" text-anchor="middle">
<text x="120" y="235">0 м</text><text x="272" y="235">4</text><text x="424" y="235">8</text><text x="576" y="235">12</text><text x="728" y="235">16</text>
</g>
<g id="launch-north" transform="translate(272 182)" color="#ff9546">
<use href="#launch-cutter"/><path d="M0-19V24" stroke="currentColor" stroke-width="2.5"/><circle cy="25" r="5" fill="currentColor" stroke="#14323d" stroke-width="2"/>
</g>
<g id="launch-rest" stroke="#ffdc98" stroke-width="3" fill="none"><path d="M196 265H272" stroke-dasharray="6 4"/><path d="M272 260v10"/></g>
<g id="launch-south" transform="translate(196 314)" color="#43e7da">
<use href="#launch-cutter"/><path d="M0-45V-23" stroke="currentColor" stroke-width="2.5"/><circle cy="-49" r="5" fill="currentColor" stroke="#14323d" stroke-width="2"/>
</g>
</svg>
<div class="cut-table" aria-live="polite">
<span>Катер</span><span>Шагов</span><span>update, с</span><span>Путь, м</span><span>Остаток, с</span>
<strong class="cut-north">Север</strong><strong class="cut-north">64</strong><strong class="cut-north">1</strong><strong class="cut-north">4</strong><strong class="cut-north">0</strong>
<strong class="cut-south">Юг</strong><strong class="cut-south">1024</strong><strong class="cut-south">1</strong><strong class="cut-south">2</strong><strong class="cut-south">0,5</strong>
</div>
<div class="cut-buttons" hidden>
<div class="cut-pick"><label for="cut-mode">Следующий кадр «Юга»</label>
<select id="cut-mode">
<option value="play">PLAY · ×1</option>
<option value="paused">PLAY · ×0</option>
<option value="stop">STOP · ×0</option>
<option value="inactive">INACTIVE</option>
</select></div>
<div class="cut-pick"><span id="cut-status"></span>
<div class="cut-line" role="group" aria-label="Передать движку интервал в секундах">
<button type="button" data-dt="0">0 с</button>
<button type="button" data-dt="0.25">0,25 с</button>
<button type="button" data-dt="1">1 с</button>
</div></div>
<button type="button" id="cut-reset">Сначала</button>
</div>
</div>
<script src="cutters.js" defer></script>

Теперь носы снова вровень. Два недостающих метра «Юг» прошёл, пока
стояли часы. На рисунке пунктиром отложено расстояние, которое
катер успеет пройти за уже полученное, но ещё не отработанное время.

## Две сцены в одном кадре

На рисунке совмещены два вида сбоку. В каждом своя сцена и ровно
одна сущность. Обе сцены принадлежат одному [`SceneManager`](../../engine/scene-manager.md)
и обе запущены в `PLAY`. Координату X меняет один и тот же компонент
Python. Его работа в `fixed_update` сводится к прибавлению
`4 · h` к координате. Сопротивления, течения и задержки запуска
у этих двигателей нет.

Меняется одна настройка сцены. У «Севера» `fixed_timestep` равен
1/64 секунды, у «Юга» — 1/2048. Обе дроби точно представимы в двоичной
записи. В первом кадре «Север» сделал 64 шага. «Югу» потребовалось бы
2048. [Ядро сцены](https://github.com/mirmik/termin/blob/master/engine/termin-scene/src/tc_scene.c)
за одно обновление выполняет не более 1024. Для «Юга» это полсекунды
хода. Остальное время лежит в `scene.accumulated_time`.

Накопитель представляет собой запас **секунд**. Внутри кадра он
пополняется перед фиксированными шагами. Перед каждым вызовом
компонента из него вычитается `h`. На следующем кадре к оставшимся
полсекунды прибавился ноль. Этого по-прежнему хватило на 1024 шага.

`update` у обоих двигателей к тому моменту был вызван ровно два раза.
Сначала с единицей, затем с нулём. Показания `update` в таблице относятся
к последнему кадру, как и число фиксированных шагов. Путь и остаток —
к моменту его завершения.

## Четыре способа не давать нового времени

Если вернуться к старту кнопкой **Сначала** и ещё раз передать
одну секунду, у «Юга» вновь останутся полсекунды. Теперь можно
поменять его режим перед следующим кадром. Верхний катер по-прежнему
в `PLAY` с единичным масштабом.

| Режим «Юга» при вызове `engine.tick(0)` | `fixed_update` | `update` | Остаток |
| --- | ---: | --- | ---: |
| `PLAY`, масштаб 1 | 1024 | Вызван с нулём | 0 с |
| `PLAY`, масштаб 0 | 0 | Вызван с нулём | 0,5 с |
| `STOP`, масштаб 0 | 1024 | Вызван с нулём | 0 с |
| `INACTIVE` | 0 | Вызова нет | 0,5 с |

В `PLAY` с масштабом 0 приостановлен сам разбор накопленного времени.
В `INACTIVE` менеджер вовсе пропускает обновление сцены. При переходе
обратно в `PLAY` с масштабом 1 неизрасходованные полсекунды снова
доступны в обоих случаях. Чтобы их отбросить явно, у сцены есть
`reset_accumulated_time()`.

Особенно интересен `STOP`. Этот режим [оставляет работать](https://mirmik.github.io/termin/termin-scene/lifecycle/)
компоненты с `active_in_editor = True`. Так устроен и наш двигатель.
Редакторская ветвь использует масштаб 1 даже при нулевом значении
`scene.time_scale`. Если вместо нуля передать ещё четверть секунды,
«Юг» израсходует полсекунды из трёх четвертей и останется с четвертью
в запасе. Если убрать у двигателя `active_in_editor`, часы сцены
по-прежнему израсходуют это время, а катер останется на месте.

## Откуда берутся числа

[Короткая программа](cutters/boats.py) создаёт обе сцены в
[`EngineCore`](../../engine/loop.md) и передвигает две настоящие
сущности. Она печатает для каждого катера число фиксированных шагов,
интервал в `update` или `None`, координату носа и неистраченное время.

```bash
sdk/bin/termin_python docs/districts/engine/cutters/boats.py
```

В программе между двумя кадрами из начала статьи сделан ещё один
вызов с нулевым масштабом у «Юга».

```text
[(64, 1.0, 4.0, 0.0), (1024, 1.0, 2.0, 0.5)]
[(0, 0.0, 4.0, 0.0), (0, 0.0, 2.0, 0.5)]
[(0, 0.0, 4.0, 0.0), (1024, 0.0, 4.0, 0.0)]
```

В первой строке журнала с `deferred fixed updates` указано,
сколько времени осталось после достижения предела. Сам предел
`TC_SCENE_MAX_FIXED_STEPS_PER_UPDATE` объявлен в
[интерфейсе C](https://github.com/mirmik/termin/blob/master/engine/termin-scene/include/core/tc_scene.h).

[Рисунок](cutters/cutters.js) воспроизводит арифметику этих двух
накопителей для интервалов 0, ¼ и 1 с. Четыре секунды хода и длина
мерной линии в 16 м выбраны для рисунка. К пределам [часов сцены](https://mirmik.github.io/termin/termin-scene/architecture/)
они отношения не имеют. Для сравнения, у [плеера без окна](../../engine/clock.md)
есть ещё и собственный счётчик завершённых кадров.
