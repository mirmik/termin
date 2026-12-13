# Где в воде отразится маяк

У камеры на пристани есть странный способ приблизить к себе огонь
маяка. Достаточно опустить камеру. Расстояние между нею и башней
на плане останется прежним, а точка, где луч от фонаря касается
воды, сдвинется к наблюдателю.

<link rel="stylesheet" href="glint.css">
<div class="glint" id="port-glint" hidden>
<svg viewBox="0 0 480 502" role="img" aria-labelledby="glint-caption">
<title id="glint-caption">Разрез по прямой от камеры к маяку, отражение от горизонтальной поверхности воды</title>
<defs>
<linearGradient id="glint-air" x2="0" y2="1">
<stop stop-color="#142441"/><stop offset=".63" stop-color="#284760"/><stop offset="1" stop-color="#a66767"/>
</linearGradient>
<linearGradient id="glint-sea" x2="0" y2="1">
<stop stop-color="#266376"/><stop offset="1" stop-color="#102838"/>
</linearGradient>
<radialGradient id="glint-halo">
<stop stop-color="#ffdb72" stop-opacity=".85"/><stop offset="1" stop-color="#ffb55e" stop-opacity="0"/>
</radialGradient>
<pattern id="glint-grid" width="49" height="49" x="56" y="39.6" patternUnits="userSpaceOnUse">
<path d="M49 0H0V49" fill="none" stroke="#c0e8e7" stroke-opacity=".16"/>
</pattern>
<g id="glint-tower">
<path d="M-17 0L-12-72H12L17 0Z" fill="#ede9d6"/>
<path d="M-14-42L-12.5-62H12.5L14-42ZM-16-9L-15-26H15L16-9Z" fill="#bf5649"/>
<path d="M5-72H12L17 0H6Z" fill="#392f43" opacity=".23"/>
<path d="M-5 0V-12a5 5 0 0 1 10 0V0M-19-78H19V-72H-19ZM-12-94H12V-78H-12Z" fill="#202c3b"/>
<path d="M-8-92H8V-80H-8Z" fill="#ffd47a"/>
<path d="M-19-94H19L0-105Z" fill="#e47759"/>
<path d="M0-104V-111M-17-79V-86H17V-79" stroke="#223447" stroke-width="1.7" fill="none"/>
</g>
</defs>
<rect width="480" height="363" fill="url(#glint-air)"/>
<rect y="363" width="480" height="139" fill="url(#glint-sea)"/>
<rect x="7" y="12" width="462" height="474" fill="url(#glint-grid)"/>
<g fill="#e6f4fb" opacity=".9">
<circle cx="225" cy="106" r="1.6"/><circle cx="269" cy="84" r="1"/><circle cx="297" cy="133" r="1"/>
<circle cx="324" cy="48" r="1.7"/><circle cx="400" cy="85" r="1.1"/><circle cx="217" cy="177" r=".9"/>
<circle cx="353" cy="144" r=".9"/><circle cx="141" cy="24" r="1"/><circle cx="335" cy="96" r="1.1"/>
</g>
<path d="M0 355L33 349L87 353L115 350L130 352L168 345L206 350L252 340L276 345L320 341L342 352L386 354L413 338L430 340L461 324L480 327V363H0Z" fill="#202e49" opacity=".52"/>
<path d="M399 363L412 348L436 342L453 345L480 335V363Z" fill="#1e3040"/>
<g font-size="16" fill="#cfe2ef" text-anchor="end">
<text x="34" y="45">6</text><text x="34" y="143">4</text>
<text x="34" y="241">2</text><text x="34" y="339">0</text>
</g>
<path d="M43 40V334M38 40H48M38 138H48M38 236H48M38 334H48" stroke="#acc1d3" fill="none"/>
<g fill="none" stroke="#a2cbd5" opacity=".36" stroke-linecap="round">
<path d="M36 391H70M21 397H43M120 405H162M142 414H218M92 442H117M27 475H95M82 483H165"/>
<path d="M385 392H470M280 451H338M244 475H281M307 417H347M268 426H287M349 481H411"/>
</g>
<use href="#glint-tower" x="406.41887" y="348.55"/>
<circle cx="406.41887" cy="262.55" r="45" fill="url(#glint-halo)"/>
<text x="406" y="218" text-anchor="middle" fill="#ffefc1" font-size="17">Фонарь</text>
<g id="glint-virtual">
<use href="#glint-tower" transform="translate(406.41887 377.45) scale(1 -1)" opacity=".18"/>
<text x="376" y="480" text-anchor="end" fill="#b5ecf5" font-size="16">Мнимый источник</text>
<path id="glint-mirror" fill="none" stroke="#fdd48e" stroke-width="2.1" stroke-dasharray="6 6"/>
<circle cx="406.41887" cy="463.45" r="5" fill="#ffda91" stroke="#4a5861" stroke-width="2"/>
</g>
<path d="M0 363H480" stroke="#bce9ed" stroke-width="2"/>
<path id="glint-normal" stroke="#d7f0ff" stroke-width="1.6" stroke-dasharray="5 6" fill="none"/>
<path id="glint-angles" fill="none" stroke="#ffda94" stroke-width="2.3"/>
<path id="glint-ray" stroke="#ffe59e" stroke-width="2.8" fill="none"/>
<circle cx="406.41887" cy="262.55" r="6" fill="#fff5c3"/>
<g id="glint-dot">
<ellipse rx="25" ry="3" fill="#ffdf90" opacity=".75"/>
<circle r="5" fill="#fffadf"/>
<text x="-13" y="24" fill="#fff3c0" text-anchor="end" font-size="17">Блик</text>
</g>
<g id="glint-observer">
<g transform="translate(7 0)"><rect x="-18" y="-8" width="18" height="16" rx="3" fill="#c9ede9"/>
<path d="M-2-4L6-8V8L-2 4Z" fill="#c9ede9"/></g>
<circle r="4.3" fill="#ffffff"/>
<text x="3" y="-15" fill="#f3f8fa" font-size="17">Камера</text>
</g>
</svg>
<div class="glint-side">
<label for="glint-height">Высота камеры <b id="glint-z"></b></label>
<input id="glint-height" type="range" min="0" max="600" step="1" value="513">
<div class="glint-presets">
<button type="button" value="0">Над водой</button>
<button type="button" value="145">Вровень с огнём</button>
<button type="button" value="513">Камера сцены</button>
</div>
<label class="glint-toggle"><input type="checkbox" checked> Продолжить луч под водой</label>
<div class="glint-data" aria-live="polite" aria-atomic="true">
<span>Точка на воде</span>
<div id="glint-point"></div>
<span>Путь по горизонтали от камеры</span>
<b id="glint-length"></b>
<span>Угол к нормали с обеих сторон</span>
<b id="glint-angle"></b>
</div>
</div>
</div>
<script src="glint.js" defer></script>

Здесь взяты положения `Camera` и `Beacon5` из
[сцены с пристанью](https://mirmik.github.io/termin/termin-app/orientation-cube/).
К ним добавлена воображаемая гладкая поверхность на высоте
`Z = −0,60`. На рисунке показан вертикальный разрез через эти
две точки. Масштаб по обеим осям одинаковый, все расстояния даны
в единицах сцены.

Опыт касается только геометрии луча. Схема не учитывает,
перегородит ли ему дорогу настил, и не пытается воспроизвести
[материал поверхности](../render/materials.md). Для расчёта не нужно
загружать сцену в движок. Координаты обеих точек из файла уже переданы
маленькой программе со своим модулем Python.

## Ещё один фонарь

Настоящий фонарь расположен на 2,05 выше воды. Если поместить
второй на столько же ниже и провести к нему прямую от камеры, точка
пересечения с водой даст искомый блик. Это легко проверить, продолжив
луч под водой. Два угла по сторонам вертикали равны.

Когда камера и огонь находятся на одной высоте, точка отражения
приходится в точности на середину. Координата X у неё
`(−3,46 + 1,05) / 2 = −1,205`. При исходной высоте камеры 5,13
блик гораздо ближе к маяку. Вода делит отрезок до мнимого источника
в отношении `5,73 : 2,05`.

Если высоты камеры и фонаря **над водой** равны `a` и `b`,
то от камеры надо пройти долю `a / (a + b)` горизонтального пути.
В программе на C нужные X и Y получаются линейной интерполяцией
двух исходных векторов. Третья координата уже известна.

```c
tc_vec3 p = tc_vec3_lerp(eye, lamp, a / (a + b));
p.z = level;
```

Ни одного пересечения с треугольником, ни одного графического вызова.
Для операции достаточно
[заголовка с функциями вектора](https://github.com/mirmik/termin/blob/master/core/termin-base/include/geom/tc_vec3.h)
из Core.

## Три пути к ответу

| Запуск | Как дошли до `glint` | Что проверяет программа |
| --- | --- | --- |
| [port](glint/main.c) | Прямой вызов функции на C | Координаты при `Z = 5,13` и сохранность предыдущего ответа при отказе |
| [check.py](glint/check.py) | Интерпретатор SDK импортирует расширение [harbor](glint/module.cpp) | Тип ответа, симметрию при перестановке точек, равенство углов и отказы |
| [port_host](glint/host.cpp) | Приложение на C++ [запускает Python](python-host.md), тот импортирует тот же `harbor` | Совместимость интерпретатора с SDK, класс `Vec3` и координаты результата |

Сама функция живёт в [glint.c](glint/glint.c).
Её [объявление](glint/glint.h) одинаково для обеих программ и
расширения. В C отказ выражает `false`. Например, если глаз наблюдателя
уже под водой, старое значение по адресу `point` останется нетронутым.
В [расширении](extension.md) у вызывающего нет выходного буфера.
Вместо вектора он получит исключение.

В схеме выше тот же расчёт выполняет браузер. Для сверки использованы
все 601 положение ползунка с шагом в одну сотую. Когда камера встала
на исходное место, все три программы получили точку
`(−0,138367609, 2,412403599, −0,600000000)`.

## Собрать пример

В [каталоге примера](https://github.com/mirmik/termin/tree/master/docs/embedding/glint)
лежат [проект CMake](https://github.com/mirmik/termin/blob/master/docs/embedding/glint/CMakeLists.txt),
[заголовок](glint/glint.h), [расчёт](glint/glint.c),
[программа на C](glint/main.c), [расширение](glint/module.cpp),
[программа с интерпретатором](glint/host.cpp) и [проверка Python](glint/check.py).
Из корня репозитория с готовым `sdk-core/` на Linux выполняются команды

```bash
cmake -S docs/embedding/glint -B build/glint \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="$PWD/sdk-core" \
    -DPython_EXECUTABLE="$PWD/sdk-core/bin/termin_python"
cmake --build build/glint
ctest --test-dir build/glint -V
```

Для одной программы на C вместо параметра `-DPython_EXECUTABLE=...`
можно указать `-DPORT_PYTHON=OFF` и взять отдельный каталог сборки.
Тогда проект обойдётся вообще без интерпретатора, включая этап
конфигурации. В [опыте с переездом](move.md) обе программы
и расширение покидают каталог сборки вместе с копией SDK.
