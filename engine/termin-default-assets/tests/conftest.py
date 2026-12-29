import pytest


@pytest.fixture
def plugin_manager():
    """Keep the native UUID loader bound to this test's catalog."""
    from termin.default_assets.resource_manager import DefaultResourceManager
    from termin_assets import set_resource_manager_factory

    manager = DefaultResourceManager()
    set_resource_manager_factory(lambda: manager)
    try:
        yield manager
    finally:
        set_resource_manager_factory(None)
        manager.clear_runtime_state()
