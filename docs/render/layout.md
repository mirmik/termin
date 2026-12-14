# Что лежит по смещению 2064

В исходнике шейдера `u_shadow_split_far` — всего шестнадцать чисел.
Первое занимает байты 1808–1811. Второе начинается с 1824.
В строке из шестнадцати байт одно число, а места хватило бы на четыре.
Массив кончается ровно там, где начинается строка матрицы камеры.

В первом примере ниже можно прочитать эту строку по четырём числам.
Схему дал [компилятор шейдера](artifacts.md), а байты записала
[та же функция](https://github.com/mirmik/termin/blob/master/engine/termin-render-passes/src/shadow_bindings.hpp#L25),
которая готовит данные в движке. Переход на строку ниже покажет
размер текселя первой карты.

<link rel="stylesheet" href="layout.css">
<div id="shader-layout" hidden>
<div class="sl-pair">
<label>Программа<select id="sl-example"></select></label>
<label>Ресурс<select id="sl-resource"></select></label>
</div>
<div class="sl-file">
<label class="sl-open">Открыть свой файл<input id="sl-input" type="file" accept=".json,application/json"></label>
<span id="sl-title"></span>
</div>
<div id="sl-error" role="alert" hidden></div>
<div id="sl-info" aria-live="polite"></div>
<div id="sl-block" hidden>
<div class="sl-rail">
<div id="sl-chart"></div>
<input type="range" min="0" step="1" id="sl-range" aria-label="Смещение от начала буфера в байтах">
</div>
<div class="sl-jump">
<label>Байт <input type="number" id="sl-byte" min="0" required step="1"></label>
<button type="button" id="sl-prev" aria-label="На 16 байт назад">−16</button>
<button type="button" id="sl-next" aria-label="На 16 байт вперёд">+16</button>
</div>
<div id="sl-caption" aria-live="polite"></div>
<div id="sl-words"></div>
<div id="sl-key"></div>
<div id="sl-fields"></div>
</div>
</div>
<script src="samples.js"></script>
<script src="layout.js"></script>

## Четыре числа

В [примере на C++](https://github.com/mirmik/termin/blob/master/docs/render/layout/offsets.cpp) камера стоит
в точке `(0, −5, 0)` и смотрит вдоль `+Y`. Глубина мировой точки
`(x, y, z)` в этой системе равна `y + 5`. Поэтому на смещении 2064
стоит вектор `(0, 1, 0, 5)`. Скалярное произведение этой строки
на `(x, y, z, 1)` даёт расстояние вдоль направления взгляда.
Именно его шейдер сравнивает с [границами каскадов](shadows.md).

Дальше, на 2080, видны `1/2048` и `1/1024`. Карта прямоугольная,
шаг по горизонтали вдвое меньше шага по вертикали. У следующей
вдвое меньше обе стороны. Её данные начинаются на 2096.
Третье число каждой строки хранит `shadows_bias` источника. В примере
обе карты принадлежат источнику с индексом 3 и нулевым смещением.
В строках с 2112 до конца буфера нули. Функция получила всего две
карты, а длина массива рассчитана на шестнадцать.

В начале блока хорошо видно ещё одно различие. На смещении 0 число
`2` хранится как целое, `02 00 00 00`. На 28 стоит вещественное `−2`,
`00 00 00 c0`. Это последний элемент первой строки первой матрицы.
В исходной `Mat44f` он лежал в начале четвёртого столбца. Движок
переписал матрицу [по строкам](../gpu-pipeline-layout.md#shadowblock-2064-b).

## За пределами примера

Кнопка «Открыть свой файл» читает один `*.layout.json` размером до
2 МиБ прямо в браузере. В установленном SDK такие файлы можно найти
в `share/termin/shaders/<цель>/` рядом с каждой
[скомпилированной стадией](stages.md). Страница работает без сети.
Следующий файл заменит предыдущий. Встроенные примеры останутся
в списке.

У описания раскладки есть границы знания. Оно сообщает имена и
размеры полей, иногда тип, иногда лишь общий размер блока.
Значений кадра в файле нет. По этой причине байты и четыре числа
над картой полей есть только у встроенного примера `shadow_block`.
Для других блоков в строке показаны смещения. Штриховка обозначает
место за пределами описанных полей. Внутренние интервалы массива
входят в его размер и окрашены вместе с ним.

Два примера «Свечение» взяты из одной фрагментной программы.
В `opengl330` и у текстуры `u_texture`, и у блока `u_params` стоит
`binding = 0`. Это разные пространства привязок. В `webgpu` текстура
занимает место 188 в группе 0, её сэмплер — 190, а блок — 7.
При переключении цели [размеры полей](../gpu-pipeline-layout.md)
и назначение обоих ресурсов остаются прежними.

## Откуда взяты данные

[Сборщик примеров](https://github.com/mirmik/termin/blob/master/docs/render/layout/samples.py) проверяет
контрольные суммы восьми описаний стадий по двум манифестам,
а затем сопоставляет результат `sizeof` и `offsetof` с полями
`shadow_block`, `lighting` и полного `per_frame`. Повторить сверку
можно из корня репозитория после `task build` и `task build:web`
на Linux с порядком байт от младшего к старшему.

```bash
c++ -std=c++20 -I sdk/include -I engine/termin-render-passes/src \
  docs/render/layout/offsets.cpp -o build/offsets
build/offsets | python3 -I docs/render/layout/samples.py \
  build/Release/share/termin build/web-core-host-tools/share/termin \
  > build/samples.js
cmp build/samples.js docs/render/layout/samples.js
```

Первые две команды проверяют совместимость структур. Последняя
показывает, совпадает ли эта сборка с данными, приведёнными в книге.
При изменении назначенных компилятором мест привязки снимок может
отличаться даже при полном совпадении полей.
