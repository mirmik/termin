"""Cross the native mesh -> catalog -> native publication boundary with real assets."""

from concurrent.futures import ThreadPoolExecutor
import gc
from threading import Event, get_ident
from uuid import uuid4
import weakref

import pytest

from termin.default_assets.resource_manager import DefaultResourceManager
from termin.mesh import (
    MeshLoadRequest, MeshLoadStatus as Status, TcMesh, tc_mesh_get_all_info,
    tc_mesh_register_uuid_alias,
)
from termin_assets import PreLoadResult, set_resource_manager_factory

TRIANGLE = "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n"


@pytest.fixture
def catalog(tmp_path):
    manager = DefaultResourceManager()
    set_resource_manager_factory(lambda: manager)

    def register(name, key=None):
        key = key or str(uuid4())
        path = tmp_path / (name + ".obj")
        path.write_text(TRIANGLE)
        spec = PreLoadResult(resource_type="mesh", path=str(path), content=None, uuid=key, spec_data={"uuid": key})
        assert manager.register_file(spec)
        return manager.get_asset_by_uuid(key), spec

    try:
        yield manager, register
    finally:
        set_resource_manager_factory(None)
        manager.clear_runtime_state()


def gate(monkeypatch, asset):
    entered, release = Event(), Event()
    calls = []
    prepare = asset.prepare_geometry

    def blocked(context):
        calls.append((get_ident(), context.uuid, context.expected_version))
        draft = prepare(context)
        entered.set()
        if not release.wait(10):
            raise TimeoutError("test did not release mesh worker")
        return draft

    monkeypatch.setattr(asset, "prepare_geometry", blocked)
    return entered, release, calls


def test_preload_mesh_joins_frame_request_and_does_not_wait_on_submission(catalog, monkeypatch):
    from termin.base import ResourceLoadStatus
    from termin.engine import ResourceSet, preload_resources

    _, register = catalog
    asset, _ = register("PreloadShip")
    roots = ResourceSet()
    roots.add(asset.cached_data)
    entered, release, calls = gate(monkeypatch, asset)
    try:
        op = preload_resources(roots)
        assert entered.wait(5) and op.status == ResourceLoadStatus.PENDING
        frame = MeshLoadRequest(asset.cached_data, deferred=True)
        assert frame.status == Status.PENDING and calls[0][0] != get_ident()
    finally:
        release.set()
    assert op.wait() == ResourceLoadStatus.LOADED and frame.wait() == Status.LOADED
    assert len(calls) == 1 and asset.cached_data.mesh.vertex_count == 3


def test_frame_queues_one_canonical_request_and_releases_record(catalog, monkeypatch):
    _, register = catalog
    asset, _ = register("Ship")
    alias = str(uuid4())
    assert tc_mesh_register_uuid_alias(alias, asset.cached_data)
    handle = TcMesh.from_uuid(alias)
    entered, release, calls = gate(monkeypatch, asset)
    try:
        first = MeshLoadRequest(handle, deferred=True)
        assert entered.wait(5)
        second = MeshLoadRequest(asset.cached_data)
        assert first.status == second.status == Status.PENDING
        assert handle.mesh is None and not asset.is_loaded
        assert asset.data is None
        assert len(calls) == 1 and calls[0][0] != get_ident()
        assert calls[0][1:] == (asset.uuid, 0)
    finally:
        release.set()
    assert first.wait() == second.wait() == Status.LOADED
    assert asset.is_loaded and handle.name == "Ship"
    assert handle.mesh.version == 1 and handle.mesh.vertex_count == 3
    assert MeshLoadRequest(handle).status == Status.LOADED
    assert len(calls) == 1
    # Drain this executor to observe final release, not just ticket completion.
    from termin_assets.resource_handle import shutdown_resource_providers

    shutdown_resource_providers()
    gc.collect()
    assert [i["ref_count"] for i in tc_mesh_get_all_info() if i["uuid"] == asset.uuid] == [2]


def test_nested_catalog_requests_detect_cycle_and_allow_retry(catalog, monkeypatch):
    _, register = catalog
    a, _ = register("First")
    b, _ = register("Second")
    observed = []

    def prepare_a(context):
        observed.append(MeshLoadRequest(b.cached_data, parent=context).status)

    def prepare_b(context):
        observed.append(MeshLoadRequest(a.cached_data, parent=context).status)

    with monkeypatch.context() as changes:
        changes.setattr(a, "prepare_geometry", prepare_a)
        changes.setattr(b, "prepare_geometry", prepare_b)
        assert MeshLoadRequest(a.cached_data).status == Status.FAILED
    assert observed == [Status.REENTRANT, Status.FAILED]
    assert not a.is_loaded and not b.is_loaded
    assert a.ensure_loaded() and a.cached_data.version == 1


def test_failed_obj_and_reload_keep_last_successful_version(catalog, monkeypatch):
    _, register = catalog
    asset, _ = register("Reload")
    mesh = asset.cached_data
    asset.source_path.write_text("broken")
    assert MeshLoadRequest(mesh).status == Status.FAILED and not asset.is_loaded
    asset.source_path.write_text(TRIANGLE)
    assert mesh.mesh.version == 1
    old = mesh.mesh
    asset.source_path.write_text("broken")
    assert MeshLoadRequest(mesh, reload=True).status == Status.FAILED
    asset.source_path.write_text(TRIANGLE.replace("v 1", "v 3"))
    entered, release, calls = gate(monkeypatch, asset)
    with ThreadPoolExecutor(1) as pool:
        future = pool.submit(MeshLoadRequest, mesh, reload=True)
        try:
            assert entered.wait(5)
            assert MeshLoadRequest(mesh).status == Status.LOADED
            assert MeshLoadRequest(mesh, reload=True).status == Status.PENDING
            assert mesh.mesh.version == old.version == 1
        finally:
            release.set()
        assert future.result().status == Status.LOADED
    assert [call[2] for call in calls] == [1]
    assert old.version == 1 and mesh.mesh.version == 2


def test_reissued_uuid_does_not_join_or_accept_retired_job(catalog, monkeypatch):
    manager, register = catalog
    asset, spec = register("Old")
    old = TcMesh.from_uuid(asset.uuid)
    entered, release, _ = gate(monkeypatch, asset)
    try:
        first = MeshLoadRequest(old, deferred=True)
        assert entered.wait(5)
        assert manager.unregister_file(spec)
        new, _ = register("New", old.uuid)
        assert not new.cached_data._same_record(old)
        assert not asset.ensure_loaded() and not asset.reload()
        assert not new.is_loaded
        assert MeshLoadRequest(new.cached_data).status == Status.LOADED
    finally:
        release.set()
    assert first.wait() == Status.FAILED
    assert old.version == 0 and new.cached_data.version == 1


def test_removing_catalog_cancels_waiters_and_keeps_factory_until_return(catalog, monkeypatch):
    manager, register = catalog
    asset, _ = register("Detached")
    mesh = asset.cached_data
    entered, release, _ = gate(monkeypatch, asset)

    def factory():
        return manager

    factory_ref = weakref.ref(factory)
    set_resource_manager_factory(factory)
    del factory
    with ThreadPoolExecutor(1) as pool:
        future = pool.submit(MeshLoadRequest, mesh)
        try:
            assert entered.wait(5)
            observer = MeshLoadRequest(mesh)
            assert observer.status == Status.PENDING
            set_resource_manager_factory(None)
            gc.collect()
            assert factory_ref() is not None
            assert observer.status == Status.CANCELLED
            assert MeshLoadRequest(mesh).status == Status.NO_PROVIDER
            assert not asset.ensure_loaded() and not asset.reload()
            assert mesh.version == 0
        finally:
            release.set()
        assert future.result().status == Status.CANCELLED
    gc.collect()
    assert factory_ref() is None and mesh.version == 0


def test_shutdown_drains_running_and_cancels_queued_mesh_without_frame(catalog, monkeypatch):
    from termin_assets.resource_handle import shutdown_resource_providers

    _, register = catalog
    first, _ = register("Running")
    other, _ = register("Queued")
    entered, release, _ = gate(monkeypatch, first)
    with ThreadPoolExecutor(1) as pool:
        running = MeshLoadRequest(first.cached_data, deferred=True)
        try:
            assert entered.wait(5)
            queued = MeshLoadRequest(other.cached_data, deferred=True)
            assert queued.status == Status.PENDING
            shutdown = pool.submit(shutdown_resource_providers)
            assert queued.wait() == running.wait() == Status.CANCELLED
            assert not shutdown.done()
        finally:
            release.set()
        shutdown.result(timeout=5)
    assert first.cached_data.version == other.cached_data.version == 0
    assert MeshLoadRequest(other.cached_data).status == Status.NO_PROVIDER
