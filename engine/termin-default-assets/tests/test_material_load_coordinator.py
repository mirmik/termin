"""Cross-store loads through the actual native registries and Python catalog."""

from concurrent.futures import ThreadPoolExecutor
import gc
import json
from threading import Event
from uuid import uuid4
import weakref

import numpy as np
import pytest

from termin.default_assets.render.material_plugin import MaterialImportPlugin
from termin.default_assets.render.resource_loading import LoadStatus as Status, request
from termin.default_assets.render.shader_asset import ShaderAsset
from termin.default_assets.render.texture_asset import TextureAsset
from termin.default_assets.resource_manager import DefaultResourceManager
from termin.image import write_png_rgba8_file
from termin.materials import SurfaceContractRegistry, tc_material_get_all_info
from termin.stdlib import stdlib_root
from termin_assets.resource_handle import set_resource_manager_factory


@pytest.fixture
def catalog(tmp_path):
    DefaultResourceManager._reset_for_testing()
    manager = DefaultResourceManager.instance()
    assert SurfaceContractRegistry.register_builtins()
    shader_path = tmp_path / "Surface.shader"
    shader_path.write_bytes((stdlib_root() / "shaders" / "CookTorrancePBR.shader").read_bytes())
    shader = ShaderAsset(name="Surface", source_path=shader_path, uuid=str(uuid4()))
    manager.register_shader_asset("Surface", shader, source_path=str(shader_path))
    path = tmp_path / "Shared.png"
    write_png_rgba8_file(path, np.full((2, 2, 4), 255, dtype=np.uint8))
    texture = TextureAsset(name="Shared", source_path=path, uuid=str(uuid4()))
    manager.register_texture_asset("Shared", texture, source_path=str(path))

    def register(name, uuid=None):
        path = tmp_path / f"{name}.material"
        uid = uuid or str(uuid4())
        path.write_text(json.dumps({
            "uuid": uid, "shader": shader.name, "shader_uuid": shader.uuid,
            "textures": {"u_albedo_texture": texture.uuid},
        }))
        spec = MaterialImportPlugin().preload(str(path))
        manager.register_file(spec)
        return manager.get_material_asset_by_uuid(uid)

    try:
        yield manager, shader, texture, register
    finally:
        DefaultResourceManager._reset_for_testing()


def gate(monkeypatch, asset):
    entered, release = Event(), Event()
    calls = []
    original = asset.prepare_load

    def prepare(context, manager):
        calls.append((context.uuid, context.expected_version))
        value = original(context, manager)
        entered.set()
        if not release.wait(10):
            raise TimeoutError("load was not released")
        return value

    monkeypatch.setattr(asset, "prepare_load", prepare)
    return entered, release, calls


def test_preload_filters_direct_roots_but_two_materials_share_their_required_texture(catalog, monkeypatch):
    from termin.engine import ResourceSet, preload_resources

    _, _, texture, register = catalog
    first, second = register("Floor"), register("Roof")
    roots = ResourceSet()
    roots.add(texture.cached_data)
    roots.discard(texture.cached_data)
    empty = preload_resources(roots)
    assert empty.status == Status.LOADED and not texture.is_loaded
    entered, release, calls = gate(monkeypatch, texture)
    roots.add(first.cached_data)
    roots.add(second.cached_data)
    woke = Event()
    events = []

    def signal(status):
        events.append(status)
        woke.set()

    try:
        a = preload_resources(roots)
        assert entered.wait(5)
        b = preload_resources(roots)
        roots.discard(second.cached_data)
        del roots
        assert a.status == b.status == Status.PENDING
        a.on_complete(signal)
        assert a.cancel() and not a.cancel()
        assert a.wait() == Status.CANCELLED and events == [Status.CANCELLED]
        woke.clear()
        b.on_complete(signal)
        assert not woke.is_set() and not b.error
    finally:
        release.set()
    assert woke.wait(5) and b.status == b.wait() == Status.LOADED
    assert events == [Status.CANCELLED, Status.LOADED] and len(calls) == 1
    assert texture.cached_data.revision == 1
    for asset in (first, second):
        assert asset.cached_data.textures["u_albedo_texture"]._same_record(texture.cached_data)
    ready = ResourceSet()
    ready.add(texture.cached_data)
    loaded = preload_resources(ready)
    loaded.on_complete(events.append)
    assert loaded.status == Status.LOADED and len(events) == 3 and len(calls) == 1
    with pytest.raises(ValueError, match="already has a callback"):
        loaded.on_complete(signal)


def test_preload_reports_failed_root_and_retries_after_provider_shutdown(catalog, monkeypatch):
    from termin.engine import ResourceSet, preload_resources

    manager, _, texture, register = catalog
    material = register("BrokenPreload")
    roots = ResourceSet()
    roots.add(material.cached_data)

    def fail(context, manager):
        raise ValueError("controlled decode failure")

    with monkeypatch.context() as changes:
        changes.setattr(texture, "prepare_load", fail)
        failed = preload_resources(roots)
        assert failed.wait() == Status.FAILED
    assert material.uuid in failed.error and "tc_material" in failed.error
    assert not material.is_loaded
    entered, release, _ = gate(monkeypatch, texture)
    try:
        stopped = preload_resources(roots)
        assert entered.wait(5)
        set_resource_manager_factory(None)
        assert stopped.status == Status.CANCELLED
        assert material.uuid in stopped.error
        missing = preload_resources(roots)
        assert missing.status == Status.NO_PROVIDER and "provider" in missing.error
    finally:
        release.set()
    set_resource_manager_factory(lambda: manager)
    retry = preload_resources(roots)
    assert retry.wait() == Status.LOADED and not retry.error
    assert failed.status == Status.FAILED and stopped.status == Status.CANCELLED


@pytest.mark.parametrize("kind", ["texture", "shader"])
def test_two_materials_join_cold_dependency_without_blocking_or_reparsing(catalog, monkeypatch, kind):
    _, shader, texture, register = catalog
    first, second = register("First"), register("Second")
    dep = texture if kind == "texture" else shader
    entered, release, calls = gate(monkeypatch, dep)
    reads = []
    prepare = second.prepare_load

    def prepare_second(context, manager):
        reads.append(context.expected_version)
        return prepare(context, manager)

    monkeypatch.setattr(second, "prepare_load", prepare_second)
    with ThreadPoolExecutor(1) as pool:
        # C -> Python -> C with the first consumer retaining the publication.
        future = pool.submit(first.cached_data.read)
        try:
            assert entered.wait(5)
            observer = request(first)
            other = request(second)
            assert observer.status == other.status == Status.PENDING
            assert request(second, deferred=True).status == Status.PENDING
            assert second.data is None and dep.data is None
            assert first.cached_data.read() is None
            assert not first.is_loaded and not second.is_loaded
            assert first.cached_data.version == second.cached_data.version == 0
            assert len(calls) == 1
        finally:
            release.set()
        assert future.result(timeout=5) is not None
    assert observer.wait() == other.wait() == Status.LOADED
    assert reads == [0] and len(calls) == 1
    assert texture.cached_data.revision == 1
    for asset in (first, second):
        assert asset.is_loaded and asset.material.version == 1
        assert asset.material.shader_program_uuid == shader.uuid
        assert asset.material.textures["u_albedo_texture"]._same_record(texture.cached_data)
    gc.collect()
    records = {row["uuid"]: row["ref_count"] for row in tc_material_get_all_info()}
    assert records[first.uuid] == records[second.uuid] == 1


def test_queued_texture_behind_material_does_not_deadlock_single_executor(catalog, monkeypatch):
    _, _, texture, register = catalog
    asset = register("Queued")
    entered, release, calls = gate(monkeypatch, asset)
    try:
        material = request(asset, deferred=True)
        assert entered.wait(5)
        image = request(texture, deferred=True)
        assert image.status == material.status == Status.PENDING
    finally:
        release.set()
    assert image.wait() == material.wait() == Status.LOADED
    assert len(calls) == 1 and asset.material.version == 1


def test_failed_shared_dependency_propagates_then_both_materials_can_retry(catalog, monkeypatch):
    _, _, texture, register = catalog
    first, second = register("BadA"), register("BadB")
    entered, release = Event(), Event()

    def fail(context, manager):
        entered.set()
        assert release.wait(10)
        raise ValueError("controlled decode failure")

    with monkeypatch.context() as changes:
        changes.setattr(texture, "prepare_load", fail)
        try:
            a = request(first, deferred=True)
            assert entered.wait(5)
            b = request(second)
            assert b.status == Status.PENDING
        finally:
            release.set()
        assert a.wait() == b.wait() == Status.FAILED
    for asset in (first, second):
        assert not asset.is_loaded and asset.cached_data.version == 0
        assert asset.ensure_loaded() and asset.material.version == 1


def test_recursive_dependency_is_not_a_missing_shader(catalog, monkeypatch):
    _, shader, _, register = catalog
    asset = register("Cycle")
    calls = []

    def cycle(context, manager):
        calls.append(request(asset, parent=context).status)

    with monkeypatch.context() as changes:
        changes.setattr(shader, "prepare_load", cycle)
        assert request(asset).status == Status.FAILED
        assert calls == [Status.REENTRANT]
    assert asset.cached_data.version == 0
    assert asset.ensure_loaded()


def test_reload_keeps_resident_read_and_rejects_stale_publication(catalog, monkeypatch):
    _, _, _, register = catalog
    asset = register("Edit")
    record = asset.material
    old = record.read()
    entered, release, calls = gate(monkeypatch, asset)
    with ThreadPoolExecutor(1) as pool:
        job = pool.submit(request, asset, reload=True)
        try:
            assert entered.wait(5)
            assert request(asset).status == Status.LOADED
            assert record.read().version_key == old.version_key
            observer = request(asset, reload=True)
            assert observer.status == Status.PENDING
            record.name = "Concurrent"
        finally:
            release.set()
        assert job.result().status == observer.wait() == Status.FAILED
    assert calls == [(asset.uuid, 1)] and record.name == "Concurrent"
    assert record.version == old.version + 1 and old.phase_count > 0
    assert asset.reload() and record.version == old.version + 2


@pytest.mark.parametrize("cancel", [True, False])
def test_synchronous_dependency_propagates_cancel_or_failure(catalog, monkeypatch, capfd, cancel):
    _, _, texture, register = catalog
    material = register("Floor")

    def prepare(context, manager):
        if cancel:
            context.cancel()
            return None
        raise RuntimeError("test texture decoder failure")

    monkeypatch.setattr(texture, "prepare_load", prepare)
    capfd.readouterr()
    result = request(material)
    assert result.status == (Status.CANCELLED if cancel else Status.FAILED)
    assert material.cached_data.version == texture.cached_data.revision == 0
    out, err = capfd.readouterr()
    if cancel:
        assert "RuntimeError" not in out + err and "load failed" not in out + err
    else:
        assert "test texture decoder failure" in out + err


def test_detach_during_python_cancels_leader_and_suspended_material(catalog, monkeypatch, capfd):
    manager, _, texture, register = catalog
    first, second = register("First"), register("Waiting")
    entered, release, _ = gate(monkeypatch, texture)

    def factory():
        return manager

    factory_ref = weakref.ref(factory)
    set_resource_manager_factory(factory)
    del factory
    with ThreadPoolExecutor(1) as pool:
        future = pool.submit(request, first)
        try:
            assert entered.wait(5)
            joined, suspended = request(first), request(second)
            assert joined.status == suspended.status == Status.PENDING
            set_resource_manager_factory(None)
            assert joined.status == suspended.status == Status.CANCELLED
            assert factory_ref() is not None
            assert request(first).status == Status.NO_PROVIDER
        finally:
            release.set()
        assert future.result().status == Status.CANCELLED
    gc.collect()
    assert factory_ref() is None
    assert first.cached_data.version == second.cached_data.version == texture.cached_data.revision == 0
    out, err = capfd.readouterr()
    assert "RuntimeError" not in out + err
    assert "[ERROR] [resource_load] cancelled load" not in out + err


def test_staged_failure_retries_corrected_file_and_direct_registration(catalog, tmp_path):
    from termin.default_assets.render.material_asset import MaterialAsset

    manager, shader, _, register = catalog
    staged = register("Broken")
    staged.stage_source("{")
    assert request(staged).status == Status.FAILED
    assert staged.cached_data.version == 0
    assert staged.data.version == 1

    uid = str(uuid4())
    path = tmp_path / "Direct.material"
    path.write_text(json.dumps({"uuid": uid, "shader_uuid": shader.uuid}))
    asset = MaterialAsset(source_path=path, uuid=uid)
    manager.register_material_asset("Direct", asset)
    assert asset.cached_data.version == 0
    assert asset.data.version == 1


def test_reload_waits_for_cold_texture_and_bumps_asset_version_once(catalog, monkeypatch):
    _, _, texture, register = catalog
    asset = register("Reload")
    asset.stage_source(json.dumps({"uuid": asset.uuid, "shader": "Surface"}))
    previous = asset.material.read()
    version = asset.version
    entered, release, _ = gate(monkeypatch, texture)
    try:
        image = request(texture, deferred=True)
        assert entered.wait(5)
        first = request(asset, reload=True)
        second = request(asset, reload=True)
        assert first.status == second.status == Status.PENDING
        assert asset.material.read().version_key == previous.version_key
        assert asset.version == version
    finally:
        release.set()
    assert image.wait() == first.wait() == second.wait() == Status.LOADED
    assert asset.version == version + 1 and asset.material.version == previous.version + 1
    assert asset.material.textures["u_albedo_texture"]._same_record(texture.cached_data)


def test_suspended_import_cannot_write_into_reissued_uuid(catalog, monkeypatch):
    manager, _, texture, register = catalog
    asset = register("Retired")
    old = asset.cached_data
    entered, release, _ = gate(monkeypatch, texture)
    try:
        image = request(texture, deferred=True)
        assert entered.wait(5)
        suspended = request(asset)
        assert suspended.status == Status.PENDING
        manager.unregister_runtime_asset_by_uuid("material", asset.uuid)
        replacement = register("New", asset.uuid)
        assert not replacement.cached_data._same_record(old)
    finally:
        release.set()
    assert image.wait() == Status.LOADED and suspended.wait() == Status.FAILED
    assert old.version == replacement.cached_data.version == 0
    assert replacement.data.version == 1


def test_catalog_does_not_publish_missing_shader_and_standalone_import_rejects_pending(catalog, monkeypatch):
    from termin.default_assets.render.material_asset import _parse_material_content
    from termin.materials import TcMaterial

    _, shader, _, register = catalog
    asset = register("Missing")
    asset.stage_source(json.dumps({"uuid": asset.uuid, "shader": "NoSuchShader"}))
    assert request(asset).status == Status.FAILED
    assert asset.cached_data.version == 0

    target = TcMaterial.declare(str(uuid4()), "Standalone")
    entered, release, _ = gate(monkeypatch, shader)
    try:
        program = request(shader, deferred=True)
        assert entered.wait(5)
        with pytest.raises(RuntimeError, match="not ready"):
            _parse_material_content(json.dumps({"shader": shader.name}), destination=target)
        assert target.version == 0
    finally:
        release.set()
    assert program.wait() == Status.LOADED
    assert asset.data.version == 1
