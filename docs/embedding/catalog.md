# Пакеты и цели CMake

Как узнать, что для `tgfx::termin_graphics2` нужен пакет
`termin_graphics`, а для `termin_display::window` ещё и компонент
`window`? В каждой строке здесь записана одна цель, которую удалось
подключить в отдельной программе. Имя пакета идёт в `find_package`,
полное имя цели вместе с `::` — в `target_link_libraries`.

```cmake
find_package(termin_display
    CONFIG REQUIRED COMPONENTS window)
target_link_libraries(app PRIVATE
    termin_display::window)
```

Указан [самый маленький профиль](profiles.md), в котором встретилась
цель. Это срез трёх установок Linux x86-64 с Python 3.14t.
В графических сборках включены SDL, OpenGL и Vulkan.
У другой сборки могут отсутствовать оконные цели, `tgfx::glad`
или Python. Для собственного расширения на nanobind есть
[отдельная форма вызова](extension.md).

<link rel="stylesheet" href="../../stylesheets/lookup.css">
<link rel="stylesheet" href="../catalog.css">
<div class="tcatalog" id="termin-catalog" markdown="1">
<div class="tcatalog-tools" hidden>
<label>Поиск по таблице<input type="search" placeholder="window, tgfx, график" autocomplete="off"></label>
<label>Поставка<select><option value="2">Full</option><option value="1">Graphics</option><option value="0">Core</option></select></label>
<output aria-live="polite"></output>
<span>Нажмите на имя цели, чтобы увидеть запись для CMake.</span>
</div>

## Core

Входят во все три профиля.

| Предмет | Пакет | Цель | Компонент |
| --- | --- | --- | --- |
| [Расширения](extension.md) | `nanobind` | `nanobind::nanobind-ft` | — |
| [Корень SDK](cmake.md) | `termin` | `termin::termin` | — |
| [Базовые типы](../core/values.md) | `termin_base` | `tcbase::termin_base` | — |
| [Вызовы](../core/events.md) | `termin_dispatch` | `termin_dispatch::termin_dispatch` | — |
| [Инспекция](../core/inspection.md) | `termin_inspect` | `termin_inspect::termin_inspect` | — |
| [Инспекция](../core/inspection.md) | `termin_inspect` | `termin_inspect::termin_inspect_python` | — |
| [Интерпретатор](python-host.md) | `termin_python_host` | `termin_python_host::termin_python_host` | — |

## Graphics

Добавляются к Core. Доступны и в полной поставке.

| Предмет | Пакет | Цель | Компонент |
| --- | --- | --- | --- |
| [Графики](../interface/plots.md) | `tcplot` | `tcplot::tcplot` | — |
| [График в виджете](../interface/plots3d.md) | `tcplot_gui_native` | `tcplot_gui_native::tcplot_gui_native` | — |
| [Ключи](../animation/clip.md) | `termin_animation` | `termin_animation::termin_animation` | — |
| [Модели](../assets/glb.md) | `termin_glb` | `termin_glb::termin_glb` | — |
| [Устройство](../render/devices.md) | `termin_graphics` | `tgfx::glad` | — |
| [Устройство](../render/devices.md) | `termin_graphics` | `tgfx::termin_graphics` | — |
| [Устройство](../render/devices.md) | `termin_graphics` | `tgfx::termin_graphics_binding_policy` | — |
| [Устройство](../render/devices.md) | `termin_graphics` | `tgfx::termin_graphics2` | — |
| [Интерфейс](../interface/host.md) | `termin_gui_native` | `termin_gui_native::document_renderer` | — |
| [Интерфейс](../interface/host.md) | `termin_gui_native` | `termin_gui_native::offscreen` | — |
| [Интерфейс](../interface/host.md) | `termin_gui_native` | `termin_gui_native::termin_gui_native` | — |
| [Интерфейс](../interface/host.md) | `termin_gui_native` | `termin_gui_native::window_adapter` | `window_adapter` |
| [Интерфейс](../interface/host.md) | `termin_gui_native` | `termin_gui_native::window_input` | `window_input` |
| [Изображения](../assets/textures.md) | `termin_image` | `termin_image::termin_image` | — |
| [Материалы](../render/materials.md) | `termin_materials` | `termin_materials::termin_materials` | — |
| [Сетки](../assets/meshes.md) | `termin_mesh` | `tmesh::termin_mesh` | — |
| [Граф узлов](../interface/nodes.md) | `termin_nodegraph` | `termin_nodegraph::core` | — |
| [Граф узлов](../interface/nodes.md) | `termin_nodegraph` | `termin_nodegraph::ui` | `ui` |
| [Граф проходов](../render/frame-graph.md) | `termin_render_core` | `termin_render_core::termin_render_core` | — |
| [Скелет](../animation/skeleton.md) | `termin_skeleton` | `termin_skeleton::termin_skeleton` | — |
| [Визуальная сцена](../render/visual-scene.md) | `termin_visual_scene` | `termin_visual_scene::termin_visual_scene` | — |
| [Окно](../render/windows.md) | `termin_window` | `termin_window::termin_window` | — |

## Full

Встречаются только в полном профиле.

| Предмет | Пакет | Цель | Компонент |
| --- | --- | --- | --- |
| [Звук](../audio/clip.md) | `termin_audio` | `termin_audio::termin_audio` | — |
| [Запуск](../engine/headless.md) | `termin_bootstrap` | `termin_bootstrap::termin_bootstrap` | — |
| [Столкновения](https://mirmik.github.io/termin/termin-collision/) | `termin_collision` | `termin_collision::termin_collision` | — |
| [Проигрыватель](../animation/player.md) | `termin_components_animation` | `termin_components_animation::termin_components_animation` | — |
| [Коллайдеры](../physics/collider.md) | `termin_components_collision` | `termin_components_collision::termin_components_collision` | — |
| [Растительность](../geometry/foliage.md) | `termin_components_foliage` | `termin_components_foliage::termin_components_foliage` | — |
| [Кинематика](../models/articulation.md) | `termin_components_kinematic` | `termin_components_kinematic::termin_components_kinematic` | — |
| [Сетка в сцене](../assets/meshes.md) | `termin_components_mesh` | `termin_components_mesh::termin_components_mesh` | — |
| [Твёрдые тела](../physics/scene.md) | `termin_components_physics` | `termin_components_physics::termin_components_physics` | — |
| [Расчётный мир](../models/world.md) | `termin_components_physics_fem` | `termin_components_physics_fem::termin_components_physics_fem` | — |
| [Измерения](../models/telemetry.md) | `termin_components_physics_fem_ui` | `termin_components_physics_fem_ui::termin_components_physics_fem_ui` | — |
| [Рисование](../render/items.md) | `termin_components_render` | `termin_components_render::termin_components_render` | — |
| [Скелет в сцене](../animation/skeleton.md) | `termin_components_skeleton` | `termin_components_skeleton::termin_components_skeleton` | — |
| [Панель в сцене](../interface/screen.md) | `termin_components_ui` | `termin_components_ui::termin_components_ui` | — |
| [Тела](../geometry/solids.md) | `termin_csg` | `tcsg::termin_csg` | — |
| [Дисплей](../render/viewports.md) | `termin_display` | `termin_display::termin_display` | — |
| [Дисплей](../render/viewports.md) | `termin_display` | `termin_display::window` | `window` |
| [Такт](../engine/loop.md) | `termin_engine` | `termin_engine::termin_engine` | — |
| [Профилировщик](../diagnostics/capture.md) | `termin_frame_profiler` | `termin_frame_profiler::termin_frame_profiler` | — |
| [Профилировщик](../diagnostics/capture.md) | `termin_frame_profiler` | `termin_frame_profiler::termin_frame_profiler_local` | — |
| [Протокол](../diagnostics/graph-remote.md) | `termin_framegraph_remote` | `termin_framegraph_remote::termin_framegraph_remote` | — |
| [Клиент](../diagnostics/graph-remote.md) | `termin_framegraph_remote_client` | `termin_framegraph_remote_client::termin_framegraph_remote_client` | — |
| [Сервер](../diagnostics/graph-remote.md) | `termin_framegraph_remote_target` | `termin_framegraph_remote_target::termin_framegraph_remote_target` | — |
| [Ввод](../interface/routing.md) | `termin_input` | `termin_input::termin_input` | — |
| [Свет](../render/lighting.md) | `termin_lighting` | `termin_lighting::termin_lighting` | — |
| [Перезагружаемые модули](https://mirmik.github.io/termin/termin-modules/) | `termin_modules` | `termin_modules::reloadable` | — |
| [Модули](https://mirmik.github.io/termin/termin-modules/) | `termin_modules` | `termin_modules::termin_modules` | — |
| [Модули](https://mirmik.github.io/termin/termin-modules/) | `termin_modules` | `termin_modules::termin_modules_python` | — |
| [Навигация](../navigation/detour.md) | `termin_navmesh` | `termin_navmesh::Detour` | — |
| [Навигация](../navigation/detour.md) | `termin_navmesh` | `termin_navmesh::Recast` | — |
| [Навигация](../navigation/detour.md) | `termin_navmesh` | `termin_navmesh::termin_navmesh` | — |
| [Навигация](../navigation/detour.md) | `termin_navmesh` | `termin_navmesh::termin_navmesh_components` | — |
| [Динамика](../physics/world.md) | `termin_physics` | `termin_physics::termin_physics` | — |
| [Уравнения](../models/dynamics.md) | `termin_physics_qopt` | `termin_physics_qopt::termin_physics_qopt` | — |
| [Мир физики](../physics/backend.md) | `termin_physics_world` | `termin_physics_world::termin_physics_world` | — |
| [Расчётный мир](../models/world.md) | `termin_physics_world_qopt` | `termin_physics_world_qopt::termin_physics_world_qopt` | — |
| [Префаб](../assets/prefabs.md) | `termin_prefab` | `termin_prefab::termin_prefab` | — |
| [Удалённый профиль](../diagnostics/remote.md) | `termin_profiler_remote` | `termin_profiler_remote::termin_profiler_remote` | — |
| [Оптимизация](../models/qp.md) | `termin_qopt` | `termin_qopt::termin_qopt` | — |
| [Кадр](../render/frame.md) | `termin_render` | `termin_render::termin_render` | — |
| [Проходы](../render/pipelines.md) | `termin_render_passes` | `termin_render_passes::termin_render_passes` | — |
| [Робототехника](../models/chain.md) | `termin_robotics` | `termin_robotics::termin_robotics` | — |
| [Загрузка пакета](../engine/package.md) | `termin_runtime` | `termin_runtime::termin_runtime` | — |
| [Сцена](https://mirmik.github.io/termin/termin-scene/) | `termin_scene` | `termin_scene::termin_scene` | — |
| [Воксели](../geometry/grid.md) | `termin_voxels` | `termin_voxels::termin_voxels` | — |

</div>
<script src="../catalog.js" defer></script>

## Что проверено

[Проверка таблицы](catalog.py) читает её прямо из
[исходной страницы](https://github.com/mirmik/termin/blob/master/docs/embedding/catalog.md).
Для каждой строки она создаёт проект с пустым `main`, находит пакет
и компонует исполняемый файл. Так можно поймать ссылку на
отсутствующую цель даже в зависимостях самой библиотеки. Вызовы
функций каждой библиотеки проверяются отдельно в предметных статьях.

```bash
python3 docs/embedding/catalog.py sdk-core sdk-graphics sdk
```

`termin::termin` подключает базовую библиотеку. Например, для загрузки
сцены из [пакета приложения](../engine/package.md) нужна отдельная
`termin_runtime::termin_runtime`. У пакета может быть и обратное
свойство. `termin_gui_native` отдаёт несколько целей сразу, а оконные
адаптеры подключаются по запросу. Столбец «Компонент» показывает,
когда к вызову для **данной** цели надо добавить `COMPONENTS`.

[Поиск пакетов и зависимостей](cmake.md) ·
[Оконный компонент дисплея](https://github.com/mirmik/termin/blob/master/engine/termin-display/cmake/termin_displayConfig.cmake.in) ·
[Компоненты GUI](https://github.com/mirmik/termin/blob/master/graphics/termin-gui-native/cmake/termin_gui_nativeConfig.cmake.in) ·
[Два слоя графа узлов](https://github.com/mirmik/termin/blob/master/graphics/termin-nodegraph/cmake/termin_nodegraphConfig.cmake.in)
