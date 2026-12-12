"""Опыт для игровой копии Port.scene в редакторе Termin. Запускать один раз после Play."""

from termin.colliders.collider_component import ColliderComponent
from termin.collision import CollisionWorld
from termin.engine import SceneRole
from termin.input import InputComponent


class HarborWatch(InputComponent):
    def __init__(self):
        super().__init__()
        self.names = {}
        self.last = None

    def aim(self, view, x, y):
        left, top, _, _ = view.pixel_rect
        ray = view.screen_point_to_ray(left + x, top + y)
        if ray is None:
            return None
        world = CollisionWorld.from_scene(self.entity.scene)
        hit = world.raycast_closest(ray)
        return self.names[hit.collider] if hit.hit() else None

    def on_mouse_button(self, event):
        name = self.aim(event.viewport, event.x, event.y)
        self.last = (event.x, event.y, event.action, name)
        event.handled = name == "Beacon5"


def install_watch(current, manager):
    key = manager.key_of(current)
    if key is None or key.role != SceneRole.RUNTIME:
        raise RuntimeError("Нужна игровая копия Port.scene")
    parts = current.get_all_entities()
    boxes = []
    for part in parts:
        types = {c.type_name for c in part.tc_components}
        if "ColliderComponent" in types or "HarborWatch" in types:
            raise RuntimeError("Ожидалась исходная сцена без коллайдеров и наблюдателя")
        if "MeshComponent" in types:
            boxes.append(part)
    pier = current.find_entity_by_name("Pier")
    if len(boxes) != 43 or pier is None:
        raise RuntimeError("Ожидалась пристань из 43 кубов")

    watch = HarborWatch()
    for part in boxes:
        shape = ColliderComponent()
        part.add_component(shape)
        watch.names[shape.attached_collider] = part.name
    pier.add_component(watch)
    return watch


# Редактор задаёт оба имени перед каждым exec-file.
harbor = install_watch(globals()["scene"], globals()["scene_manager"])
print(len(harbor.names))
