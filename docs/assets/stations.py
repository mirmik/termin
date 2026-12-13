"""Print stable placement IDs for two versions of a station on clean town scenes."""
from termin.bootstrap import bootstrap_player, shutdown_player
from termin.prefab import PrefabAsset, PrefabDocument, PrefabInstanceState
from termin.scene import Entity, TcScene


def building(asset_id):
    source = TcScene.create("Workshop")
    try:
        station = source.add(Entity(asset_id, uuid="source-station"))
        clock = source.add(Entity("Clock", uuid="source-clock"))
        clock.set_parent(station)
        document = PrefabDocument.capture(asset_id, station)
        return PrefabAsset(name=station.name, data=document.data, uuid=asset_id)
    finally:
        source.destroy()


def place(asset, city, namespace=None):
    target = TcScene.create("Town")
    try:
        target.uuid = city
        root = asset.instantiate(
            scene=target, placement_key="East", placement_namespace=namespace,
        )
        state = root.get_component(PrefabInstanceState)
        clock = state.entity_for_source("source-clock")
        if not clock.valid():
            raise RuntimeError(f"No clock at {city}/{asset.name}")
        print(city, namespace or "-", asset.uuid, root.uuid, clock.uuid)
        return root.uuid, clock.uuid
    finally:
        target.destroy()


def compare():
    red, blue = building("red-station"), building("blue-station")
    first = place(red, "Delta")
    second = place(blue, "Delta")
    if first[0] != second[0] or first[1] == second[1]:
        raise RuntimeError("Only the address of the clock should change")

    scoped = place(red, "Delta", "Port")
    other = place(red, "Estuary", "Port")
    if scoped != other or scoped[0] == first[0]:
        raise RuntimeError("The explicit namespace should bind the placement across scenes")


if __name__ == "__main__":
    bootstrap_player()
    try:
        compare()
    finally:
        shutdown_player()
