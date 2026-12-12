# Поле зрения в числах

Сигнальный диск диаметром в одну единицу стоит поперёк пути,
на две единицы правее и на одну выше оси взгляда. В плоскости диска
нанесена сетка с шагом в одну единицу. Камера видит диск строго
в фас. Почему при одном из режимов он выглядит овальным?

<div id="termin-field-view" hidden>
<link rel="stylesheet" href="field.css">
<form autocomplete="off">
<div class="field-heading">
<label>Проекция <select name="projection">
<option value="vertical">FixVertical</option>
<option value="horizontal">FixHorizontal</option>
<option value="both">FixBoth</option>
<option value="ortho">Ортография</option>
</select></label>
<button type="reset">Сбросить</button>
</div>
<svg viewBox="0 0 800 400" role="img" aria-labelledby="field-caption" xmlns="http://www.w3.org/2000/svg">
<defs>
<pattern id="field-grid" patternUnits="userSpaceOnUse" x="400" y="200" width="40" height="40">
<path d="M 0 40 V 0 H 40" fill="none" stroke="#799e9f" stroke-opacity=".62" stroke-width="1.5"/>
</pattern>
</defs>
<rect width="800" height="400" fill="url(#field-grid)"/>
<path d="M 400 0 V 400 M 0 200 H 800" stroke="#a2c6c3" stroke-width="1.4"/>
<path d="M 389 200 H 411 M 400 189 V 211" stroke="#fff9ee" stroke-width="3"/>
<path class="field-offset" stroke="#f8d994" stroke-width="2.5" stroke-dasharray="6 5" fill="none"/>
<g class="field-disc">
<circle r="0.5" fill="#ffddaa"/>
<circle r="0.42" fill="#d35336"/>
<circle r="0.29" fill="#fff3d4"/>
</g>
<circle class="field-point" r="4" fill="#102c34"/>
</svg>
<div class="field-coordinates" aria-hidden="true"><span>100, 50</span><span>Центр кадра 500, 250</span><span>900, 450</span></div>
<div class="field-sliders">
<label><span>Удаление по Y</span><output id="field-y">5</output><input name="distance" type="range" min="1" max="11" step="0.1" value="5"></label>
<label><span>Угол обзора</span><output id="field-fov">90°</output><input name="angle" type="range" min="35" max="125" step="1" value="90"></label>
</div>
<div class="field-reading" id="field-caption" aria-live="polite"></div>
</form>
</div>
<script src="field.js" defer></script>

В исходном положении центр диска — точка `(2, 5, 1)`. Камера находится
в начале координат. Прямоугольник размером 800 × 400 начинается
в `(100, 50)`. Все значения в таблице относятся к этому прямоугольнику,
углу 90° по выбранным осям и плоскостям отсечения 1 и 11.

| Проекция | Центр на экране | Размер диска в пикселях | Глубина |
| --- | --- | --- | --- |
| `FixVertical` | `(580, 210)` | 40 × 40 | 0.88 |
| `FixHorizontal` | `(660, 170)` | 80 × 80 | 0.88 |
| `FixBoth` | `(660, 210)` | 80 × 40 | 0.88 |
| Ортография, `ortho_size=5` | `(580, 210)` | 40 × 40 | 0.4 |

Два одинаковых угла по 90° описывают квадратное сечение поля зрения.
В режиме `FixBoth` этот квадрат проецируется на прямоугольник вдвое
шире своей высоты. Сетка сразу выдаёт причину искажения. В горизонтальном
направлении одно деление занимает 80 пикселей, в вертикальном — 40.
Для квадратной клетки на таком экране при вертикальном угле 90°
горизонтальный должен составлять примерно 126.87°.

На удалении 5 вертикальная перспектива и ортография дают одинаковое
изображение диска. Стоит передвинуть его дальше по рельсам, как
в перспективе он сожмётся и приблизится к центру. В ортографии
из четырёх столбцов таблицы изменится только последний.

Здесь можно менять расстояние и полный угол по выбранной оси.
В `FixBoth` регулятор меняет оба угла одновременно, в ортографии
зафиксирована половина высоты 5. Схема вычисляет проекцию по
[правилам камеры](camera.md). Табличные координаты можно воспроизвести
через [`try_project_world_point`](projection.md).
