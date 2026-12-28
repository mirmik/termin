# Имена пакетов Python {#python-package-naming}

Один каталог `termin/glb/` в готовом SDK собран из двух колёс.
Файл `__init__.py` поставляет `termin-glb`, а соседний `native.py`
попадает туда из `termin-glb-native`. Оба пакета есть в Graphics.
Третий участник [импорта GLB](assets/glb.md), который умеет создать
сущности сцены, появляется только в полном SDK.

В разговоре все три можно назвать импортёром. Для сборщика и для
Python это три разных адреса.

| Что нужно | Куда смотреть на примере адаптера |
| --- | --- |
| Исправить создание сущности | [`editor/termin-glb-adapters`](modules.md#termin-glb-adapters) в исходном дереве |
| Записать зависимость в `install_requires` | Имя дистрибутива `termin-glb-adapters` |
| Воспользоваться модулем из кода | `import termin.glb_adapters` |

## Как связаны имена {#policy}

[Манифест](https://github.com/mirmik/termin/blob/master/build-system/packages.json) связывает путь пакета
с именем дистрибутива. Порядок важен. Если одна библиотека Termin
объявила другую своей зависимостью, поставщик должен попасть в список
раньше потребителя. При [сопоставлении имён](https://github.com/mirmik/termin/blob/master/core/termin-build-tools/termin_build/package_manifest.py#L217)
дистрибутивов регистр не учитывается, а последовательность точек,
дефисов и подчёркиваний заменяется одним дефисом. Поэтому файл
`termin_graphics_core-…whl` соответствует имени `termin-graphics-core`.

В `import` точка отделяет дочерний модуль. У `termin.graphics`
и `termin.graphics.mcp` разные владельцы. Заменив точку подчёркиванием,
можно получить совсем другое имя. Например, `termin.modules` и
`termin_modules` с точки зрения Python никак не связаны.
Второе имя поставляет [`termin-modules`](https://mirmik.github.io/termin/termin-modules/).

В коде используйте модуль из [указателя дистрибутивов](#inventory)
напрямую. Если класс переехал, обновите места вызова. Цепочка повторных
экспортов через старые пакеты затрудняет поиск владельца и может
добавить зависимость в поставку.

У нового пакета принято давать последнему каталогу и дистрибутиву
одно имя с префиксом `termin-`. В текущем списке четыре исключения.

| Каталог | Дистрибутив в SDK |
| --- | --- |
| `termin-nanobind-sdk` | `termin-nanobind` |
| `termin-graphics` | `termin-graphics-core`. Имя `termin-graphics` занято [отдельным колесом со всем продуктом Graphics](embedding/graphics.md) |
| `tcplot` | `termin-plot` |
| `tcplot-gui-native` | `termin-plot-gui-native` |

## Как проверить установленный файл {#validation}

[Небольшой сценарий](building/owners.py) читает описи установленных
дистрибутивов через `importlib.metadata`. Искомые модули ему загружать
не требуется. Команда из корня репозитория после `task build` покажет
трёх владельцев и один модуль, для которого нет записи.

```bash
sdk/bin/termin_python -I docs/building/owners.py \
  termin.glb termin.glb.native termin.glb_adapters termin.editor
```

Для `termin.editor` это нормальный результат. Сам редактор попадает
в `site-packages` из [набора файлов приложения](https://github.com/mirmik/termin/blob/master/build-system/application-python-payloads.json),
как и `termin.launcher` с `termin.scene_preview`. Установка
[всех библиотечных колёс](sdk-python-wheelhouse.md) их не добавит.

Сценарий ищет точное имя файла модуля или `__init__` среди исходников
Python и расширений текущего интерпретатора. У общего пространства имён
без `__init__.py` такого файла может не быть. Если запись есть, а сам
файл исчез с диска, это будет отмечено отдельно. При работе
[с исходниками поверх SDK](building/overlay.md) место, откуда
интерпретатор фактически взял модуль, лучше проверить через `__file__`.

## Указатель дистрибутивов {#inventory}

В таблице сохранён порядок манифеста. [Профиль](embedding/profiles.md)
[отбирает из него строки](https://github.com/mirmik/termin/blob/master/core/termin-build-tools/termin_build/sdk_profiles.py#L310)
без перестановок. В проверенных настольных сборках Core установлено
6 дистрибутивов Termin, в Graphics — 23, в Full — 64.
У [навигации](modules.md#termin-navmesh) включён Recast.

В последнем столбце приведены имена для импорта, включая
[описания компонентов](modules.md?find=termin-components-).
Например, `termin_skeleton_component_specs` поставляется вместе
с `termin.skeleton_components`. Для установки обоих достаточно одной
записи `termin-components-skeleton` в зависимостях. Отдельная
библиотека `termin-skeleton` позволяет работать с позой без сцены.

<link rel="stylesheet" href="../stylesheets/lookup.css">
<link rel="stylesheet" href="../stylesheets/packages.css">
<div class="tcatalog" id="termin-distributions" markdown="1">
<div class="tcatalog-tools" hidden>
<label>Путь, дистрибутив или импорт<input type="search" placeholder="Например, termin.glb" autocomplete="off"></label>
<label>Входит в SDK<select><option value="all">Full</option><option>Graphics</option><option>Core</option></select></label>
<output aria-live="polite"></output>
<span>Пробел сужает поиск. Путь ведёт к описанию пакета.</span>
</div>

| Дистрибутив и исходники | Профили | Имена модулей |
| --- | --- | --- |
| <span id="termin-build-tools"></span>`termin-build-tools`<br>[core/termin-build-tools](modules.md#termin-build-tools) | Core, Graphics, Full | `termin_build` |
| <span id="termin-nanobind"></span>`termin-nanobind`<br>[core/termin-nanobind-sdk](modules.md#termin-nanobind-sdk) | Core, Graphics, Full | `termin_nanobind` |
| <span id="termin-base"></span>`termin-base`<br>[core/termin-base](modules.md#termin-base) | Core, Graphics, Full | `termin.artifacts`<br>`termin.base`<br>`termin.geombase` |
| <span id="termin-dispatch"></span>`termin-dispatch`<br>[core/termin-dispatch](modules.md#termin-dispatch) | Core, Graphics, Full | `termin.dispatch` |
| <span id="termin-image"></span>`termin-image`<br>[graphics/termin-image](modules.md#termin-image) | Graphics, Full | `termin.image` |
| <span id="termin-assets"></span>`termin-assets`<br>[engine/termin-assets](modules.md#termin-assets) | Full | `termin_assets` |
| <span id="termin-tween"></span>`termin-tween`<br>[graphics/termin-tween](modules.md#termin-tween) | Graphics, Full | `termin.tween` |
| <span id="termin-audio"></span>`termin-audio`<br>[engine/termin-audio](modules.md#termin-audio) | Full | `termin.audio`<br>`termin.audio.components`<br>`termin_audio_component_specs` |
| <span id="termin-mesh"></span>`termin-mesh`<br>[graphics/termin-mesh](modules.md#termin-mesh) | Graphics, Full | `termin.mesh` |
| <span id="termin-graphics-core"></span>`termin-graphics-core`<br>[graphics/termin-graphics](modules.md#termin-graphics) | Graphics, Full | `termin.graphics` |
| <span id="termin-visual-scene"></span>`termin-visual-scene`<br>[graphics/termin-visual-scene](modules.md#termin-visual-scene) | Graphics, Full | `termin.visual_scene` |
| <span id="termin-voxels"></span>`termin-voxels`<br>[engine/termin-voxels](modules.md#termin-voxels) | Full | `termin.voxels` |
| <span id="termin-inspect"></span>`termin-inspect`<br>[core/termin-inspect](modules.md#termin-inspect) | Core, Graphics, Full | `termin.inspect` |
| <span id="termin-materials"></span>`termin-materials`<br>[graphics/termin-materials](modules.md#termin-materials) | Graphics, Full | `termin.materials` |
| <span id="termin-shader-runtime"></span>`termin-shader-runtime`<br>[graphics/termin-shader-runtime](modules.md#termin-shader-runtime) | Graphics, Full | `termin.shader_runtime`<br>`termin.shader_tools` |
| <span id="termin-window"></span>`termin-window`<br>[graphics/termin-window](modules.md#termin-window) | Graphics, Full | `termin.window` |
| <span id="termin-gui-native"></span>`termin-gui-native`<br>[graphics/termin-gui-native](modules.md#termin-gui-native) | Graphics, Full | `termin.gui_native` |
| <span id="termin-scene"></span>`termin-scene`<br>[engine/termin-scene](modules.md#termin-scene) | Full | `termin.scene` |
| <span id="termin-mcp"></span>`termin-mcp`<br>[core/termin-mcp](modules.md#termin-mcp) | Core, Graphics, Full | `termin.mcp` |
| <span id="termin-graphics-mcp"></span>`termin-graphics-mcp`<br>[graphics/termin-graphics-mcp](modules.md#termin-graphics-mcp) | Graphics, Full | `termin.graphics.mcp` |
| <span id="termin-prefab"></span>`termin-prefab`<br>[engine/termin-prefab](modules.md#termin-prefab) | Full | `termin.prefab` |
| <span id="termin-display"></span>`termin-display`<br>[engine/termin-display](modules.md#termin-display) | Full | `termin.display`<br>`termin.viewport` |
| <span id="termin-csg"></span>`termin-csg`<br>[engine/termin-csg](modules.md#termin-csg) | Full | `termin.csg` |
| <span id="termin-modules"></span>`termin-modules`<br>[engine/termin-modules](modules.md#termin-modules) | Full | `termin_modules` |
| <span id="termin-runtime"></span>`termin-runtime`<br>[engine/termin-runtime](modules.md#termin-runtime) | Full | `termin.runtime` |
| <span id="termin-robotics"></span>`termin-robotics`<br>[physics/termin-robotics](modules.md#termin-robotics) | Full | `termin.robotics` |
| <span id="termin-components-kinematic"></span>`termin-components-kinematic`<br>[engine/termin-components/termin-components-kinematic](modules.md#termin-components-kinematic) | Full | `termin.kinematic`<br>`termin_kinematic_component_specs` |
| <span id="termin-lighting"></span>`termin-lighting`<br>[engine/termin-lighting](modules.md#termin-lighting) | Full | `termin.lighting` |
| <span id="termin-components-mesh"></span>`termin-components-mesh`<br>[engine/termin-components/termin-components-mesh](modules.md#termin-components-mesh) | Full | `termin.mesh.components`<br>`termin_mesh_component_specs` |
| <span id="termin-components-tween"></span>`termin-components-tween`<br>[engine/termin-components/termin-components-tween](modules.md#termin-components-tween) | Full | `termin.tween_components`<br>`termin_tween_component_specs` |
| <span id="termin-input"></span>`termin-input`<br>[engine/termin-input](modules.md#termin-input) | Full | `termin.input` |
| <span id="termin-collision"></span>`termin-collision`<br>[physics/termin-collision](modules.md#termin-collision) | Full | `termin.colliders`<br>`termin.collision`<br>`termin_collision_component_specs` |
| <span id="termin-render"></span>`termin-render`<br>[engine/termin-render](modules.md#termin-render) | Full | `termin.render`<br>`termin.render_framework`<br>`termin_render_framework_specs` |
| <span id="termin-navmesh"></span>`termin-navmesh`<br>[physics/termin-navmesh](modules.md#termin-navmesh) | Full | `termin.navmesh`<br>`termin_navmesh_component_specs` |
| <span id="termin-components-foliage"></span>`termin-components-foliage`<br>[engine/termin-components/termin-components-foliage](modules.md#termin-components-foliage) | Full | `termin.foliage` |
| <span id="termin-components-ui"></span>`termin-components-ui`<br>[engine/termin-components/termin-components-ui](modules.md#termin-components-ui) | Full | `termin.ui_components`<br>`termin_ui_component_specs` |
| <span id="termin-qopt"></span>`termin-qopt`<br>[physics/termin-qopt](modules.md#termin-qopt) | Full | `termin.fem`<br>`termin.linalg`<br>`termin.robot` |
| <span id="termin-physics-fem"></span>`termin-physics-fem`<br>[physics/termin-physics-fem](modules.md#termin-physics-fem) | Full | `termin.physics_fem` |
| <span id="termin-pga"></span>`termin-pga`<br>[physics/termin-pga](modules.md#termin-pga) | Full | `termin.algeom`<br>`termin.closest`<br>`termin.ga201`<br>`termin.geomalgo.baricenter`<br>`termin.geomalgo.project`<br>`termin.solve` |
| <span id="termin-physics"></span>`termin-physics`<br>[physics/termin-physics](modules.md#termin-physics) | Full | `termin.physics` |
| <span id="termin-components-physics"></span>`termin-components-physics`<br>[engine/termin-components/termin-components-physics](modules.md#termin-components-physics) | Full | `termin.physics_components`<br>`termin_physics_component_specs` |
| <span id="termin-stdlib"></span>`termin-stdlib`<br>[engine/termin-stdlib](modules.md#termin-stdlib) | Full | `termin.stdlib` |
| <span id="termin-engine"></span>`termin-engine`<br>[engine/termin-engine](modules.md#termin-engine) | Full | `termin.engine` |
| <span id="termin-skeleton"></span>`termin-skeleton`<br>[graphics/termin-skeleton](modules.md#termin-skeleton) | Graphics, Full | `termin.skeleton` |
| <span id="termin-components-skeleton"></span>`termin-components-skeleton`<br>[engine/termin-components/termin-components-skeleton](modules.md#termin-components-skeleton) | Full | `termin.skeleton_components`<br>`termin_skeleton_component_specs` |
| <span id="termin-components-render"></span>`termin-components-render`<br>[engine/termin-components/termin-components-render](modules.md#termin-components-render) | Full | `termin.render_components`<br>`termin_render_component_specs` |
| <span id="termin-components-voxels"></span>`termin-components-voxels`<br>[engine/termin-components/termin-components-voxels](modules.md#termin-components-voxels) | Full | `termin_voxel_component_specs`<br>`termin_voxel_components` |
| <span id="termin-render-passes"></span>`termin-render-passes`<br>[engine/termin-render-passes](modules.md#termin-render-passes) | Full | `termin.render_passes`<br>`termin_render_pass_specs` |
| <span id="termin-animation"></span>`termin-animation`<br>[graphics/termin-animation](modules.md#termin-animation) | Graphics, Full | `termin.animation` |
| <span id="termin-components-animation"></span>`termin-components-animation`<br>[engine/termin-components/termin-components-animation](modules.md#termin-components-animation) | Full | `termin.animation_components`<br>`termin_animation_component_specs` |
| <span id="termin-default-assets"></span>`termin-default-assets`<br>[engine/termin-default-assets](modules.md#termin-default-assets) | Full | `termin.default_assets` |
| <span id="termin-bootstrap"></span>`termin-bootstrap`<br>[engine/termin-bootstrap](modules.md#termin-bootstrap) | Full | `termin.bootstrap` |
| <span id="termin-glb-native"></span>`termin-glb-native`<br>[graphics/termin-glb-native](modules.md#termin-glb-native) | Graphics, Full | `termin.glb.native` |
| <span id="termin-glb"></span>`termin-glb`<br>[graphics/termin-glb](modules.md#termin-glb) | Graphics, Full | `termin.glb` |
| <span id="termin-model-viewer"></span>`termin-model-viewer`<br>[editor/termin-model-viewer](modules.md#termin-model-viewer) | Full | `termin.model_viewer` |
| <span id="termin-glb-adapters"></span>`termin-glb-adapters`<br>[editor/termin-glb-adapters](modules.md#termin-glb-adapters) | Full | `termin.glb_adapters` |
| <span id="termin-project"></span>`termin-project`<br>[editor/termin-project](modules.md#termin-project) | Full | `termin.project` |
| <span id="termin-project-modules"></span>`termin-project-modules`<br>[editor/termin-project-modules](modules.md#termin-project-modules) | Full | `termin.project_modules` |
| <span id="termin-project-build"></span>`termin-project-build`<br>[editor/termin-project-build](modules.md#termin-project-build) | Full | `termin.project_build` |
| <span id="termin-scene-recipe"></span>`termin-scene-recipe`<br>[editor/termin-scene-recipe](modules.md#termin-scene-recipe) | Full | `termin.scene_recipe` |
| <span id="termin-player"></span>`termin-player`<br>[editor/termin-player](modules.md#termin-player) | Full | `termin.player` |
| <span id="termin-nodegraph"></span>`termin-nodegraph`<br>[graphics/termin-nodegraph](modules.md#termin-nodegraph) | Graphics, Full | `termin.nodegraph` |
| <span id="termin-plot"></span>`termin-plot`<br>[graphics/tcplot](modules.md#tcplot) | Graphics, Full | `termin.plot` |
| <span id="termin-plot-gui-native"></span>`termin-plot-gui-native`<br>[graphics/tcplot-gui-native](modules.md#tcplot-gui-native) | Graphics, Full | `termin.plot.gui_native` |

</div>
<script src="../javascripts/lookup.js" defer></script>
