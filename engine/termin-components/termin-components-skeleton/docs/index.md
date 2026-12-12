# termin-components-skeleton

[Контроллер скелета](../../../../docs/animation/skeleton.md) связывает
`TcSkeleton` с массивом сущностей костей. В Python он доступен через
`from termin.skeleton_components import SkeletonController`.

`SkeletonController::update_skeleton_instance` каждый раз заполняет
рабочий массив текущими мировыми матрицами. Память используется повторно,
значения пересчитываются. Это важно при переходе назад во времени и при
рисовании двух мешей с разными корнями через один контроллер.

Контроллер хранит последовательность имён костей на момент привязки.
После несовместимой замены ресурса приложение должно передать
новое соответствие через `set_bone_entities`. Пропущенная сущность
увидится в Python как `None` на своём месте. Нельзя сдвигать следующие
ссылки, чтобы закрыть пропуск.

[Контроллер](../src/skeleton_controller.cpp) ·
[Python](../cpp/bindings/skeleton_component_module.cpp) ·
[Ресурс и экземпляр](../../../../graphics/termin-skeleton/docs/index.md) ·
[Меш с деформацией](../../termin-components-render/src/skinned_mesh_renderer.cpp) ·
[Проигрыватель](../../termin-components-animation/docs/index.md)
