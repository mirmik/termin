# Ротор и электрическая цепь

По измеренному току идеального двигателя известен момент на валу.
По скорости вала известно напряжение. Поэтому даже в простейшей
схеме данные идут в обе стороны. Более того, при неизменном токе
напряжение будет расти по мере разгона.

В `termin.fem` эту связь выражает `DCMotor`. К двум электрическим
узлам он присоединяет плоское тело `RigidBody2D`. Знак тока считается
положительным от первого узла ко второму. Третья компонента локальной
скорости тела — угловая скорость вала.

```text
V₁ − V₂ = k_e · ω      k_e в вольтах на радиан в секунду
M       = k_t · i      k_t в ньютон-метрах на ампер
```

Оба коэффициента по умолчанию равны 0,1. Сопротивления обмотки в
уравнениях нет. Если оно существенно, в цепь вводят `Resistor`.
Сценовый [привод сочленения](motor.md) получает механическую команду
и обходится без модели электрической цепи.

## Один момент времени

Пусть источник поддерживает ток 2 А. Ротор с моментом инерции
0,25 кг·м² уже вращается со скоростью 4 рад/с. При обоих коэффициентах
0,5 напряжение на клеммах равно 2 В, а момент равен 1 Н·м.
Легко сверить баланс. Источник отдаёт `2 В × 2 А = 4 Вт`, на валу
в этот момент `1 Н·м × 4 рад/с = 4 Вт`.

```python
import numpy as np
from termin.fem import DCMotor
from termin.fem.dynamic_assembler import DynamicMatrixAssembler
from termin.fem.electrical_2 import CurrentSource, ElectricalNode, Ground
from termin.fem.inertia2d import SpatialInertia2D
from termin.fem.multibody2d_3 import RigidBody2D

system = DynamicMatrixAssembler()
rotor = RigidBody2D(SpatialInertia2D(1.0, 0.25), gravity=[0, 0], assembler=system)
rotor.velocity_var.set_value(np.array([0.0, 0.0, 4.0]))

a, b = ElectricalNode("A"), ElectricalNode("B")
Ground(b, assembler=system)
CurrentSource(a, b, 2.0, assembler=system)
DCMotor(a, b, rotor, k_e=0.5, k_t=0.5, assembler=system)

blocks = system.assemble_electromechanic_domain()
matrix, rhs, names = system.assemble_extended_system_for_electromechanic(blocks)
solution = np.linalg.solve(matrix, rhs)
print(list(zip(names, solution.tolist())))
```

В расчёте нет тяжести, центр масс совпадает с началом тела. Система
содержит семь неизвестных. Порядок в решении определён группой
переменной и порядком её регистрации внутри группы.

| Строки результата | Значения | Как прочитать |
| --- | --- | --- |
| `B`, `A` | 0, 2 | Потенциалы в вольтах. Первым зарегистрирован заземлённый узел |
| `lambda_ground`, `i_motor` | 0, 2 | Через заземление ток не течёт. Ток источника полностью вернулся через двигатель |
| `rbody2d_acc_x`, `rbody2d_acc_y`, `rbody2d_acc_z` | 0, 0, 4 | Два линейных ускорения в плоскости и угловое ускорение в рад/с² |

Буква `z` в последнем имени взята из общего перечня суффиксов
`Variable`. Здесь это третья величина тройки `(aₓ, aᵧ, α)`.
Ни одна функция в примере не продвигает модель по времени. Получена
производная в заданном состоянии. Если повторить расчёт при 8 рад/с,
напряжение удвоится, ускорение останется равным 4 рад/с².

## Состав матрицы

`DynamicMatrixAssembler` ведёт отдельную нумерацию для каждой группы.
Метод `index_map_by_tag` принимает, например, `"voltage"` или
`"current"`. Нулевой индекс в этих двух таблицах означает разные
неизвестные. Точное положение в полной системе появляется при сборке.

1. `assemble_electromechanic_domain()` создаёт словарь блоков.
   Проводимость связывает потенциалы и токи, матрица масс связывает
   ускорения и силы. Вклад двигателя попадает также в две прямоугольные
   матрицы с одной строкой на компоненту движения и столбцом на ток.
2. `assemble_extended_system_for_electromechanic(blocks)` собирает
   матрицу, правую часть и подписи. Ток входит в уравнение вращения
   с коэффициентом `−k_t` слева. Для обратной ЭДС сборщик умножает
   транспонированный блок связи на уже известный вектор скоростей.
   Так в правой части уравнения ветви оказывается `k_e · ω`.
3. При наличии механических связей после ускорений в системе стоят
   их реакции, группа `force`. В нашем опыте эта группа пуста.

Для одной цепи есть `assemble_electric_domain()` и
`assemble_extended_system_for_electric()`. Модели источников,
резистора, индуктивности и конденсатора находятся в
[`electrical_2`](https://github.com/mirmik/termin/blob/master/physics/termin-qopt/python/termin/fem/electrical_2.py).
В механике отдельно реализованы [плоские](https://github.com/mirmik/termin/blob/master/physics/termin-qopt/python/termin/fem/multibody2d_3.py)
и [пространственные](https://github.com/mirmik/termin/blob/master/physics/termin-qopt/python/termin/fem/multibody3d_3.py)
тела. Связь `DCMotor` использует именно плоский порядок координат.

[Двигатель](https://github.com/mirmik/termin/blob/master/physics/termin-qopt/python/termin/fem/electromechanic_2.py) ·
[Сборщик](https://github.com/mirmik/termin/blob/master/physics/termin-qopt/python/termin/fem/dynamic_assembler.py) ·
[Проверка семи неизвестных](https://github.com/mirmik/termin/blob/master/physics/termin-qopt/tests/fem/test_dc_motor.py) ·
[Статическая задача](finite-elements.md)
