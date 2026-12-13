# Один пиксель до поворота

Палец лёг на нижнюю кромку кнопки и ушёл на 180 пикселей влево
и на 43 вниз. Камера осталась на месте. Во второй раз весь путь
сдвинули на один пиксель вниз. Теперь за пальцем повернулась сцена.

<link rel="stylesheet" href="touch.css">
<div class="term-touch" id="term-touch" markdown="1">
<div class="tt-controls" hidden>
<span>Начало жеста</span>
<div role="group" aria-label="Начало жеста">
<button type="button" aria-pressed="true">y = 168</button>
<button type="button" aria-pressed="false">y = 169</button>
</div>
</div>
<div class="tt-stage" markdown="1">

![Исходный вид. Над двумя кубами и пирамидой находится кнопка UI.](touch/before.png)
![Палец ушёл влево, кнопка потемнела, а камера осталась на месте.](touch/pressed.png)
![Камера повернулась. Виден правый бок центрального куба, пирамида сместилась.](touch/orbit.png)

<svg viewBox="0 0 1440 900" aria-hidden="true" hidden>
<path stroke="#102945" stroke-width="9" fill="none"></path>
<path stroke="#ffda77" stroke-width="4" fill="none"></path>
<circle fill="#102945" stroke="#ffda77" stroke-width="4" r="8"></circle>
<circle fill="#ffda77" stroke="#102945" stroke-width="4" r="14"></circle>
</svg>
</div>
<div class="tt-steps" role="group" aria-label="Фаза касания" hidden>
<button type="button" aria-pressed="false">До</button>
<button type="button" aria-pressed="false">Касание</button>
<button type="button" aria-pressed="true">Движение</button>
<button type="button" aria-pressed="false">Отпускание</button>
</div>
<div class="tt-read" aria-live="polite" aria-atomic="true" hidden>
<div><small>Палец, пиксели</small><b></b></div>
<div><small>Кнопка UI</small><b></b></div>
<div><small>Камера, мировые координаты</small><b></b></div>
</div>
</div>
<script src="touch.js" defer></script>

Снимки сделаны на настольном Vulkan в двух независимых запусках
[пакета Android Render Showcase](apk.md). Размер дисплея 1440 × 900,
плотность 2, масштаб шрифта 1. Для каждого жеста записаны все три
фазы и исходный кадр. Линия и точки поверх изображения показывают
координаты событий. Особенно хорошо различие видно, если оставить
выбранной фазу **Движение** и менять только начальную координату.

## Принадлежит ли край кнопке

В [описании интерфейса](https://github.com/mirmik/termin/blob/master/test-projects/android-render-showcase/UI/native_runtime_hud.uiscript)
у кнопки `action` задана высота 48. После раскладки верхняя кромка
оказалась на высоте 36 логических единиц от верха документа.
Внизу получается `36 + 48 = 84`. При плотности 2 это ровно 168 пикселей.
Обе границы входят в [проверку прямоугольника](https://github.com/mirmik/termin/blob/master/graphics/termin-gui-native/src/widgets_helpers.cpp).

| Место касания, пиксели | Точка документа | Результат `tc_ui_document_hit_test` |
| --- | --- | --- |
| (1106, 71) | `x = 553`, `y = 35,5` | Панель `hud` |
| (1106, 72) | `x = 553`, `y = 36` | Кнопка `action` |
| (1106, 168) | `x = 553`, `y = 84` | Кнопка `action` |
| (1106, 169) | `x = 553`, `y = 84,5` | Панель `hud` |

Искомая граница принадлежит [раскладке](../interface/layout.md).
Цвет последнего ряда пикселей и скругление углов при рисовании
в вычислении не участвуют.

## До какой точки тянется кнопка

При первом `DOWN` документ передал нажатие кнопке. Та запомнила
своё состояние и захватила указатель. `UIComponent` удержал контакт
номер 7. Когда пришло `MOVE` в точке (926, 211), палец уже был
далеко за пределами кнопки. В документе всё ещё можно было прочитать
`pressed_widget` с именем `action`. Положение камеры за это время
не изменилось.

При `UP` кнопка вернулась в исходное состояние. Отпускание снаружи
отменяет щелчок. Оно уже не может задним числом передать камере
начало жеста. После этого PNG снова совпал до байта с первым кадром.

Второе нажатие пришлось на `hud`. Попадание в панель само по себе
не расходует событие. В этой сцене оно дошло до
`OrbitCameraController` и контроллер запомнил контакт. При `MOVE`
в точке (926, 212) положение камеры изменилось по всем трём осям.

| Положение камеры | X | Y | Z |
| --- | ---: | ---: | ---: |
| До движения | 0 | −9 | 4,5 |
| После движения | 2,51651 | −7,84428 | 5,16925 |

В контрольном опыте жест начали
ниже всей панели, на `y = 320`. Камера пришла в ту же точку.

## Где начинается опыт

Внеэкранный дисплей устроен так же, как в
[программе с маяком](../engine/postcard.md). Здесь у сцены режим
`TC_SCENE_MODE_PLAY`, а у единственного viewport есть
`tc_viewport_input_manager`. Документ получил отступы в пикселях
`{48, 24, 0, 16}` слева, сверху, справа и снизу. После начального
кадра перед каждым шагом движка в дисплей отправлялось одно событие.

```cpp
tc_display_dispatch_pointer(display, 7, TC_POINTER_DEVICE_TOUCH,
                            TC_POINTER_MOVE, 926, 211, 1.0f);
```

Измерение начинается у `tc_display_dispatch_pointer` и заканчивается
чтением текстуры дисплея и положения камеры. Оно охватывает маршрутизацию,
документ и саму игру. Доставку касаний из Android, время до следующего
вызова `Choreographer` и предъявление кадра на экране устройства этим
способом измерить нельзя.

[Касания в Activity](android-input.md) ·
[Та же кнопка при смене шрифта](../adaptive-ui-regression-matrix.md) ·
[Обработка нажатия](https://github.com/mirmik/termin/blob/master/graphics/termin-gui-native/src/icon_button.cpp) ·
[Захват в сцене](https://github.com/mirmik/termin/blob/master/engine/termin-components/termin-components-ui/src/ui_component.cpp) ·
[Камера](https://github.com/mirmik/termin/blob/master/engine/termin-components/termin-components-render/src/orbit_camera_controller.cpp)
