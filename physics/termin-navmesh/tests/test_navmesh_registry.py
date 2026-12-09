import uuid

import pytest

from termin.base import clear_resource_loader, set_resource_loader
from termin.navmesh import TcNavMesh, tc_navmesh_get_all_info
from termin.navmesh.registry import NavMeshRegistry
from termin.scene import TcScene


def test_navmesh_registry_instances_returns_sorted_snapshot():
    a = TcScene.create("First", "scene-a")
    b = TcScene.create("Second", "scene-b")
    try:
        second = NavMeshRegistry.for_scene(b)
        first = NavMeshRegistry.for_scene(a)
        assert NavMeshRegistry.instances() == (("scene-a", first), ("scene-b", second))
    finally:
        a.destroy()
        b.destroy()


@pytest.mark.parametrize("authored_uuid", ["", "same-scene-uuid"])
def test_navmesh_sources_are_isolated_by_live_scene(authored_uuid):
    from termin.navmesh.types import NavMesh

    a = TcScene.create("Authoring", authored_uuid)
    b = TcScene.create("Runtime", authored_uuid)
    try:
        first = NavMeshRegistry.for_scene(a)
        second = NavMeshRegistry.for_scene(b)
        assert first is not second
        mesh = NavMesh()
        first.register("Human", mesh, a.create_entity("First"))
        assert first.get("Human") is mesh
        first.register("Human", NavMesh(), a.create_entity("Second"))
        assert first.get("Human").name == "merged"
        assert second.get_all("Human") == []
        assert NavMeshRegistry.for_scene(a) is first
        assert len(dict(NavMeshRegistry.instances())) == 2
    finally:
        a.destroy()
        b.destroy()
    assert NavMeshRegistry.instances() == ()


def test_unknown_navmesh_reference_roundtrips_without_loading_payload():
    reference = {"type": "uuid", "uuid": str(uuid.uuid4()), "name": "cold-navmesh"}
    calls = []
    set_resource_loader(lambda uuid: calls.append(uuid) or True)
    try:
        resource = TcNavMesh.deserialize(reference)
        assert resource.is_valid
        assert resource.serialize() == reference
        assert not resource.is_loaded
        assert calls == []
        assert resource.ensure_loaded()
        assert calls == [reference["uuid"]]
    finally:
        clear_resource_loader()


@pytest.mark.parametrize("success", [False, True])
def test_lazy_navmesh_loading_survives_registry_growth(success):
    resource_uuid = str(uuid.uuid4())
    resource = TcNavMesh.declare(resource_uuid, "deferred navmesh")
    # Registry capacity doubles; declarations remain registered after Python
    # wrappers go away. Exceed the next capacity boundary from the current count.
    allocation_count = max(64, 2 * len(tc_navmesh_get_all_info()))
    declared = []
    calls = []

    def load(loaded_uuid):
        calls.append(loaded_uuid)
        for _ in range(allocation_count):
            declared.append(TcNavMesh.declare(str(uuid.uuid4()), "grow pool"))
        return success

    set_resource_loader(load)
    try:
        assert not resource.is_loaded
        assert resource.ensure_loaded() is success
        assert calls == [resource_uuid]
        assert resource.is_valid
        assert resource.uuid == resource_uuid
        assert resource.name == "deferred navmesh"
        assert resource.is_loaded is success
        if success:
            assert resource.ensure_loaded()
            assert calls == [resource_uuid]
        assert all(entry.is_valid and not entry.is_loaded for entry in declared)
    finally:
        clear_resource_loader()
