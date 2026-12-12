# Слой растительности

На этой площадке растут 35 кустов. В сцене у них одна сущность,
один `FoliageLayerComponent` и один меш. Различия между кустами
записаны в отдельном файле. Для каждого достаточно знать, где он
посажен, куда растёт, насколько велик и как повёрнут вокруг своей оси.

<div class="termin-plates" data-start="0" data-label="Оси при импорте куста" markdown="1">

<figure data-label="Верх по Z" markdown="1">

![На серой площадке высажены семь рядов невысоких зелёных кустов.](plates/hedge-still.png)

<figcaption markdown="span">Оси из LowPolyBush.obj.meta. Макушки находятся на высоте 0,6 до применения масштаба каждого куста.</figcaption>
</figure>

<figure data-label="Обмен Y и Z" markdown="1">

![Кусты на тех же местах лежат на боку и частично скрыты под площадкой.](plates/hedge-default.png)

<figcaption markdown="span">Те же точки посадки и тот же OBJ при стандартных настройках импорта. Цвет, поворот слоя и камера не менялись.</figcaption>
</figure>

</div>

В [образце из репозитория](https://github.com/mirmik/termin/tree/master/examples/foliage-assets)
верх исходной модели направлен по Z. Это один из случаев, когда
настройки [импорта OBJ](../assets/meshes.md) видны сразу на всём
участке. При перестановке координат высота куста превратилась в его
длину по Y. Случайные повороты вокруг Z разложили побеги веером.
Повернуть весь участок, чтобы поднять их, уже не получится.

## Что принадлежит слою

| Поле в Python | Смысл |
| --- | --- |
| `foliage_uuid` | UUID набора точек. В инспекторе это `Foliage Data`, в данных сцены поле `foliage` с UUID |
| `prototype_mesh` | Одна индексированная геометрия `TcMesh` для всего слоя |
| `material` | Общий `TcMaterial`. Его фазы определяют участие в проходах отрисовки |
| `enabled` | Разрешение на отрисовку слоя |
| `layer_name` | Имя слоя, по умолчанию `foliage` |
| `scale_min`, `scale_max` | Диапазон масштаба новых экземпляров при работе [кистью](planting.md) |
| `prototype_height`, `wind_strength`, `motion_time` и остальные параметры движения | [Изгиб](wind.md), общий для всех экземпляров с поправкой на положение и высоту |

В [файле посадки](https://github.com/mirmik/termin/blob/master/examples/foliage-assets/Foliage/Bed.tfoliage)
нет ссылок на меш и материал. Для площадки выбраны
[LowPolyBush.obj](https://github.com/mirmik/termin/blob/master/examples/foliage-assets/Models/LowPolyBush.obj) с
[его осями](https://github.com/mirmik/termin/blob/master/examples/foliage-assets/Models/LowPolyBush.obj.meta) и
[материал на основе CookTorrancePBR](https://github.com/mirmik/termin/blob/master/examples/foliage-assets/Materials/LowPolyBush.material).
Если заменить прототип, на тех же местах могут вырасти другие растения.
Если два слоя ссылаются на один UUID расстановки, добавленный в набор
куст появится в обоих слоях.

## Запись об одном экземпляре

В Python исходные данные описывает `termin.foliage.FoliageInstance`.
Все координаты заданы **относительно слоя**.

| Поля | Начальное значение | Интерпретация |
| --- | --- | --- |
| `px`, `py`, `pz` | `(0, 0, 0)` | Положение корня |
| `nx`, `ny`, `nz` | `(0, 0, 1)` | Местное направление роста, обычно нормаль опоры |
| `yaw` | 0 | Поворот вокруг направления роста в радианах |
| `scale` | 1 | Равномерный масштаб данного прототипа |
| `seed` | 0 | Целое без знака, задаёт вариацию отклика на ветер |
| `variant` | 0 | При нулевом `seed` в расчёт передаётся `variant + 1`. Сам меш остаётся общим |

При подготовке буфера направление роста нормализуется. Для почти нулевой
длины берётся ось +Z. Вокруг неё строится пара поперечных осей, которую
затем поворачивает `yaw`. Направление используется и в расчёте
[отклонения от ветра](wind.md).

## Как масштабировать аллею

В этой короткой аллее три куста. Крайний вдвое меньше остальных.

```python
from uuid import uuid4
from termin.foliage import FoliageInstance, TcFoliageData

row = TcFoliageData.declare(str(uuid4()), "Row")
points = []
for i in range(3):
    plant = FoliageInstance()
    plant.px = 0.75 * i
    plant.seed = 10 + i
    points.append(plant)

assert row.set_instances(points)
assert row.instance_count == 3
copy = row.instances
copy[2].scale = 0.5
assert row.instances[2].scale == 1.0
assert row.set_instances(copy)
```

Свойство `instances` даёт копию списка вместе с копиями записей.
Изменение масштаба в ней становится видно всем владельцам
[ресурса](planting.md) только после `set_instances`.

Для размещения ряда в сцене нужны сущность `entity`, меш `bush_mesh`
и материал `leaves`. Ряд в примере существует в памяти текущего
процесса. Для повторного открытия сцены его UUID должен разрешаться
и в новом сеансе.

```python
from termin.foliage import FoliageLayerComponent

layer = FoliageLayerComponent()
layer.foliage_uuid = row.uuid
layer.prototype_mesh = bush_mesh
layer.material = leaves
layer.prototype_height = 0.6
entity.add_component(layer)
```

Теперь можно удвоить масштаб сущности слоя. Расстояние между корнями
увеличится с 0,75 до 1,5. Высота каждого из двух больших кустов
останется равной 0,6, маленького — 0,3.

Дело в том, что [реализация слоя](https://github.com/mirmik/termin/blob/master/engine/termin-components/termin-components-foliage/src/foliage_layer_component.cpp)
передаёт в программу две матрицы. Положение корня преобразует полный
[мировой базис](https://mirmik.github.io/termin/termin-scene/transforms/) с переносом. Вектор от корня
к вершине, уже повёрнутый и масштабированный по полям экземпляра,
получает только мировой поворот сущности. Так можно раздвинуть ряды,
сохранив размер растений, или вырастить все растения, сохранив шаг
посадки.

## Когда слой попадает в кадр

Для обычной отрисовки нужны непустой набор экземпляров, меш с индексами
и материал с подходящей фазой. На каждую выбранную фазу формируется
задание `TC_RENDER_ITEM_KIND_FOLIAGE_BATCH`. Для служебных проходов
получения глубины и идентификатора нужна позиция вершины, для
изображения нормалей нужна также нормаль. Идентификатор при выборе
относится к владельцу слоя.

Прототип в примере состоит из 60 треугольников. Одна команда
`draw_indexed_instanced` повторяет их 35 раз. В буфере устройства
на экземпляр приходится 48 байт. Три группы по четыре `float` содержат
позицию и угол, нормаль и начальное число, масштаб и резерв.
Это представление отличается от [40 байт на диске](planting.md).

В текущем пути каждый проход заново собирает и отправляет массив
целиком. Даже если камера видит только один край посадки, в команде
останутся все 35 экземпляров. Оценка [границ слоя](wind.md) доступна
коду приложения. Сборщик заданий её пока не использует.
