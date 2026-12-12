# Минимальная сцена без окна

У этого примера две сущности и одна связь. Содержимое сцены помещается
в словаре, так что можно уничтожить сцену, создать другую и проверить,
какие свойства двери сохранились. Проект, камера и графическое устройство
для такого опыта не нужны.

## Python · запись и чтение

Пример рассчитан на отдельный процесс Python из полного SDK.
Из корня репозитория сохранённый код можно выполнить командой
`sdk/bin/termin_python workshop.py` в Linux.

```python
import termin.bootstrap
from termin.scene import TcScene

termin.bootstrap.bootstrap_player()
try:
    scene = TcScene.create("Workshop", uuid="d48eeb22-928b-432a-ab1a-debb6d7f0f15")
    try:
        hinge = scene.create_entity("Hinge")
        door = hinge.create_child("Door")
        key = door.uuid
        document = scene.serialize()
    finally:
        scene.destroy()

    restored = TcScene.create("Workshop", uuid=document["uuid"])
    try:
        count = restored.load_from_data(document)
        current = restored.get_entity(key)
        print(count, door.valid(), current.parent.name, current.name)
    finally:
        restored.destroy()
finally:
    termin.bootstrap.shutdown_player()
```

В строке `2 False Hinge Door` первое число учитывает оба узла, хотя
в массиве `document["entities"]` один корень. `False` относится
к прежнему объекту `door`. Вторая сцена знает дверь с тем же UUID
и прежним родителем, но у этой двери уже [другой дескриптор](handles.md).

Здесь именно пример владеет запуском и завершением движка.
Код внутри уже работающего редактора или плеера пользуется их окружением.
Для записи файла проекта есть [справочник по генерации](https://mirmik.github.io/termin/scene-generation/).

## C · создание той же иерархии

В C явно видна граница между сценой и пулом. Программа печатает `2`
при успешном создании и связывании обоих узлов. Она работает с полным
SDK, включая библиотеку инициализации процесса.

```c
#include <core/tc_scene.h>
#include <termin/bootstrap/bootstrap_c.h>
#include <stdio.h>

int main(void) {
    tc_init();
    tc_scene_handle scene = tc_scene_new_named("Workshop");
    tc_entity_pool *pool = tc_scene_entity_pool(scene);
    tc_entity_id hinge = tc_entity_pool_alloc(pool, "Hinge");
    tc_entity_id door = tc_entity_pool_alloc(pool, "Door");
    int ok = tc_entity_pool_alive(pool, hinge) &&
             tc_entity_pool_set_parent_checked(pool, door, hinge);
    if (ok)
        printf("%zu\n", tc_scene_entity_count(scene));
    else
        fprintf(stderr, "Could not create Hinge/Door\n");
    tc_scene_free(scene);
    tc_shutdown();
    return ok ? 0 : 1;
}
```

Команда для Linux при установке SDK в `sdk/` и исходнике `workshop.c`
в текущем каталоге.

```bash
cc -std=c11 -I sdk/include workshop.c -L sdk/lib -Wl,-rpath,"$PWD/sdk/lib" \
    -ltermin_bootstrap -ltermin_scene -o workshop
./workshop
```

`tc_scene_free` освобождает оба узла и пул. Обращаться через `pool`
после этого вызова уже нельзя. Если ссылка должна пережить возможное
закрытие сцены, вместо адреса пула используют проверяемый
[дескриптор](handles.md).

[Состав сцены](architecture.md) · [Интерфейсы](api.md) · [Смена родителя](transforms.md)

## Python · файл со ссылкой на геометрию

Для записи ссылки на меш достаточно знать его UUID. В примере
`tc_mesh_declare` объявляет геометрию настила. Ни одной вершины
этот фрагмент не задаёт. В результате в `Bridge.scene` можно увидеть
компонент `MeshComponent` с UUID меша, а саму геометрию по этой ссылке
позднее должен предоставить проект.

Пример выполняется отдельно, в каталоге, где можно записать `Bridge.scene`.
При совпадении имени существующий файл будет перезаписан.

```python
from termin.bootstrap import bootstrap_runtime
from termin.engine import SceneKey, SceneManager, SceneRole
from termin.mesh import tc_mesh_declare
from termin.mesh.components import MeshComponent

bootstrap_runtime()
manager = SceneManager()
key = SceneKey("bridge", SceneRole.AUTHORING)
scene = manager.create_scene(key)
try:
    deck = scene.create_entity("Deck")
    geometry = MeshComponent()
    geometry.mesh = tc_mesh_declare("a5dc60bb-84f4-4f48-8653-a98029741329", "Bridge deck")
    deck.add_component(geometry)
    if not manager.save_scene(key, "Bridge.scene"):
        raise OSError("Could not save Bridge.scene")
finally:
    manager.close_all_scenes()
```

Здесь используются встроенные нативные типы и `bootstrap_runtime()`.
Для автоматической загрузки ресурсов и кода конкретного проекта
предназначено [окружение генератора](https://mirmik.github.io/termin/scene-generation/).
