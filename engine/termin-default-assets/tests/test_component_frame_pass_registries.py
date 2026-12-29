def test_owner_cleanup_revokes_python_kinds_without_resource_manager_catalogs() -> None:
    from termin.inspect.kind import KindRegistry
    from termin_modules.module_context import unregister_module_owner

    module_id = "resource_and_kind_owner_probe"
    try:
        KindRegistry.register_python(
            "owner-resource-kind",
            serialize=lambda value: value,
            deserialize=lambda value: value,
            owner=module_id,
        )
        assert KindRegistry.list_owned(module_id) == ["owner-resource-kind"]

        unregister_module_owner(module_id)

        assert KindRegistry.list_owned(module_id) == []
    finally:
        unregister_module_owner(module_id)


def test_module_owner_context_unregisters_python_component_registrations() -> None:
    import termin.bootstrap
    from termin.inspect import InspectField, InspectRegistry
    from termin.scene import ComponentRegistry, PythonComponent
    from termin_modules.module_context import (
        module_registration_context,
        publish_module_owner,
        unregister_module_owner,
    )

    termin.bootstrap.bootstrap_player()
    module_id = "owner_context_probe"
    component_name = "OwnerContextProbeComponent"
    component_registry = ComponentRegistry.instance()
    inspect_registry = InspectRegistry.instance()
    component_registry.unregister_python(component_name)
    unregister_module_owner(module_id)

    try:
        with module_registration_context(module_id, [__name__]):
            class OwnerContextProbeComponent(PythonComponent):
                inspect_fields = {
                    "value": InspectField(path="value", label="Value", kind="int")
                }

                def __init__(self):
                    super().__init__()
                    self.value = 7

            publish_module_owner(module_id)

        assert component_registry.has(component_name)
        assert component_name in component_registry.list_owned(module_id)
        assert inspect_registry.has_type(component_name)

        unregister_module_owner(module_id)

        assert not component_registry.has(component_name)
        assert not inspect_registry.has_type(component_name)
    finally:
        unregister_module_owner(module_id)
        termin.bootstrap.shutdown_player()


def test_module_owner_context_marks_python_frame_pass_runtime_type() -> None:
    from termin.inspect import _inspect_native
    from termin.render_framework import (
        PythonFramePass,
        tc_pass_registry_has,
        tc_pass_registry_unregister_python,
    )
    from termin.render_framework.python_pass import register_loaded_python_passes
    from termin_modules.module_context import (
        module_registration_context,
        publish_module_owner,
        unregister_module_owner,
    )

    module_id = "owner_context_pass_probe"
    pass_name = "OwnerContextProbeFramePass"

    tc_pass_registry_unregister_python(pass_name)
    register_loaded_python_passes()

    try:
        with module_registration_context(module_id, [__name__]):
            class OwnerContextProbeFramePass(PythonFramePass):
                pass

            assert not tc_pass_registry_has(pass_name)
            register_loaded_python_passes()
            assert not tc_pass_registry_has(pass_name)
            publish_module_owner(module_id)

        records = {
            record["name"]: record
            for record in _inspect_native.runtime_type_registry_snapshot()
        }
        record = records[pass_name]
        assert record["owner"] == module_id
        assert "termin.render.frame_pass" in record["facets"]

        unregister_module_owner(module_id)
        records = {
            record["name"]: record
            for record in _inspect_native.runtime_type_registry_snapshot()
        }
        assert pass_name not in records
        assert not tc_pass_registry_has(pass_name)

        register_loaded_python_passes()
        assert not tc_pass_registry_has(pass_name)
    finally:
        tc_pass_registry_unregister_python(pass_name)
        unregister_module_owner(module_id)


def test_render_config_types_use_canonical_paths() -> None:
    from termin.render import (
        RenderTargetConfig,
        ViewportConfig,
        deserialize_render_target_config,
        deserialize_viewport_config,
        serialize_render_target_config,
        serialize_viewport_config,
    )

    viewport_config = ViewportConfig()
    viewport_config.name = "Main"
    assert serialize_viewport_config(viewport_config)["name"] == "Main"
    assert deserialize_viewport_config({"name": "Main"}).name == "Main"

    render_target_config = RenderTargetConfig()
    render_target_config.name = "Target"
    assert serialize_render_target_config(render_target_config)["name"] == "Target"
    assert deserialize_render_target_config({"name": "Target"}).name == "Target"
