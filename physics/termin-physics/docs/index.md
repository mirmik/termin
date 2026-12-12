# termin-physics

Библиотека игровой динамики. Классы `termin::physics::RigidBody`
и `PhysicsWorld` доступны в [C++](../include/termin/physics/physics.hpp)
и [Python](../cpp/bindings/physics_bindings.cpp) через `termin.physics`.
Для геометрии используется [termin-collision](../../termin-collision/docs/index.md).
Пакет самостоятельный, без зависимости от стека QP и FEM.

* [Масса и инерция](../../../docs/physics/body.md). В `pose.lin`
  хранится центр масс. В `shape_pose().lin` — положение начала модели.
  `compute_mass_properties` возвращает `SpatialInertia3` в её осях.
* [Самостоятельный мир](../../../docs/physics/world.md).
  Регистрация тел, владение формами, массивы состояния и очистка.
* [Отскок по шагам](../../../docs/physics/step.md).
  Интегрирование, решение контактов, трение и поправка координат.
* [Связь со сценой](../../../docs/physics/scene.md).
  Этим занимается [termin-components-physics](../../../engine/termin-components/termin-components-physics/docs/index.md).
* [Два мира свободного падения](../../../docs/physics/backend.md).
  Интерфейс [WorldBackend](../../termin-physics-world/include/termin/physics_world/backend.hpp)
  предназначен для расчётных моделей с выбираемым решателем.
