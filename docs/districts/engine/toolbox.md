# Тридцать шесть пакетов Engine

Имена в левом столбце ведут к исходному коду. Справа указаны объекты,
по которым пакет удобно опознать в работающей программе. У библиотек
компонентов есть общий каталог `engine/termin-components/`. Сам этот
каталог в число 36 не входит.

## Сцена и время

| Пакет | Назначение |
| --- | --- |
| [`termin-scene`](https://github.com/mirmik/termin/tree/master/engine/termin-scene) | [Пул сущностей и дескрипторы](https://mirmik.github.io/termin/termin-scene/handles/), преобразования, [регистрация и вызовы компонентов](https://mirmik.github.io/termin/termin-scene/lifecycle/), расширения. В Python — `termin.scene` |
| [`termin-engine`](https://github.com/mirmik/termin/tree/master/engine/termin-engine) | [`EngineCore`](../../engine/loop.md), `SceneManager`, `RenderingManager` и [контроллер мира](../../engine/world.md). В Python — `termin.engine` |
| [`termin-bootstrap`](https://github.com/mirmik/termin/tree/master/engine/termin-bootstrap) | [`bootstrap_runtime`, `bootstrap_player`, `bootstrap_editor`](sdk.md) готовят общие реестры процесса. Есть парные функции завершения |
| [`termin-runtime`](https://github.com/mirmik/termin/tree/master/engine/termin-runtime) | `RuntimePackageReader` и [`RuntimePackageLoader`](../../engine/package.md) в C++. Чтение [каталога или блока байтов](../../engine/reader.md), восстановление ресурсов и сцен |
| [`termin-modules`](https://github.com/mirmik/termin/tree/master/engine/termin-modules) | [Загрузка кода проекта](https://mirmik.github.io/termin/termin-modules/), зависимости, начало и конец жизни модуля, [повторная загрузка](https://mirmik.github.io/termin/termin-modules/lifecycle/) |

[Два катера](cutters.md) обходятся без игрового сеанса, каталога
проектных сцен и окон. Для [смены комнаты](../../engine/world.md)
понадобится сеанс и связь каждой комнаты с миром.

## Данные, из которых собрана сцена

| Пакет | Назначение |
| --- | --- |
| [`termin-assets`](https://github.com/mirmik/termin/tree/master/engine/termin-assets) | `termin_assets` задаёт [каталог и реестры](../../assets/index.md), общий интерфейс поставщиков, наблюдение за файлами и отправку уведомлений |
| [`termin-default-assets`](https://github.com/mirmik/termin/tree/master/engine/termin-default-assets) | В `termin.default_assets` живут [штатные поставщики](../../assets/import.md) по видам ресурсов. Например, регистрация [меша из GLB](../../assets/glb.md) |
| [`termin-stdlib`](https://github.com/mirmik/termin/tree/master/engine/termin-stdlib) | [Материалы, шейдеры, интерфейсы и графы SDK](https://github.com/mirmik/termin/blob/master/engine/termin-stdlib/docs/index.md). `termin.stdlib.sync_stdlib` переносит их в проект |
| [`termin-prefab`](https://github.com/mirmik/termin/tree/master/engine/termin-prefab) | [Определение и экземпляр](../../assets/prefabs.md). Связь между `source_id` и объектами созданного дерева, [местные правки](../../assets/overrides.md) |

У [пакета приложения](https://mirmik.github.io/termin/termin-app/project-build-manifest/)
другая задача. Готовые данные для него отбирает `termin-project-build`
из района Editor.

## Изображение, ввод и звук

| Пакет | Назначение |
| --- | --- |
| [`termin-display`](https://github.com/mirmik/termin/tree/master/engine/termin-display) | [`Display`, прямоугольник `Viewport`](../../render/viewports.md), связь с поверхностью и первый выбор получателя ввода |
| [`termin-input`](https://github.com/mirmik/termin/tree/master/engine/termin-input) | [Передача события обработчику](../../interface/routing.md), [устройства и пространственный ввод](https://github.com/mirmik/termin/blob/master/engine/termin-input/docs/index.md) |
| [`termin-lighting`](https://github.com/mirmik/termin/tree/master/engine/termin-lighting) | [Параметры освещения сцены](../../render/lighting.md) и типы источников. В Python — `termin.lighting` |
| [`termin-render`](https://github.com/mirmik/termin/tree/master/engine/termin-render) | От [сущностей к командам рисования](../../render/items.md), параметры сцены, [план вывода](../../render/viewports.md) и [видимость](../../render/visibility.md) |
| [`termin-render-passes`](https://github.com/mirmik/termin/tree/master/engine/termin-render-passes) | [Штатные проходы](../../render/pipelines.md) отрисовки, [теней](../../render/shadows.md) и [отложенного освещения](../../render/deferred.md) |
| [`termin-audio`](https://github.com/mirmik/termin/tree/master/engine/termin-audio) | [Клип и голос](../../audio/clip.md), микшер, [источник и слушатель](../../audio/source.md). Звук можно [получить и без аудиоустройства](../../audio/bells.md) |

## Компоненты сущностей

У всех тринадцати пакетов есть общая зависимость от модели сцены.
Но устанавливаются они по-разному. Например, у `termin-components-tween`
в проекте есть пакет Python, а у `termin-components-render` есть
и нативная библиотека со своей [целью CMake](../../embedding/catalog.md).

| Пакет | Назначение |
| --- | --- |
| [`termin-components-mesh`](https://github.com/mirmik/termin/tree/master/engine/termin-components/termin-components-mesh) | [`MeshComponent`](../../assets/meshes.md) даёт узлу геометрию, `ProceduralMeshComponent` — [способ её построить](../../geometry/procedural.md) |
| [`termin-components-render`](https://github.com/mirmik/termin/tree/master/engine/termin-components/termin-components-render) | [`MeshRenderer`](../../render/items.md), [камера](../../render/camera.md), свет, [линии и надписи](../../render/annotations.md), [спрайты и карты](../../render/world2d.md) |
| [`termin-components-skeleton`](https://github.com/mirmik/termin/tree/master/engine/termin-components/termin-components-skeleton) | [`SkeletonController`](../../animation/skeleton.md) связывает кости с сущностями |
| [`termin-components-animation`](https://github.com/mirmik/termin/tree/master/engine/termin-components/termin-components-animation) | [`AnimationPlayer`](../../animation/player.md) выбирает клип и разрешает адреса дорожек в сцене |
| [`termin-components-tween`](https://github.com/mirmik/termin/tree/master/engine/termin-components/termin-components-tween) | [`TweenManagerComponent`](../../animation/tween.md) продвигает плавные переходы вместе со сценой |
| [`termin-components-ui`](https://github.com/mirmik/termin/tree/master/engine/termin-components/termin-components-ui) | `UIComponent` и `WorldUiSurfaceComponent` помещают документ [поверх кадра](../../interface/screen.md) или [в сам мир](../../interface/world-panel.md) |
| [`termin-components-voxels`](https://github.com/mirmik/termin/tree/master/engine/termin-components/termin-components-voxels) | [Построение сетки](../../geometry/voxelize.md) из объектов, [решётка и её вид](../../geometry/voxel-display.md) в сцене |
| [`termin-components-foliage`](https://github.com/mirmik/termin/tree/master/engine/termin-components/termin-components-foliage) | [Размещение и хранение экземпляров](../../geometry/foliage.md), параметры [движения на ветру](../../geometry/wind.md) |
| [`termin-components-collision`](https://github.com/mirmik/termin/tree/master/engine/termin-components/termin-components-collision) | [`ColliderComponent`](../../physics/collider.md) связывает форму с узлом и пространственным индексом сцены |
| [`termin-components-physics`](https://github.com/mirmik/termin/tree/master/engine/termin-components/termin-components-physics) | [`PhysicsWorldComponent` и `RigidBodyComponent`](../../physics/scene.md) для игровой физики |
| [`termin-components-kinematic`](https://github.com/mirmik/termin/tree/master/engine/termin-components/termin-components-kinematic) | [Шарниры и перемещения](../../models/frames.md), общее дерево `ArticulationComponent`, [цепи Python](../../models/chain.md) |
| [`termin-components-physics-fem`](https://github.com/mirmik/termin/tree/master/engine/termin-components/termin-components-physics-fem) | [`FEMPhysicsWorldComponent`](../../models/world.md), [приводы](../../models/motor.md), связи и показания расчётного мира |
| [`termin-components-physics-fem-ui`](https://github.com/mirmik/termin/tree/master/engine/termin-components/termin-components-physics-fem-ui) | [Панель с показаниями](../../models/telemetry.md) расчёта. Читает данные мира и передаёт команды группе приводов |

## Геометрия

| Пакет | Назначение |
| --- | --- |
| [`termin-csg`](https://github.com/mirmik/termin/tree/master/engine/termin-csg) | [`Solid`](../../geometry/solids.md), булевы операции и [описание построения](../../geometry/document.md) |
| [`termin-voxels`](https://github.com/mirmik/termin/tree/master/engine/termin-voxels) | [Индексы и координаты ячеек](../../geometry/grid.md), [файл `.voxels`](../../geometry/voxel-file.md) и операции над самой сеткой |

Для [куста на краю склона](../../geometry/planting.md) понадобится
пакет компонентов растительности. Правила размещения, исходный
меш, данные экземпляров и шейдер ветра имеют разных владельцев.

## Как посмотреть на работу движка

У профиля и снимка прохода разные данные, сеансы, участники и команды.
То, что окно профайлера уже принимает кадры, ничего не говорит
о подключении отладчика графа.

| Пакет | Назначение |
| --- | --- |
| [`termin-profiler`](https://github.com/mirmik/termin/tree/master/engine/termin-profiler) | [Отдельное окно и командная строка](../../diagnostics/remote.md) для чтения удалённого профиля |
| [`termin-profiler-remote`](https://github.com/mirmik/termin/tree/master/engine/termin-profiler-remote) | [Передача измерений](../../diagnostics/remote.md) между `RemoteProfilerTarget` и `RemoteProfilerClient` |
| [`termin-frame-profiler`](https://github.com/mirmik/termin/tree/master/engine/termin-frame-profiler) | [Источник записей и `FrameProfilerController`](../../diagnostics/panels.md) для локальных и удалённых кадров |
| [`termin-framegraph-remote`](https://github.com/mirmik/termin/tree/master/engine/termin-framegraph-remote) | [Протокол обмена](https://github.com/mirmik/termin/blob/master/engine/termin-framegraph-remote/docs/index.md) отладчика графа. Сведения о проходах, команды и снимки |
| [`termin-framegraph-remote-target`](https://github.com/mirmik/termin/tree/master/engine/termin-framegraph-remote-target) | `RemoteFrameGraphTarget` принимает запросы на стороне приложения. [Снимок готовит поток отрисовки](../../diagnostics/graph-remote.md) |
| [`termin-framegraph-remote-client`](https://github.com/mirmik/termin/tree/master/engine/termin-framegraph-remote-client) | [Рабочее место](https://github.com/mirmik/termin/blob/master/engine/termin-framegraph-remote-client/docs/index.md) отправляет запросы и получает описания и кадры от целевого процесса |

[Границы Engine](boundaries.md) · [Что искать в SDK](sdk.md) ·
[Общий указатель пакетов](../../modules.md)
