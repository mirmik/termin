# Наискосок по тому же полу

Масса 1 кг, скорость 0,46 м/с, коэффициент трения 0,5. Нормальный
импульс опоры уже известен и равен 1 Н·с. При движении вдоль одной
из осей тело остановится. Если повернуть направление движения на 30°,
после такого же расчёта останется почти 0,027 м/с. Причина видна
в сечении конуса трения.

<link rel="stylesheet" href="../model.css">
<div id="termin-disk" class="termin-model" hidden>
<svg viewBox="0 0 434 466" role="img" aria-label="Круг возможных импульсов, вписанный многоугольник, необходимый для остановки импульс и ближайшая к нему допустимая точка">
<defs>
<pattern id="disk-grid" width="33" height="33" x="188" y="246" patternUnits="userSpaceOnUse">
<path d="M33 0H0V33" stroke="#badeec" fill="none" stroke-opacity=".14"/>
</pattern>
</defs>
<rect width="434" height="466" rx="8" fill="#172736"/>
<rect width="434" height="466" rx="8" fill="url(#disk-grid)"/>
<g fill="none" stroke-width="1.7">
<path d="M10 246H421L413 239M421 246L413 253M188 421V12L182 20M188 12L194 20" stroke="#7296ac"/>
<circle cx="188" cy="246" r="165" stroke="#e4eef7" stroke-width="2" stroke-dasharray="4 5"/>
<polygon id="disk-region" fill="#74eacf" fill-opacity=".09" stroke="#7cf2cf" stroke-width="2.5"/>
<path id="disk-aim" stroke="#ffd19e" stroke-dasharray="5 4"/>
<path id="disk-short" stroke="#ffb564" stroke-width="4"/>
<circle cx="188" cy="246" r="3.5" fill="#c6d9e7"/>
<circle id="disk-want" r="8" stroke="#ffbc7b" stroke-width="3"/>
<circle id="disk-have" r="5" fill="#7cf2cf" stroke="#102231" stroke-width="1.8"/>
</g>
<g fill="#e4eff4" font-size="16">
<text x="390" y="269">t₁</text><text x="201" y="32">t₂</text>
<circle cx="22" cy="440" r="7" stroke="#ffbc7b" stroke-width="3" fill="none"/>
<text x="39" y="446">Для остановки</text>
<circle cx="227" cy="440" r="5" fill="#7cf2cf"/>
<text x="242" y="446">Импульс трения</text>
</g>
</svg>
<div class="model-controls">
<label for="disk-angle">Направление <strong id="disk-degrees"></strong></label>
<input id="disk-angle" type="range" min="0" max="90" value="30">
<div class="model-row" role="group" aria-label="Угол требуемого импульса">
<button type="button" data-angle="0">0°</button>
<button type="button" data-angle="30">30°</button>
<button type="button" data-angle="45">45°</button>
<button type="button" data-angle="90">90°</button>
</div>
<label for="disk-speed">До трения <strong id="disk-incoming"></strong></label>
<input id="disk-speed" type="range" min="0" max="65" value="46" aria-label="Скорость до трения в сантиметрах в секунду">
<div>Число граней</div>
<div class="model-row" role="group" aria-label="Число граней конуса трения">
<button type="button" data-sides="4">4</button>
<button type="button" data-sides="6" aria-pressed="true">6</button>
<button type="button" data-sides="8">8</button>
<button type="button" data-sides="12">12</button>
</div>
<div class="model-values" aria-live="polite">
<div>Импульс <strong id="disk-impulse"></strong></div>
<div>Осталось <strong id="disk-slip"></strong></div>
<div><strong id="disk-regime"></strong></div>
</div>
</div>
</div>
<script src="disk.js" defer></script>

Здесь вид сверху на касательную плоскость. Колечко показывает
импульс, способный остановить тело. Он направлен против движения.
Зелёная точка отмечает импульс, полученный в расчёте. Шаг сетки
равен 0,1 Н·с. При совпадении точек тело останавливается.

## Откуда берётся угол

В модели Кулона возможные касательные импульсы заполняют круг
радиуса `μ pₙ`. В наших условиях это 0,5 Н·с. Любой импульс внутри
круга можно было бы приложить без нарушения предела трения.
Для [квадратичной задачи](qp.md) в Termin граница задана прямыми.
Каждая прямая добавляет одно линейное неравенство. По умолчанию их
шесть на контакт. Получается правильный вписанный шестиугольник.

От центра до вершины по-прежнему 0,5 Н·с, до середины стороны
всего `0,5 · cos(30°) ≈ 0,433` Н·с. Этого и не хватает для остановки
во втором опыте. При двенадцати гранях на том же направлении
уже лежит вершина. Предельный импульс снова равен 0,5 Н·с.

| Направление импульса | Число граней | Получено, Н·с | Остаток скорости, м/с |
| ---: | ---: | ---: | ---: |
| 0° | 6 | 0,460 | 0 |
| 30° | 6 | 0,433 | 0,027 |
| 30° | 12 | 0,460 | 0 |

## Почему зелёная точка иногда уходит в сторону

У этого тела единичная масса и нет вращения. Минимум остаточной
кинетической энергии достигается в ближайшей к колечку точке
многоугольника. Вне многоугольника это либо перпендикуляр на сторону,
либо вершина. Сам импульс при этом может отклониться от направления
строго против движения. Вращение тела или вторая опора изменили бы
задачу. Тогда нужно учитывать [связь импульсов разных точек](friction.md).

На рисунке вычисляется именно эта геометрическая проекция.
[Программа сверки](disk/main.cpp) с [CMakeLists.txt](disk/CMakeLists.txt)
вызывает `solve_contact_friction` для тех же углов от 0 до 90°,
скоростей от 0 до 0,65 м/с и четырёх вариантов сечения. В каждой
строке вывода идут число граней, угол, скорость в см/с, две
составляющие касательного импульса, оставшаяся скорость в м/с,
нормальный импульс и работа трения.

[Грани сечения](https://github.com/mirmik/termin/blob/master/physics/termin-physics-qopt/src/friction_polygon.hpp) ·
[Проверки на повёрнутых осях](https://github.com/mirmik/termin/blob/master/physics/termin-physics-qopt/tests/test_contact_friction.cpp)
