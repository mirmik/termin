# Одиннадцать пакетов Physics

Имя пакета отвечает на вопрос, в какой части репозитория искать
исходный код. У импорта Python и у CMake свои имена. Например,
в `termin-physics-world-qopt` есть строка `termin.qopt`.
С этой строкой обращаются к реестру реализаций мира.
У решателя квадратичных задач другой пакет и другой интерфейс.

## Форма, траектория и игровое тело

| Пакет в `physics/` | Где начинается работа |
| --- | --- |
| [`termin-collision`](https://github.com/mirmik/termin/tree/master/physics/termin-collision) | В Python формы лежат в `termin.colliders`, запросы в `termin.collision`. [Геометрия пары](https://mirmik.github.io/termin/termin-collision/algorithms/) работает без общего мира. [CollisionWorld](https://mirmik.github.io/termin/termin-collision/collision-world/) ведёт пространственный индекс. У [снимка контактов в C](https://mirmik.github.io/termin/termin-collision/c-api/) свой срок жизни |
| [`termin-navmesh`](https://github.com/mirmik/termin/tree/master/physics/termin-navmesh) | Из `termin.navmesh` доступны [ссылка на ресурс](../../navigation/asset.md) `TcNavMesh`, построитель Recast, запросы Detour и [полигоны Python](../../navigation/python.md). Тип данных должен подойти запросу |
| [`termin-physics`](https://github.com/mirmik/termin/tree/master/physics/termin-physics) | `termin.physics.RigidBody` хранит [состояние отдельного тела](../../physics/body.md). `PhysicsWorld` ведёт [список тел и шаг](../../physics/step.md). Связь со сценой добавляют [компоненты](../../physics/scene.md) |

## Механизм и уравнения движения

| Пакет | Что ему поручено |
| --- | --- |
| [`termin-qopt`](https://github.com/mirmik/termin/tree/master/physics/termin-qopt) | Интерфейсы C++ над представлениями матриц. [Равенства и неравенства](../../models/qp.md), [уровни приоритетов](../../models/hierarchy.md). Здесь же живут отдельные [библиотеки Python](../../models/python.md) `termin.linalg`, `termin.fem`, `termin.robot` |
| [`termin-robotics`](https://github.com/mirmik/termin/tree/master/physics/termin-robotics) | [Кинематика дерева, инерция](../../models/articulation.md) и [контроллеры](../../models/tasks.md). В `termin.robotics` есть `Articulation3D`, `VelocityHqpController3D` и `InverseDynamicsHqpController3D` |
| [`termin-physics-qopt`](https://github.com/mirmik/termin/tree/master/physics/termin-physics-qopt) | В C++ [DynamicsSystem](../../models/dynamics.md) объединяет тела и механизмы в один шаг. Участники вносят блоки в [систему уравнений](../../models/assembly.md). Здесь же находятся [трение](../../models/friction.md) и [приводы](../../models/rotors.md) |
| [`termin-pga`](https://github.com/mirmik/termin/tree/master/physics/termin-pga) | Исследовательские модули Python. У типа `termin.ga201.point.Point2` есть представление даже для [точки на бесконечности](../../models/plane.md). Для обычных массивов доступны `termin.geomalgo`, `termin.closest`, `termin.algeom` и `termin.solve` |

## Встраивание в сцену

| Пакет | Граница интерфейса |
| --- | --- |
| [`termin-physics-world`](https://github.com/mirmik/termin/tree/master/physics/termin-physics-world) | [WorldBackend и реестр фабрик](../../physics/backend.md) представляют мир в C++. Здесь определены описание модели, состояние, идентификаторы и сводка контактов |
| [`termin-physics-world-qopt`](https://github.com/mirmik/termin/tree/master/physics/termin-physics-world-qopt) | [Встроенная реализация](https://github.com/mirmik/termin/blob/master/physics/termin-physics-world-qopt/src/backend.cpp) с именем `termin.qopt`. Переводит тела, [пятна контакта](../../models/patches.md) и команды сцены в задачи `DynamicsSystem` |
| [`termin-physics-world-mujoco`](https://github.com/mirmik/termin/tree/master/physics/termin-physics-world-mujoco) | [Отдельно собираемый модуль](../../models/mujoco.md) с именем `mujoco`. Принимает описание мира, создаёт модель MuJoCo со своей геометрией и возвращает состояние того же интерфейса |
| [`termin-physics-fem`](https://github.com/mirmik/termin/tree/master/physics/termin-physics-fem) | [`termin.physics_fem`](https://github.com/mirmik/termin/blob/master/physics/termin-physics-fem/python/termin/physics_fem/__init__.py) открывает в Python нативные компоненты [расчётного мира](../../models/world.md) из Engine и [телеметрию](../../models/telemetry.md). Имена `ReferenceFEM…` оставлены для сопоставления с реализациями Python |

Файлы модели робота, преобразования сущностей и закон движения
привода встречаются в одном опыте. [Кому принадлежит каждая часть](boundaries.md)
особенно важно при замене реализации мира.
