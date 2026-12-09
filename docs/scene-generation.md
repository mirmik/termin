# Генерация сцен, префабов и ресурсов

Скрипту на `sdk/bin/termin_python` доступны те же `TcScene`, сущности
и компоненты, с которыми работает редактор. `SceneManager.create_scene()`
создаёт сцену в режиме `INACTIVE`. В ней можно собрать уровень, сделать
raycast и сохранить как всю сцену, так и отдельную ветвь иерархии.

| Что можно создать | Средства Termin |
|---|---|
| Уровень целиком | `SceneManager.save_scene(key, path)` записывает граф в `.scene`, `load_scene(key, path)` загружает его. |
| Префаб | `PrefabPersistence().save(root, path)` записывает сущность вместе с потомками в `.prefab`. `PrefabAsset.instantiate()` размещает экземпляр в выбранной сцене. |
| Параметрический объект | Проектный `PythonComponent` может описывать параметры через `inspect_fields` и строить дочерние сущности через `entity.create_child()`. Например, из длин звеньев можно собрать ногу робота. |
| Расстановку префабов в открытой сцене | `termin.scene_recipe` сопоставляет размещения из рецепта с текущей сценой и учитывает ручные правки. |

## Один граф, два файла

Скрипт `generate_bridge.py` строит секцию моста из встроенного меша `Cube`.
Из одного графа получаются `Scenes/Bridge.scene` и `Prefabs/Section.prefab`.
Аргумент команды — каталог проекта.

```bash
sdk/bin/termin_python /path/to/project/tools/generate_bridge.py /path/to/project
```

```python
import sys
from pathlib import Path
from uuid import UUID, uuid5

from termin.bootstrap import bootstrap_runtime
from termin.default_assets.builtin_uuids import BUILTIN_UUIDS
from termin.engine import SceneKey, SceneManager, SceneRole
from termin.materials import TcMaterial
from termin.mesh import tc_mesh_declare
from termin.mesh.components import MeshComponent
from termin.prefab.persistence import PrefabPersistence
from termin.render_components import MeshRenderer
from termin.scene import Entity


NAMESPACE = UUID("81bd9b3b-e7da-4970-9722-14b671d2d796")


def uid(key):
    return str(uuid5(NAMESPACE, key))


def generate(project):
    bootstrap_runtime()
    manager = SceneManager()
    try:
        key = SceneKey("Bridge", SceneRole.AUTHORING)
        scene = manager.create_scene(key)
        scene.uuid = uid("scene/bridge")
        section = scene.add(Entity("Section", uuid=uid("bridge/section")))
        deck = scene.add(Entity("Deck", uuid=uid("bridge/deck")))
        deck.set_parent(section)
        deck.transform.set_local_scale(6.0, 2.0, 0.25)

        mesh = MeshComponent()
        mesh.mesh = tc_mesh_declare(BUILTIN_UUIDS["Cube"], "Cube")
        deck.add_component(mesh).source_id = uid("bridge/deck/mesh")
        material = TcMaterial.declare("00000000-0001-0000-0001-000000000003", "NormalizedPBR")
        deck.add_component(MeshRenderer(material=material)).source_id = uid("bridge/deck/renderer")

        scene_path = project / "Scenes" / "Bridge.scene"
        scene_path.parent.mkdir(parents=True, exist_ok=True)
        if not manager.save_scene(key, str(scene_path)):
            raise OSError(f"Не удалось сохранить {scene_path}")
        prefab_path = project / "Prefabs" / "Section.prefab"
        PrefabPersistence().save(section, prefab_path, uuid=uid("prefab/section"))
    finally:
        manager.close_all_scenes()


if __name__ == "__main__":
    generate(Path(sys.argv[1]))
```

`scene.serialize()` возвращает данные графа в памяти. `save_scene()`
записывает их в поле `scene` и добавляет версию файла. Необязательный аргумент
`editor_data` задаёт содержимое секции `editor` для этой записи.

`scene.create_entity(name)` и `parent.create_child(name)` создают сущности
с новыми UUID. Вариант `scene.add(Entity(name, uuid=...))` принимает заданный
UUID и возвращает сущность в сцене. У компонента можно задать `source_id`
через ссылку, которую возвращает `add_component()`. В примере `uuid5` даёт
одни и те же идентификаторы при повторной сборке моста.

## Загрузка сцены и размещение префаба

Этот пример открывает сохранённый мост и добавляет вторую секцию в шести
единицах от начала координат. У экземпляра свои UUID сущностей и ссылки
на те же меш и материал. Их UUID и состояние загрузки доступны сразу.

```python
import sys
from pathlib import Path

from termin.bootstrap import bootstrap_runtime
from termin.engine import SceneKey, SceneManager, SceneRole
from termin.mesh import tc_mesh_is_loaded
from termin.mesh.components import MeshComponent
from termin.prefab.asset import PrefabAsset
from termin.render_components import MeshRenderer

project = Path(sys.argv[1])
bootstrap_runtime()
manager = SceneManager()
try:
    scene_path = project / "Scenes" / "Bridge.scene"
    scene = manager.load_scene(SceneKey("Bridge", SceneRole.AUTHORING), str(scene_path))
    if scene is None:
        raise OSError(f"Не удалось загрузить {scene_path}")
    prefab = PrefabAsset.from_file(project / "Prefabs" / "Section.prefab")
    section = prefab.instantiate(scene=scene, name="East section", position=(6, 0, 0))
    deck = section.children()[0]
    mesh = deck.get_component(MeshComponent).mesh
    material = deck.get_component(MeshRenderer).material
    print(mesh.uuid, tc_mesh_is_loaded(mesh))
    print(material.uuid, material.is_loaded)
finally:
    manager.close_all_scenes()
```

`PrefabPersistence().load(path, scene)` позволяет редактировать исходный
префаб в отдельной сцене. Метод возвращает корень с исходными UUID сущностей
и `source_id` компонентов. При записи в тот же файл `save(root, path)`
сохраняет UUID префаба. Для уже размещённого экземпляра доступен
`prefab.apply_to_instance(instance)` — он применяет изменения исходной
иерархии с учётом переопределений экземпляра. [Устройство префабов](https://github.com/mirmik/termin/blob/master/engine/termin-prefab/docs/index.md)

## Режимы сцены, ресурсы и raycast

В `INACTIVE` доступны иерархия, трансформации и поля компонентов. В `STOP`
работают сервисы активной сцены и редакторский цикл. В `PLAY` исполняется симуляция.
Компонент получает `on_added` при присоединении, `on_scene_active` при
активации сцены или при добавлении в уже активную сцену, `on_scene_inactive`
при деактивации сцены или удалении компонента из активной сцены. [Жизненный цикл компонентов](https://mirmik.github.io/termin/termin-scene/lifecycle/)

`bootstrap_runtime()` и импорты в примере дают доступ к нативным типам.
`bootstrap_player()` дополнительно регистрирует штатные Python-компоненты.
Типы из модулей проекта доступны после загрузки этих модулей. Если при чтении
сцены тип неизвестен, его данные сохраняет `UnknownComponent`. [Загрузка модулей проекта](https://mirmik.github.io/termin/termin-modules/python-api/)

При сборке и сохранении сцены для ссылки на меш или материал хватает UUID.
Для OBJ `MeshImportPlugin().preload(str(path))` читает метаданные, а
`DefaultResourceManager.register_file()` принимает результат и связывает UUID
с файлом в каталоге ресурсов. Обращение к вершинам запрашивает
геометрию, а обращение к фазам материала может загрузить его зависимости.
Для меша из GLB импортёр может прочитать контейнер целиком.
[Загрузка ресурсов по требованию](canonical-c-layer-resource-storage.md)

`CollisionWorld.from_scene(scene).raycast_closest(ray)` работает и в `INACTIVE`.
Для коробки достаточно размеров коллайдера. Луч по выпуклой оболочке, построенной
из меша, запрашивает его вершины. Процедурную геометрию можно получить до
активации вызовом `ScriptMeshComponent.generate()` или
`ProceduralMeshComponent.regenerate()`. Меш, опубликованный через
`MeshComponent.set_generated_mesh()`, живёт в памяти. После загрузки сцены его может
построить заново компонент по сохранённым параметрам. [Контракт MeshComponent](https://github.com/mirmik/termin/blob/master/engine/termin-components/termin-components-mesh/docs/index.md)
и [пример raycast в неактивной сцене](https://github.com/mirmik/termin/blob/master/engine/termin-components/termin-components-collision/tests/test_script_mesh_collider_lifecycle.py)

## Размещения рядом с ручными правками

`termin.scene_recipe` работает с проектом, открытым в редакторе с MCP.
Сцена поддерживает один `namespace` для размещений в корне иерархии. У каждого
размещения есть `id`, UUID префаба и трансформация.

```bash
sdk/bin/termin_python -m termin.scene_recipe plan recipe.json --session /path/to/session.json --project /path/to/project
sdk/bin/termin_python -m termin.scene_recipe sync recipe.json --session /path/to/session.json --project /path/to/project
```

`plan` показывает различия между предыдущим рецептом, новым рецептом и сценой.
`sync` применяет изменения одной операцией Undo. Если одно поле по-разному
изменилось в сцене и рецепте, `sync` сообщает о конфликте до применения правок.
Через `--resolutions resolutions.json` можно выбрать значение `scene` или
`recipe` для этого поля. Результат остаётся в открытой сцене, а команда
редактора Save записывает его в `.scene`.
[Формат рецепта и разрешение конфликтов](https://github.com/mirmik/termin/blob/master/editor/termin-scene-recipe/README.md)

## Что ещё можно генерировать

| Результат | Средства записи и чтения |
|---|---|
| Проект со стартовой сценой | `termin init` создаёт проект с камерой, светом, плоскостью и кубом. [Первые шаги](getting-started.md) |
| Геометрия модели `.obj` | Импортёр читает файл OBJ, а проектный UUID меша хранится в соседнем `.obj.meta`. По этому UUID сцены находят и новую версию геометрии. [Пример модели и метаданных](https://github.com/mirmik/termin/tree/master/test-projects/android-render-showcase/Models) |
| Материал `.material` | `MaterialAsset.from_material(material).save_to_file(path)` записывает материал с UUID и возвращает `True` при успехе. [MaterialAsset](https://github.com/mirmik/termin/blob/master/engine/termin-default-assets/python/termin/default_assets/render/material_asset.py) |
| Анимация `.tanim` | `termin.animation.save_animation_clip(clip, path)` сохраняет треки и ключи, `load_animation_clip(path)` читает их. При импорте проектный UUID берётся из `.meta`. [Формат клипа](https://github.com/mirmik/termin/blob/master/graphics/termin-animation/docs/index.md) |
| Воксельная сетка `.voxels` | `VoxelPersistence.save(grid, path)` записывает сетку в локальных координатах с нулевым началом, `load(path)` возвращает `VoxelGrid`. [VoxelPersistence](https://github.com/mirmik/termin/blob/master/engine/termin-voxels/python/termin/voxels/persistence.py) |
| Навигационная сетка `.navmesh` | `NavMeshPersistence.save(navmesh, path)` записывает полигоны и связи соседства, `load(path)` восстанавливает их. [NavMeshPersistence](https://github.com/mirmik/termin/blob/master/physics/termin-navmesh/python/termin/navmesh/persistence.py) |
| Интерфейс `.uiscript` | Дерево виджетов можно описать в тексте. `termin.gui_native.UiScriptParser().parse(source)` разбирает описание, а `UIComponent.ui_layout` связывает сущность с этим ресурсом. [Пример HUD](https://github.com/mirmik/termin/blob/master/test-projects/fem-servo-load/UI/servo_hud.uiscript) |
