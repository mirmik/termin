# Покадровая анимация спрайтов

У слизня из [Sprite Flipbook](https://github.com/mirmik/termin/blob/master/test-projects/sprite-flipbook/README.md)
пять рисунков. В прыжке шесть кадров. Во втором и в шестом художник
оставил один и тот же рисунок. Сначала слизень приседает перед прыжком,
а потом расплющивается при посадке. Если привязать звук приземления
к рисунку, каждый прыжок будет начинаться с лишнего шлепка.

<div id="termin-hop" hidden>
<link rel="stylesheet" href="hop.css">
<div class="hop-stage">
<div class="hop-sprite" role="img" aria-label="Рисунок текущего кадра из атласа Slime"></div>
<div>
<div class="hop-time"></div>
<strong class="hop-frame"></strong>
<div class="hop-events"></div>
</div>
</div>
<div class="hop-track" role="group" aria-label="Перейти к середине кадра первого прыжка">
<button type="button" data-cell="0" data-name="Rest" data-ms="280">0</button>
<button type="button" data-cell="1" data-name="Coil" data-ms="140">1</button>
<button type="button" data-cell="2" data-name="Spring" data-ms="100" data-marker="takeoff">2</button>
<button type="button" data-cell="3" data-name="Float" data-ms="200">3</button>
<button type="button" data-cell="4" data-name="Fall" data-ms="100">4</button>
<button type="button" data-cell="1" data-name="Coil" data-ms="120" data-marker="land">5</button>
</div>
<input type="range" min="0" max="2000" step="10" value="900" aria-label="Время с начала первого прыжка" autocomplete="off">
<div class="hop-controls">
<button type="button" class="hop-run">Показать два прыжка</button>
<label><input type="checkbox" class="hop-sdk" checked> Шаг сцены (float)</label>
<label><input type="checkbox" class="hop-slow"> Вчетверо медленнее</label>
</div>
</div>
<script src="hop.js" defer></script>

В [атласе](../render/world2d.md) рисунки занимают поровну места.
В [файле Hop.spriteclip](https://github.com/mirmik/termin/blob/master/test-projects/sprite-flipbook/Assets/Hop.spriteclip)
каждому вхождению рисунка отведено своё время. Ширина полосок над
ползунком соответствует этому времени. Номер на полоске открывает
середину кадра в первом прыжке. Ползунок показывает, что успеет произойти
с нуля до выбранной отметки за один шаг сцены.

| Кадр | Спрайт | Начало, с | Длительность, с | Событие при входе |
| ---: | --- | ---: | ---: | --- |
| 0 | `Rest` | 0,00 | 0,28 | |
| 1 | `Coil` | 0,28 | 0,14 | |
| 2 | `Spring` | 0,42 | 0,10 | `takeoff` |
| 3 | `Float` | 0,52 | 0,20 | |
| 4 | `Fall` | 0,72 | 0,10 | |
| 5 | `Coil` | 0,82 | 0,12 | `land` |

Точно на отметке **0,42 с** можно застать слизня в двух позах.
В целых миллисекундах 280 + 140 = 420, пора взлетать. Но при вызове
`scene.update(0.42)` шаг доходит до компонента как `float`, примерно
0,419999987 с. До границы чуть-чуть не хватило. В этом режиме ещё
виден `Coil`, события `takeoff` нет. Флажок «Шаг сцены» переключает
два расчёта. Если разбить те же 0,42 с на несколько шагов, их ошибки
округления будут уже другими.

## Что произойдёт за один большой шаг

Пусть обработчик установлен до запуска анимации, а `loop` включён.
Так выглядит подписка в Python для готового `SpriteAnimator2D`
из `termin.render_components`.

```python
events = []
animator.set_frame_event_callback(lambda name, index: events.append((name, index)))
```

Через 0,90 с на экране будет виден `Coil`. Подписчик уже получит
`[("takeoff", 2), ("land", 5)]`, даже если за эти девять десятых секунды
движок ни разу не нарисовал взлёт. За один шаг в 2 с с начала движения
произойдут два полных прыжка по 0,94 с. Обе записи придут дважды.
У проигрывателя останется 0,12 с третьего прыжка, на экране будет `Rest`.

Каждый раз к моменту вызова уже изменились `current_frame` и картинка.
Та же логика действует для события у первого кадра. Оно приходит при
запуске и при каждом обороте. Пауза с последующим продолжением
добавочного входа в кадр не создаёт.

Обработчик может остановить проигрывание, поменять клип или снять
компонент. Проигрыватель проверяет своё состояние после вызова.
При исключении из обработчика он пишет причину в журнал и, если всё
ещё на месте, встаёт на паузу.

`set_frame_event_callback(None)` снимает подписку. Без слушателя или
без меток в клипе компонент может сразу вычислить остаток времени и
найти кадр по таблице концов интервалов. При действующей подписке
стоимость шага зависит от числа пройденных границ. Если шаг настолько
велик, что из него уже нельзя вычесть длительность кадра с точностью
`double`, проигрывание приостанавливается с сообщением в журнале.

## Два спрайта одной сущности

У [сущности Slime](https://github.com/mirmik/termin/blob/master/test-projects/sprite-flipbook/Scenes/Main.scene)
есть `SpriteRenderer2D` и `SpriteAnimator2D`. Первый хранит в
`sprite_uuid` исходный рисунок. Второй по ссылке `clip_uuid` находит
клип и назначает временный рисунок. Что именно попадёт в кадр, показывает
`renderer.effective_sprite_uuid`. При сохранении сцены в ссылке `sprite`
остаётся исходный рисунок, в ссылке `clip` — сам клип.

| Интерфейс проигрывателя | Поведение |
| --- | --- |
| `autoplay` | По умолчанию `True`. При старте компонент запускает клип. При `False` синхронизирует первый кадр и ждёт запуска |
| `play()` | Продолжает после паузы. После остановки и естественного конца начинает сначала. Во время игры повторный вызов ничего не меняет |
| `pause()`, `stop()` | Пауза оставляет текущее время. Остановка возвращает к рисунку **первого кадра клипа** |
| `loop` | По умолчанию `True`. При `False` проигрыватель замирает на последнем кадре, `playing` становится ложным |
| `speed` | Множитель времени, изначально 1. При нуле время стоит и состояние `playing` сохраняется. Отрицательные и неконечные значения отвергаются с записью в журнал |
| `current_time`, `current_frame` | Секунды от начала текущего оборота и индекс с нуля. На границе интервалов начинается следующий кадр |

При снятии аниматора временная подмена исчезает. К этому же приводит
выгрузка клипа, обнаруженная при обновлении. Это заметно, если исходным
рисунком был спящий слизень, а первый кадр клипа показывает его уже
проснувшимся. Чтобы вернуть спящего, одного `stop()` мало.

В описании типа `SpriteAnimator2D` указан обязательный `SpriteRenderer2D`
на том же узле. Если его нет, компонент сообщает об этом и пропускает
обновление. Аниматор активен и в [редакторском шаге](https://mirmik.github.io/termin/termin-scene/lifecycle/).

## Состав файла и замена на ходу

`.spriteclip` — JSON с `format` равным `termin.sprite-animation`,
`version` равной 1 и непустым массивом `frames`. У каждого кадра есть
непустая строка `sprite` с UUID файла `.sprite` и положительная конечная
`duration` в секундах. Необязательная строка `event` называет событие.
Пустая строка означает отсутствие события.

`parse_sprite_animation_clip(text)` проверяет структуру и длительности.
Каждая очередная длительность должна строго увеличивать накопленное
время. Доступность упомянутых рисунков проверяется отдельно. Если
спрайт кадра отсутствует, в журнале будет его UUID.

У самого клипа UUID хранится в [соседнем файле .meta](../assets/import.md).
`TcSpriteAnimationClip.from_uuid(uuid)` находит объявленный ресурс.
Удачный `load_json(text)` заменяет кадры и увеличивает `version`.
Проигрыватель заметит смену версии и начнёт отсчёт заново. При ошибке
проверки новых кадров прежняя версия останется доступной. После
`unload()` дескриптор остаётся действительным, но `is_loaded` ложен.

[Проигрыватель](https://github.com/mirmik/termin/blob/master/engine/termin-components/termin-components-render/src/sprite_animator_2d.cpp) ·
[Чтение клипа](https://github.com/mirmik/termin/blob/master/engine/termin-components/termin-components-render/src/sprite_animation_clip.cpp) ·
[События на границах](https://github.com/mirmik/termin/blob/master/engine/termin-components/termin-components-render/tests/test_sprite_animator_2d.cpp) ·
[Импорт и повторная загрузка](https://github.com/mirmik/termin/blob/master/engine/termin-default-assets/tests/test_sprite_animation_clip_plugin.py)
