"""Catalog adapters for material, texture and shader program load requests."""

from __future__ import annotations

from types import GeneratorType

from termin.base import ResourceLoadStatus as LoadStatus
from termin.materials._materials_native import (
    ResourceLoadRequest,
    _defer_resource,
    _register_loader,
    _unregister_loader,
)
from termin_assets.resource_handle import get_resource_manager, register_resource_provider


def is_catalog_asset(asset) -> bool:
    # Once coordinated, detaching this catalog must never enable a second,
    # uncoordinated load of the same declaration.
    if not asset._coordinated:
        manager = get_resource_manager()
        if manager is not None and manager.get_asset_by_uuid(asset.uuid) is asset:
            asset._coordinated = True
    return asset._coordinated


def request(asset, *, reload=False, parent=None, deferred=False):
    """Request an exact generation. Only independent consumers may wait."""
    record = asset.cached_data
    if record is None:
        raise ValueError(f"No native declaration for '{asset.uuid}'")
    return ResourceLoadRequest(record, reload=reload, parent=parent, deferred=deferred)


def _check_owner(manager, asset, record):
    if manager.get_asset_by_uuid(asset.uuid) is not asset or asset.cached_data is not record:
        raise RuntimeError(f"Catalog changed while preparing '{asset.uuid}'")


def _publication(context, manager, asset, record, publish):
    if publish is None:
        return None
    reload = context.reload

    def commit():
        _check_owner(manager, asset, record)
        if not publish():
            return False
        if reload:
            asset._bump_version()
        return True

    return commit


def _drive(context, manager, asset, record, steps, value=None):
    """Feed resolved records into a preparation without blocking its executor."""
    while True:
        if context.cancelled:
            return None
        _check_owner(manager, asset, record)
        try:
            dependency = steps.send(value)
        except StopIteration as done:
            return _publication(context, manager, asset, record, done.value)
        if context.cancelled:
            return None
        value = dependency.cached_data
        _check_owner(manager, dependency, value)
        child = request(dependency, parent=context)
        status = child.status
        if status == LoadStatus.CANCELLED:
            context.cancel()
            return None
        if status == LoadStatus.PENDING:
            def resume(next_context, dependency=dependency, resolved=value):
                _check_owner(manager, dependency, resolved)
                return _drive(next_context, manager, asset, record, steps, resolved)

            _defer_resource(context, child, resume)
            return None
        if status != LoadStatus.LOADED:
            raise RuntimeError(f"Dependency '{dependency.uuid}' of '{asset.uuid}' returned {status}")
        _check_owner(manager, dependency, value)


def register_loader(kind, asset_type):
    """Capture one catalog lifetime. Preparation returns a checked commit callable."""
    def install(factory, submit):
        def prepare(context):
            manager = factory()
            asset = manager.get_asset_by_uuid(context.uuid) if manager is not None else None
            if not isinstance(asset, asset_type):
                raise LookupError(f"No {kind} in catalog for '{context.uuid}'")
            record = asset.cached_data
            if record is None or not context.matches(record):
                raise RuntimeError(f"Retired {kind} declaration for '{context.uuid}'")
            asset._coordinated = True
            result = asset.prepare_load(context, manager)
            if isinstance(result, GeneratorType):
                return _drive(context, manager, asset, record, result)
            return _publication(context, manager, asset, record, result)

        token = _register_loader(kind, prepare, submit)
        return lambda: _unregister_loader(token)

    register_resource_provider(install)
