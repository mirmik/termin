# Компоненты расчётного мира в Python

Через `termin.physics_fem` можно обратиться к состоянию физического
мира, в котором уже движутся тела загруженной сцены. Методы и поля
основных классов предоставляет модуль `_components_physics_fem_native`.
Код компонентов находится в
[`termin-components-physics-fem`](../../../engine/termin-components/termin-components-physics-fem/src/components.cpp).

| Имя в пакете | Назначение |
| --- | --- |
| `FEMPhysicsWorldComponent` | [Область мира и выбор реализации](../../../docs/models/world.md) |
| `FEMRigidBodyComponent` | Масса, инерция и исходное состояние отдельного тела |
| `FEMArticulationComponent` | Связь между механизмом и миром |
| `FEMArticulationMotorComponent` | [Команда и обратная связь](../../../docs/models/motor.md) |
| `FEMPhysicsTelemetry` | [Снимок показателей](../../../docs/models/telemetry.md) |

Тела передают в расчёт жёсткие позы. Масштаб, в том числе у предка,
мешает сборке. У отдельного шарнира с неподвижной опорой в файле сцены
тип `FEMFixedJointComponent`, между двумя телами — `FEMRevoluteJointComponent`.
Ни один из этих двух классов под таким именем из пакета Python не
экспортируется.

## Исследовательские модели

В том же [пространстве имён](../python/termin/physics_fem/__init__.py)
остались прежние реализации Python с приставкой `Reference`.
Это `ReferenceFEMPhysicsWorldComponent`, `ReferenceFEMRigidBodyComponent`,
`ReferenceFEMFixedJointComponent` и `ReferenceFEMRevoluteJointComponent`.
Они используют [модели на NumPy](../../../docs/models/python.md)
и предназначены для сопоставления алгоритмов. В штатной сцене типами
компонентов владеет нативный модуль.

[Проверка соответствия имён](../tests/test_physics_fem_api.py) ·
[Двойной маятник](../../../docs/models/pendulum.md)
