# Кинематическая цепь Python

`KinematicChain3` выделяет путь от одной детали к основанию
в дереве `Transform3`. У этого пути два применения. По нему можно
изменить координаты пар, а можно спросить, как каждая из них влияет
на некоторую точку механизма. Точка вправе оказаться на другой ветви.

Это самостоятельное дерево объектов из `termin.kinematic`. Для него
не требуется сцена. У [компонентов сущностей](frames.md) моделью
всего дерева служит `Articulation3D`. Даже порядок координат у этих
двух API различается.

## Вход и выход пары

`Transform3` хранит жёсткую позу относительно родителя.
`global_pose()` даёт мировую позу, `relocate(pose)` меняет локальную,
`relocate_global(pose)` задаёт мировую. Вызов `child.set_parent(base)`
переносит узел к новому родителю с сохранением локальной позы.
Подчинить узел самому себе или потомку нельзя. При отказе
`ValueError` возникает до изменения дерева.

У `Rotator3` и `Actuator3` есть ещё один узел — `output`.
Собственное начало пары закреплено на её входе. Координата изменяет
позу выхода. Дочернюю пару конструктор присоединяет к выходу предыдущей
через `link`. Для обычной жёстко закреплённой детали разница видна
прямо в записи родителя.

* `Transform3(parent=hinge)` остаётся на входной стороне шарнира.
* `Transform3(parent=hinge.output)` поворачивается вместе с ним.

`set_coord` вычисляет движение как экспоненту винта, умноженного
на переданное число. У чистого поворота вокруг единичной оси
координата задаётся в радианах, у сдвига вдоль единичной оси —
в единицах длины. Эти конструкторы записывают полученную ось в винт
как есть. При длине оси 2 единичная координата даст удвоенное
перемещение. У компонентов сцены своя [шкала координаты](frames.md).

## Камера на соседней ветви

На поворотном столе две подачи. Инструмент выдвинут на два метра
вдоль X. Камера находится на отдельной направляющей в метре
от центра по Y. Цепь строится для инструмента.

```python
from termin.geombase import Vec3
from termin.kinematic import Actuator3, KinematicChain3, Rotator3, Transform3

base = Transform3()
table = Rotator3(axis=Vec3(0, 0, 1), parent=base)
feed = Actuator3(axis=Vec3(1, 0, 0), parent=table)
camera = Actuator3(axis=Vec3(0, 1, 0), parent=table)
chain = KinematicChain3(distal=feed.output, proximal=base)
chain.apply_coordinate_changes([2.0, 0.0])
camera.set_coord(1.0)

print(chain.translation_sensitivity_jacobian())
print(chain.translation_sensitivity_jacobian(camera.output))
print(chain.sensitivity_jacobian(base))
```

`units()` перечисляет все преобразования от `distal` до `proximal`
включительно, `kinunits()` оставляет только подвижные пары. При
пропущенном `proximal` путь заканчивается в корне. Если указан
узел вне этого пути, конструктор выдаёт `ValueError`.
Порядок столбцов, индекс `chain[i]` и приращения в
`apply_coordinate_changes` идут **от конца к основанию**.
Первым стоит ход подачи, вторым — угол стола.

| Чью скорость ищем | Единичная скорость подачи | Единичная скорость поворота |
| --- | --- | --- |
| Инструмент | `(1, 0, 0)` | `(0, 2, 0)` |
| Камера | `(0, 0, 0)` | `(−1, 0, 0)` |
| Основание | `(0, 0, 0)` | `(0, 0, 0)` |

Подача инструмента на камеру не действует. Поворот стола действует
на обе ветви. Для каждого столбца важно, лежит ли **выход** данной
пары на пути от интересующей точки к корню. Собственного столбца
направляющей камеры в выбранной цепи нет. Чтобы исследовать все
суставы сразу, удобнее [Якобиан всего дерева в Python](python.md) или
[его аналог у сочленения](articulation.md).

## В каких осях читать ответ

`sensitivity_twists(topbody, local_pose, basis)` возвращает список
`Screw3`. Точка определяется началом `local_pose` относительно
`topbody`. По умолчанию это начало `distal`. Аргумент `basis`
поворачивает оси, в которых записан ответ. Его перенос не сдвигает
саму исследуемую точку. При `basis=None` оси мировые.

В матричных методах те же первые два аргумента называются `body`
и `local`. У `sensitivity_jacobian` сначала идут три строки угловой
скорости, затем три строки линейной. Метод
`translation_sensitivity_jacobian` оставляет только последние три.
У цепи из жёстких преобразований без подвижных пар формы матриц
равны `6 × 0` и `3 × 0`. При изменении состава дерева саму цепь
нужно построить заново.

[Преобразования](https://github.com/mirmik/termin/blob/master/engine/termin-components/termin-components-kinematic/python/termin/kinematic/transform.py) ·
[Подвижные пары](https://github.com/mirmik/termin/blob/master/engine/termin-components/termin-components-kinematic/python/termin/kinematic/kinematic.py) ·
[Вычисление столбцов](https://github.com/mirmik/termin/blob/master/engine/termin-components/termin-components-kinematic/python/termin/kinematic/kinchain.py) ·
[Сверка с численной производной](https://github.com/mirmik/termin/blob/master/engine/termin-components/termin-components-kinematic/tests/kinematic_chain_test.py)
