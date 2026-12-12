# Куб ориентации

Буква **N** на кубе означает, что наблюдатель находится к северу
от цели. Смотрит он на юг. Если подойти к причалу с этого берега,
запад окажется по правую руку.

## Двадцать шесть видов на одну пристань

Катер стоит западнее причала, носом на север. На северном конце
настила горит маяк, на южном лежит жёлтый ящик. Удобнее всего
убедиться в этом по виду **TOP**. А чтобы узнать, сколько у настила
свай, стоит заглянуть под него.

<div class="harbor-compass" markdown="1" data-radius="8" data-center="0 0 0.3">

[![Сверху с юго-востока. Слева катер, справа причал с маяком и ящиком.](compass/top-south-east.png)](compass/top-south-east.png)

| Сторона | Сверху | На уровне цели | Снизу |
| --- | --- | --- | --- |
| NW | [TOP_NORTH_WEST](compass/top-north-west.png) | [NORTH_WEST](compass/north-west.png) | [BOTTOM_NORTH_WEST](compass/bottom-north-west.png) |
| N | [TOP_NORTH](compass/top-north.png) | [NORTH](compass/north.png) | [BOTTOM_NORTH](compass/bottom-north.png) |
| NE | [TOP_NORTH_EAST](compass/top-north-east.png) | [NORTH_EAST](compass/north-east.png) | [BOTTOM_NORTH_EAST](compass/bottom-north-east.png) |
| W | [TOP_WEST](compass/top-west.png) | [WEST](compass/west.png) | [BOTTOM_WEST](compass/bottom-west.png) |
| Вдоль Z | [TOP](compass/top.png) | — | [BOTTOM](compass/bottom.png) |
| E | [TOP_EAST](compass/top-east.png) | [EAST](compass/east.png) | [BOTTOM_EAST](compass/bottom-east.png) |
| SW | [TOP_SOUTH_WEST](compass/top-south-west.png) | [SOUTH_WEST](compass/south-west.png) | [BOTTOM_SOUTH_WEST](compass/bottom-south-west.png) |
| S | [TOP_SOUTH](compass/top-south.png) | [SOUTH](compass/south.png) | [BOTTOM_SOUTH](compass/bottom-south.png) |
| SE | [TOP_SOUTH_EAST](compass/top-south-east.png) | [SOUTH_EAST](compass/south-east.png) | [BOTTOM_SOUTH_EAST](compass/bottom-south-east.png) |

</div>

У всех снимков один центр орбиты `(0, 0, 0.3)` и один радиус 8.
Сравните **S** и **N** на уровне цели. Ящик перекрывает
основание маяка только с юга. С запада (**W**) катер закрывает часть
настила, зато с востока (**E**) хорошо видна длина причала.
Виды сверху и снизу различаются ещё и направлением вертикали
на экране. Восток остаётся справа, север перемещается с верхней
кромки на нижнюю.

## Как задано направление

У шести граней куба есть названия. Скосы между гранями образуют
двенадцать рёбер и восемь углов. В каждой из этих областей левая
кнопка мыши выбирает одно определённое направление. При наведении
появляется подпись `From …`. Если отпустить кнопку за пределами
нажатой области, поворота не будет.

| Грань | От цели к камере | Взгляд | Вверх по экрану |
| --- | --- | --- | --- |
| `NORTH` · N | +Y | −Y | +Z |
| `SOUTH` · S | −Y | +Y | +Z |
| `EAST` · E | +X | −X | +Z |
| `WEST` · W | −X | +X | +Z |
| `TOP` | +Z | −Z | +Y |
| `BOTTOM` | −Z | +Z | −Y |

В имени ребра или угла перечислены соседние грани. У `TOP_SOUTH_EAST`
их три. Складывая соответствующие единичные векторы, получаем
`(1, −1, 1)`. Расстояние от цели до камеры должно остаться равным 8,
поэтому смещение — `8 · (1, −1, 1) / √3`. После прибавления центра
гавани камера окажется в точке `(4.619, −4.619, 4.919)` с округлением
до тысячных. Именно отсюда снят первый кадр.

## Почему на грани исчезает перспектива

В редакторе за одним щелчком стоят две операции.
`OrbitCameraController.snap_view(ViewDirection.NORTH)` выбирает
ракурс, сохраняя центр орбиты, радиус и параметры проекции.
Контроллер сбрасывает крен и забывает начатое перетаскивание.
Затем виджет вызывает `enter_axis_view(radius)` у
`EditorCameraComponent`. Если до этого камера смотрела в перспективе,
переход к ортографии по умолчанию занимает 0,2 секунды.

На следующей грани ортография сохранится. Панорамирование и масштаб
тоже не выводят из осевого вида. При вращении или выборе ребра
либо угла возвращается свободная проекция. Если в свободном виде
была явно выбрана ортография, она действует и на углах. Поэтому
название `TOP_NORTH_EAST` само по себе ещё не обещает изометрии.
На снимках гавани все двадцать наклонных или диагональных видов
перспективные.

[Рабочая плоскость](editor-camera.md) фиксирует ориентацию. Куб в этом
режиме скрыт. Чтобы снова обойти гавань, нужен режим **3D**.

## Откуда взяты снимки

Куб в углу редактора имеет свою маленькую `SceneView3D`. Её камера
заимствует только поворот рабочей камеры. Каждая область куба —
отдельный `PrimitiveItem3D`, включая треугольники букв. Эта геометрия
живёт в частной визуальной сцене виджета. Ни луч выбора сущности,
ни сохранение уровня к ней не обращаются.

Здесь показан выход `color_tonemapped` [редакторской цели](rendering-flat-viewport-target-model.md)
после каждого из 26 вызовов обработчика куба и завершения перехода.
Кадры сняты при разрешении 832 × 544 с [переводом линейного цвета в sRGB](https://mirmik.github.io/termin/diagnostics/pixels/).
Маленький кубик поверх снимка на странице показывает, какие грани
обращены к наблюдателю.

* [Сцена Port.scene](compass/Port.scene) состоит из стандартных мешей
  и материалов нового проекта. Для воспроизведения рабочего вида
  [файл камеры](compass/Port.scene.json) относится к
  `project_settings/.scene_editor_state/Port.scene.json`, если сама
  сцена лежит в корне проекта.
* [Положения и базисы всех 26 камер](compass/viewpoints.json) записаны
  в мировых координатах. `origin` — центр орбиты, `offset` — единичное
  направление от него к камере, `eye` — положение камеры.
  Поле `ortho_size` определяет масштаб только у ортографических кадров.

[Геометрия куба](https://github.com/mirmik/termin/blob/master/editor/termin-app/termin/editor_core/orientation_cube_geometry.py) ·
[Обработка щелчка](https://github.com/mirmik/termin/blob/master/editor/termin-app/termin/editor_native/orientation_cube.py) ·
[Контроллер орбиты](https://github.com/mirmik/termin/blob/master/engine/termin-components/termin-components-render/src/orbit_camera_controller.cpp) ·
[Выбор проекции](https://github.com/mirmik/termin/blob/master/editor/termin-app/cpp/termin/editor/editor_camera_component.cpp)
