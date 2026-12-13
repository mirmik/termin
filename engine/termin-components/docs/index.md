# Библиотеки компонентов

У одного объекта могут быть сетка, изображение и форма для столкновений.
Каждое из этих свойств полезно в отдельности. В программе для расчёта
столкновений камере нечего делать, а фонарь на дальнем берегу прекрасно
виден и без коллайдера. Поэтому у [сущности](../../termin-scene/docs/index.md)
есть набор компонентов. Связи с конкретными подсистемами живут в этих
тринадцати библиотеках.

| Пакет | За что отвечает |
| --- | --- |
| [`termin-components-mesh`](../termin-components-mesh/docs/index.md) | [`MeshComponent`](../../../docs/assets/meshes.md) даёт узлу геометрию, `ProceduralMeshComponent` — [способ её построить](../../../docs/geometry/procedural.md) |
| [`termin-components-render`](../termin-components-render/docs/index.md) | [`MeshRenderer`](../../../docs/render/items.md), [камера](../../../docs/render/camera.md), свет, [линии и надписи](../../../docs/render/annotations.md), [спрайты и карты](../../../docs/render/world2d.md) |
| [`termin-components-skeleton`](../termin-components-skeleton/docs/index.md) | [`SkeletonController`](../../../docs/animation/skeleton.md) связывает кости с сущностями |
| [`termin-components-animation`](../termin-components-animation/docs/index.md) | [`AnimationPlayer`](../../../docs/animation/player.md) выбирает клип и разрешает адреса дорожек в сцене |
| [`termin-components-tween`](../termin-components-tween/docs/index.md) | [`TweenManagerComponent`](../../../docs/animation/tween.md) продвигает плавные переходы вместе со сценой |
| [`termin-components-ui`](../termin-components-ui/docs/index.md) | `UIComponent` и `WorldUiSurfaceComponent` помещают документ [поверх кадра](../../../docs/interface/screen.md) или [в сам мир](../../../docs/interface/world-panel.md) |
| [`termin-components-voxels`](../termin-components-voxels/docs/index.md) | [Построение сетки](../../../docs/geometry/voxelize.md) из объектов, [решётка и её вид](../../../docs/geometry/voxel-display.md) в сцене |
| [`termin-components-foliage`](../termin-components-foliage/) | [Размещение и хранение экземпляров](../../../docs/geometry/foliage.md), параметры [движения на ветру](../../../docs/geometry/wind.md) |
| [`termin-components-collision`](../termin-components-collision/docs/index.md) | [`ColliderComponent`](../../../docs/physics/collider.md) связывает форму с узлом и пространственным индексом сцены |
| [`termin-components-physics`](../termin-components-physics/docs/index.md) | [`PhysicsWorldComponent` и `RigidBodyComponent`](../../../docs/physics/scene.md) для игровой физики |
| [`termin-components-kinematic`](../termin-components-kinematic/docs/index.md) | [Шарниры и перемещения](../../../docs/models/frames.md), общее дерево `ArticulationComponent`, [цепи Python](../../../docs/models/chain.md) |
| [`termin-components-physics-fem`](../termin-components-physics-fem/) | [`FEMPhysicsWorldComponent`](../../../docs/models/world.md), [приводы](../../../docs/models/motor.md), связи и показания расчётного мира |
| [`termin-components-physics-fem-ui`](../termin-components-physics-fem-ui/) | [Панель с показаниями](../../../docs/models/telemetry.md) расчёта. Читает данные мира и передаёт команды группе приводов |

## От библиотеки до экземпляра

`termin-components` — общий каталог. Библиотеки входят в [полный
SDK](../../../docs/districts/engine/sdk.md) по отдельности. Имя класса
в файле сцены позволяет найти [фабрику](../../../docs/districts/engine/registry.md).
Часть фабрик регистрируется в C++ при запуске, часть приходит вместе
с кодом Python. Если их набор не совпал с тем, на котором собирали сцену,
[неизвестный компонент](../../termin-scene/docs/unknown.md) ещё можно
сохранить и впоследствии восстановить.

[Все пакеты по назначению](../../../docs/modules.md#component-libraries) ·
[Состав Engine](../../../docs/districts/engine/toolbox.md) ·
[Решение об именах в исходниках](../../../docs/architecture/2026-03-15-canonical-naming.md)
