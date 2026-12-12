# termin-components-collision

`ColliderComponent` строит локальный примитив и связывает его с
преобразованием сущности. Когда форма уже подготовлена, в
[мире сцены](../../../../physics/termin-collision/docs/collision-world.md)
зарегистрирован `AttachedCollider`. У компонента есть собственная
ревизия формы, отдельная от ревизии перемещения сущности.

[Поля компонента и построение формы](../../../../docs/physics/collider.md)
описывают размеры коробки, сферы и капсулы, смещение и два источника
выпуклой оболочки. API на C++ объявлен в
[`collider_component.hpp`](../components/collider_component.hpp).
В Python класс доступен как
`termin.colliders.collider_component.ColliderComponent`.

[Время жизни геометрии](../tests/test_script_mesh_collider_lifecycle.py)
· [Отладочные примитивы](../tests/test_collider_debug_geometry.cpp)
· [Динамика сцены](../../termin-components-physics/docs/index.md)
