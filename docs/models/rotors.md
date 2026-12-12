# Откуда взялся момент на втором валу

У двух двигателей общая ось. Первый вращает платформу, второй
поворачивает камеру **относительно платформы**. В начальный момент
всё неподвижно. Первому регулятору задано усилие 40 Н·м, второму
ноль. От второго требуется только гасить относительную скорость.
Уже на первом шаге он просит 0,375 Н·м. Что он успел заметить?

<link rel="stylesheet" href="../model.css">
<link rel="stylesheet" href="rotors.css">
<div class="termin-model" id="termin-rotors" hidden>
<svg viewBox="0 0 442 426" role="img" aria-labelledby="dr-title dr-desc">
<title id="dr-title">Движение двух соосных роторов</title>
<desc id="dr-desc">Схема платформы с камерой и зависимость момента камеры от входного усилия платформы.</desc>
<defs>
<marker id="dr-arr1" markerWidth="6" markerHeight="6" refX="5" refY="3" orient="auto-start-reverse"><path fill="#ffbc7b" d="M0 0L6 3L0 6Z"/></marker>
<marker id="dr-arr2" markerWidth="6" markerHeight="6" refX="5" refY="3" orient="auto-start-reverse"><path fill="#7cf2cf" d="M0 0L6 3L0 6Z"/></marker>
</defs>
<rect width="442" height="426" rx="8" fill="#172736"/>
<g fill="none" stroke="#688497" stroke-width="1.5">
<path d="M74 13V140" stroke-dasharray="3 4"/>
<path d="M21 127H127M33 127l-7 7M51 127l-7 7M69 127l-7 7M87 127l-7 7M105 127l-7 7M123 127l-7 7"/>
<path fill="#30495d" d="M47 125V107H101V125Z"/>
<path fill="#74563e" stroke="#ffbc7b" d="M65 107V97H28V83H120V97H83V107Z"/>
<path fill="#386e69" stroke="#7cf2cf" d="M66 83V67H82V83Z"/>
<path fill="#245753" stroke="#7cf2cf" d="M48 33H91Q96 33 96 38V61Q96 67 91 67H48Q43 67 43 61V38Q43 33 48 33ZM96 43L112 36V64L96 57Z"/>
<path d="M118 50H151M126 90H151"/>
<path id="dr-arrow1" stroke="#ffbc7b" stroke-width="2.7" d="M19 93C3 113 140 113 129 93"/>
<path id="dr-arrow2" stroke="#7cf2cf" stroke-width="2.7" d="M38 52C15 74 134 74 117 52"/>
</g>
<g font-size="17">
<text x="162" y="46" fill="#7cf2cf">Камера</text>
<text x="162" y="86" fill="#ffbc7b">Платформа</text>
<text x="420" y="46" text-anchor="end" fill="#7cf2cf" id="dr-cam"></text>
<text x="420" y="86" text-anchor="end" fill="#ffbc7b" id="dr-desk"></text>
<text x="162" y="120" fill="#b9cede">Моменты приводов, Н·м</text>
</g>
<path d="M13 146H429" stroke="#426170"/>
<g font-size="16" fill="#e1eff8">
<text x="20" y="172">Момент камеры, Н·м</text>
<text x="420" y="172" text-anchor="end" id="dr-boundary" fill="#ffbc7b"></text>
<g fill="#ffbc7b" fill-opacity=".09">
<rect id="dr-sat-minus" x="64" y="190" height="168"/>
<rect id="dr-sat-plus" y="190" height="168"/>
</g>
<path d="M64 190H414M64 232H414M64 316H414M64 358H414M64 190V358M151.5 190V358M326.5 190V358M414 190V358" fill="none" stroke="#66869a" stroke-dasharray="2 4"/>
<path d="M64 274H414M239 190V358" fill="none" stroke="#8ba9bc" stroke-width="1.5"/>
<g text-anchor="end">
<text x="54" y="196" id="dr-top"></text><text x="54" y="279">0</text><text x="54" y="363" id="dr-bottom"></text>
</g>
<g text-anchor="middle">
<text x="64" y="381">−40</text><text x="151.5" y="381">−20</text>
<text x="239" y="381">0</text><text x="326.5" y="381">20</text><text x="414" y="381">40</text>
<text x="227" y="410">Вход первого регулятора, Н·м</text>
</g>
<path id="dr-line" stroke="#7cf2cf" fill="none" stroke-linecap="round" stroke-linejoin="round" stroke-width="4"/>
<path id="dr-guide" stroke="#ffbc7b" stroke-dasharray="5 4" stroke-width="1.6"/>
<circle id="dr-point" r="6.5" fill="#ffbc7b" stroke="#172736" stroke-width="2.5"/>
</g>
</svg>
<div class="model-controls">
<label for="dr-input">Вход 1 <strong class="model-a" id="dr-input-value"></strong></label>
<input type="range" min="-40" max="40" step="0.1" value="40" id="dr-input">
<div class="model-row" role="group" aria-label="Примеры входных усилий, Н·м">
<button type="button" data-dr-input="-40">−40</button>
<button type="button" data-dr-input="0">0</button>
<button type="button" data-dr-input="2">2</button>
<button type="button" data-dr-input="40">40</button>
</div>
<label for="dr-limit">Предел привода 1, Н·м</label>
<select id="dr-limit">
<option value="0.5">0,5</option><option value="1.5" selected>1,5</option>
<option value="5">5</option><option value="20">20</option>
</select>
<label for="dr-gain">Привод 2</label>
<select id="dr-gain">
<option value="8" selected>Гасит скорость</option>
<option value="0">Свободное вращение</option>
</select>
<div class="model-values" aria-live="polite">
<div>Команда 1 <strong class="model-a" id="dr-command"></strong></div>
<div>Момент 1 <strong class="model-a" id="dr-m1"></strong></div>
<div>Момент 2 <strong id="dr-m2"></strong></div>
</div>
<div class="model-values">
<div>Ускорения, рад/с²</div>
<div>Платформа <strong class="model-a" id="dr-a1"></strong></div>
<div>В суставе 2 <strong id="dr-a2"></strong></div>
<div>Камера в мире <strong id="dr-world"></strong></div>
</div>
<button class="dr-reset" type="button" id="dr-reset">Исходные значения</button>
</div>
</div>
<script src="rotors.js" defer></script>

На графике по горизонтали отложено усилие на первом приводе до
поправки за скорость. Закрашены области, где платформа упёрлась
в предел двигателя. Стрелки у валов указывают знак приложенных
моментов. Вторая стрелка показывает момент, действующий на камеру.
На платформу этот же двигатель действует с противоположным знаком.

## Два способа оставить камеру в покое

Платформа поворачивается на угол `q₁`, а камера относительно неё
на `q₂`. В лабораторной системе угол камеры равен `q₁ + q₂`.
Отсюда и двусмысленность слова «неподвижна».

Если дать камере вращаться свободно, при разгоне платформы она
сохранит своё направление в комнате. Поэтому `q₂` начнёт меняться
ровно в противоположную сторону. Такая камера годится для наблюдения
за окном в стене. Чтобы снимать прибор на самой платформе, важнее
неподвижность относительно прибора. Именно относительную скорость
и гасит второй двигатель. В этом опыте у него только обратная связь
по скорости. Удерживать заданный угол он не умеет.

## Что увидит регулятор через 2,5 мс

Считаем платформу и камеру роторами с моментами инерции 0,02
и 0,01 кг·м². Вся система покоится, внешних моментов нет.
Шаг равен 5 мс. Обозначим через `a₁` ускорение платформы, через
`a₂` ускорение камеры **относительно неё**. Оба в рад/с².

За первую половину шага относительная скорость дойдёт примерно до
`0,0025 a₂`. При коэффициенте обратной связи 8
[команда двигателя](motor.md) составит `−0,02 a₂`. С другой
стороны, приложенный к камере момент равен её инерции, умноженной
на **абсолютное** ускорение. Предел второго привода в опыте равен
10 Н·м. Во всём диапазоне графика он недостижим, поэтому можно
приравнять выражения.

```text
0,01 (a₁ + a₂) = −0,02 a₂
             a₂ = −a₁ / 3
```

Первый двигатель разгоняет оба ротора. При большом запросе он
доходит до своего предела в 1,5 Н·м. В сумме моментов внутреннее
взаимодействие роторов сокращается.

```text
0,02 a₁ + 0,01 (a₁ + a₂) = 1,5
a₁ = 56,25              a₂ = −18,75
момент второго привода = −0,02 · (−18,75) = 0,375 Н·м
```

Камера в комнате разгоняется с ускорением 37,5 рад/с². Если отключить
второй привод, на графике останется прямая на нуле. Камера будет
неподвижна в комнате, а платформа получит уже 75 рад/с². Её мотору
больше не приходится разгонять камеру.

## Где начинается горизонтальный участок

Для первого регулятора коэффициент обратной связи равен 18.
Поправка за половину шага равна `0,045 a₁`. В исходном положении
регулятор запрашивает `40 − 0,045 · 56,25 = 37,46875` Н·м.
Сколько бы ещё ни прибавили ко входу, валы от этого быстрее
не разгонятся. Если же уменьшать вход, перелом наступит при
`1,5 + 0,045 · 56,25 = 4,03125` Н·м. До этой точки справа на графике
можно проехать почти всю шкалу, сохраняя второй момент в точности
равным 0,375 Н·м.

На странице используется решение этих двух уравнений. В движке
[прогноз](https://github.com/mirmik/termin/blob/master/physics/termin-robotics/src/servo_control.cpp)
работает с матрицей инерции всего дерева. При выходе за предел
двигателя он пересчитывает отклик остальных суставов.
[Проверка двух роторов](https://github.com/mirmik/termin/blob/master/physics/termin-robotics/tests/test_servo_control.cpp)
из библиотеки даёт исходные данные для рисунка.

## Вызов из C++

[Программа](rotors/main.cpp) и [проект CMake](rotors/CMakeLists.txt)
собираются против установленного полного SDK. Из корня репозитория
на Linux с одноконфигурационным генератором их можно запустить так.

```bash
cmake -S docs/models/rotors -B build/coaxial -DCMAKE_PREFIX_PATH="$PWD/sdk"
cmake --build build/coaxial
build/coaxial/coaxial
```

В [`predict_servo_efforts`](https://github.com/mirmik/termin/blob/master/physics/termin-robotics/include/termin/robotics/servo_control.hpp)
канал задаётся индексом степени свободы, входным усилием, коэффициентом
по скорости и пределом усилия. Индексы уникальны. У дерева со свободной
базой первые шесть строк для двигателя недоступны. Если есть
наблюдения с прошлого шага, нужно передать по одной паре из усилия
и ускорения на канал, в том же порядке. Здесь массив наблюдений пуст.

При успехе функция возвращает `true` и заполняет команды **до**
ограничения. Программа дополнительно вычисляет приложенные моменты
и печатает их в столбцах `applied_1` и `applied_2`. С ключом `--sweep`
она пересчитывает все 6 408 сочетаний на странице. Каждая строка —
новый первый шаг из покоя. Это позволяет сравнивать команды при строго
одинаковом положении и скорости.
