# Куда делся последний ключ

В две секунды створка должна пройти четыре единицы. В этот момент
мы читаем её положение двумя способами. [Дорожка](clip.md) сообщает,
что ворота открыты полностью. [Проигрыватель](player.md) показывает
закрытые ворота.

<div id="termin-clip-timeline" hidden>
<link rel="stylesheet" href="time.css">
<form autocomplete="off">
<div class="sample-controls">
<label>Между ключами <select name="methodName">
<option value="linear">linear</option>
<option value="step">step</option>
</select></label>
<label><input name="repeat" type="checkbox" checked> Повторять клип</label>
</div>
<svg viewBox="0 0 640 292" role="img" aria-labelledby="sample-description" xmlns="http://www.w3.org/2000/svg">
<title id="sample-description">Положение створки по X в зависимости от времени в секундах</title>
<rect width="640" height="292" rx="8" fill="#102d36"/>
<path d="M56 36H604 M56 88H604 M56 140H604 M56 192H604 M56 244H604 M56 36V244 M193 36V244 M330 36V244 M467 36V244 M604 36V244" stroke="#88acb1" stroke-opacity=".38" fill="none"/>
<g fill="#e1edee" font-family="system-ui, sans-serif" font-size="18" text-anchor="middle">
<text x="29" y="23">X</text><text x="29" y="43">4</text><text x="29" y="95">3</text>
<text x="29" y="147">2</text><text x="29" y="199">1</text><text x="29" y="251">0</text>
<text x="56" y="274">−1</text><text x="193" y="274">0</text><text x="330" y="274">1</text>
<text x="467" y="274">2</text><text x="604" y="274">3 с</text>
</g>
<rect class="sample-period" x="193" width="274" y="12" height="244" fill="#b1ece5" fill-opacity=".08"/>
<path class="sample-raw" fill="none" stroke="#ffca78" stroke-width="5" stroke-linejoin="round"/>
<path class="sample-play" fill="none" stroke="#5fe4df" stroke-dasharray="9 6" stroke-width="4" stroke-linejoin="round"/>
<path d="M193 238l6 6-6 6-6-6z M330 82l6 6-6 6-6-6z M467 30l6 6-6 6-6-6z" fill="#ffca78" stroke="#102d36" stroke-width="2"/>
<path class="sample-cursor" d="M0 13V256" stroke="white" stroke-width="1.5" stroke-dasharray="3 4"/>
<circle class="sample-a" r="10" stroke="#ffca78" stroke-width="4" fill="#102d36"/>
<circle class="sample-b" r="5.6" fill="#5fe4df" stroke="#102d36" stroke-width="2"/>
</svg>
<div class="sample-results" aria-live="polite">
<span><i></i>Дорожка <output id="sample-track"></output></span>
<span><i></i>В сцене <output id="sample-node"></output></span>
</div>
<label class="sample-slider">Время <output id="sample-seconds"></output>
<input type="range" min="-24" max="72" step="1" value="48" name="tick"></label>
<div class="sample-controls sample-step">
<button type="button" data-increment="-1" aria-label="На одну двадцать четвёртую секунды назад">−1/24 с</button>
<button type="button" data-time="48">К отметке 2 с</button>
<button type="button" data-increment="1" aria-label="На одну двадцать четвёртую секунды вперёд">+1/24 с</button>
</div>
</form>
</div>
<script src="time.js" defer></script>

На графике сплошной линией показан результат `clip.sample_track(0, t)`,
штриховой — положение узла после `player.update_bones_at_time(t)`.
Три ромба — ключи. Ползунок меняет время с шагом в 1/24 секунды.
Этот шаг нужен для сравнения двух соседних положений. Частота ключей
и частота обновления сцены от него не зависят.

## За один кадр до конца

За первую секунду створка проходит три единицы, за следующую — одну.
Вот что происходит около правого края при `linear`.

| Время, с | Чтение дорожки, X | Время внутри цикла, с | Створка в сцене, X |
| --- | --- | --- | --- |
| 1 + 23/24 | 3,9583 | 1 + 23/24 | 3,9583 |
| 2 | 4 | 0 | 0 |
| 2 + 1/24 | 4 | 1/24 | 0,125 |

Период включает левую границу и исключает правую.
Для этих ворот он равен `[0, 2)`. Момент −0,5 с тоже имеет смысл —
это полсекунды до нового цикла. Проигрыватель окажется в точке 1,5 с
и покажет X = 3,5. Прямой запрос дорожки за её левой границей даст X = 0.

## Сколько времени виден последний ключ

При `linear` последний ключ задаёт наклон последнего отрезка, хотя
точно в конечную точку при повторе мы так и не попадаем. При `step`
этот наклон исчезает. На первой секунде виден X = 0, на второй X = 3.
У значения X = 4 **вообще нет своего промежутка**.

Если створка должна целую секунду стоять открытой, достаточно ещё
одного ключа в 3 с с тем же положением X = 4. Период удлинится до трёх
секунд. Для плавного возвращения можно вместо этого поместить
в 3 с исходную позу и выбрать `linear`.

Если снять признак повтора, прямое чтение и воспроизведение этой дорожки
совпадут на всей шкале. Движение закончится в последней позе.
Остановку самих часов проигрывателя программа запрашивает отдельно.
