import gc
import weakref

import pytest


def _owned_component_type(type_name, owner, category, display_name):
    from termin.scene import PythonComponent, publish_python_component
    from termin_modules.module_context import (
        register_module_packages,
        unregister_module_packages,
    )

    package = f"tests.component_owner.{owner}"
    register_module_packages(owner, [package])
    try:
        cls = type(
            type_name,
            (PythonComponent,),
            {
                "__module__": package,
                "component_category": category,
                "component_display_name": display_name,
            },
        )
        publish_python_component(cls, owner=owner)
        return cls
    finally:
        unregister_module_packages(owner)


@pytest.fixture(scope="module", autouse=True)
def _component_runtime():
    import termin.bootstrap

    termin.bootstrap.bootstrap_player()
    yield
    termin.bootstrap.shutdown_player()


def test_python_component_metadata_is_registered() -> None:
    from termin.inspect import InspectRegistry
    from termin.scene import ComponentRegistry, PythonComponent, publish_python_component

    class MetadataProbeComponent(PythonComponent):
        component_category = "Gameplay"
        component_display_name = "Metadata Probe"

    publish_python_component(MetadataProbeComponent)

    registry = ComponentRegistry.instance()
    try:
        info = registry.get_info("MetadataProbeComponent")

        assert info["category"] == "Gameplay"
        assert info["display_name"] == "Metadata Probe"
        assert info["kind"] == "python"
        assert not info["is_abstract"]

        fields = InspectRegistry.instance().all_fields("MetadataProbeComponent")
        assert "display_name" not in {field.path for field in fields}
        assert "display_name" not in MetadataProbeComponent().serialize_data()
        with pytest.raises(TypeError, match="display_name"):
            MetadataProbeComponent(display_name="Instance")
    finally:
        registry.unregister_python("MetadataProbeComponent")


def test_one_exact_component_type_per_entity() -> None:
    from termin.scene import ComponentRegistry, PythonComponent, TcScene, publish_python_component

    class SingleSlotProbe(PythonComponent):
        pass

    publish_python_component(SingleSlotProbe, owner="single-component-test")
    scene = TcScene.create("unique-types")
    try:
        parent = scene.create_entity("parent")
        original = SingleSlotProbe()
        parent.add_component(original)
        candidate = SingleSlotProbe()
        for add in (
            lambda: parent.add_component(candidate),
            lambda: parent.add_component("SingleSlotProbe"),
            lambda: parent.add_component_by_name("SingleSlotProbe"),
        ):
            with pytest.raises(ValueError, match="SingleSlotProbe"):
                add()
            assert parent.components == [original]
        assert candidate.entity is None
        child = parent.create_child("second")
        child.add_component(candidate)
        assert child.components == [candidate]
        parent.remove_component(original)
        parent.add_component_by_name("SingleSlotProbe")
        assert len(parent.components) == 1
    finally:
        scene.destroy()
        ComponentRegistry.instance().unregister_python("SingleSlotProbe")


def test_duplicate_types_rejected_before_scene_load() -> None:
    from termin.scene import TcScene
    from termin.scene.scene_file import extract_scene_data

    child = {"uuid": "child", "components": [
        {"type": "MissingClock", "source_id": "a"},
        {"type": "MissingClock", "source_id": "b"},
    ]}
    data = {"entities": [{"uuid": "root", "children": [child]}], "time_scale": 4.0}
    with pytest.raises(ValueError, match="duplicate component type 'MissingClock'"):
        extract_scene_data(data, "duplicate.scene")
    scene = TcScene.create("reject-duplicates")
    try:
        before = scene.serialize()
        with pytest.raises(ValueError, match="duplicate component type 'MissingClock'"):
            scene.load_from_data(data)
        assert scene.serialize() == before
    finally:
        scene.destroy()


def test_python_component_category_inherits_from_base() -> None:
    from termin.scene import ComponentRegistry, PythonComponent, publish_python_component

    class MetadataProbeBaseComponent(PythonComponent):
        component_category = "Gameplay"

    class MetadataProbeDerivedComponent(MetadataProbeBaseComponent):
        pass

    publish_python_component(MetadataProbeDerivedComponent)

    registry = ComponentRegistry.instance()
    try:
        info = registry.get_info("MetadataProbeDerivedComponent")

        assert info["category"] == "Gameplay"
        assert info["display_name"] == "Metadata Probe Derived Component"
    finally:
        registry.unregister_python("MetadataProbeDerivedComponent")
        registry.unregister_python("MetadataProbeBaseComponent")


def test_python_component_requirements_are_registered() -> None:
    from termin.scene import ComponentRegistry, PythonComponent, publish_python_components

    class RequiredMetadataProbeComponent(PythonComponent):
        pass

    class DependentMetadataProbeComponent(PythonComponent):
        required_components = ("RequiredMetadataProbeComponent",)

    publish_python_components(
        [RequiredMetadataProbeComponent, DependentMetadataProbeComponent],
        owner="termin-scene-python",
    )

    registry = ComponentRegistry.instance()
    try:
        assert registry.requirements_of("DependentMetadataProbeComponent") == [
            "RequiredMetadataProbeComponent"
        ]
    finally:
        registry.unregister_python("DependentMetadataProbeComponent")
        registry.unregister_python("RequiredMetadataProbeComponent")


def test_ownerless_python_component_descriptor_is_rejected() -> None:
    from termin.scene import ComponentRegistry

    registry = ComponentRegistry.instance()
    assert not registry.register_python(
        "OwnerlessPythonComponent",
        object,
        "",
        "PythonComponent",
        {},
        {},
        "Project",
        "Ownerless",
        [],
        [],
    )
    assert not registry.has("OwnerlessPythonComponent")


def test_same_owner_python_component_reload_replaces_factory_and_metadata() -> None:
    from termin.scene import ComponentRegistry

    registry = ComponentRegistry.instance()
    type_name = "DuplicateOwnedPythonComponent"
    owner = "component-registration-reload-test"
    first = _owned_component_type(
        type_name, owner, "First Category", "First Display Name"
    )
    try:
        second = _owned_component_type(
            type_name, owner, "Second Category", "Second Display Name"
        )

        assert registry.get_class(type_name) is second
        assert registry.get_class(type_name) is not first
        info = registry.get_info(type_name)
        assert info["category"] == "Second Category"
        assert info["display_name"] == "Second Display Name"
    finally:
        registry.unregister_python(type_name)


def test_cross_owner_python_component_collision_preserves_existing_registration() -> None:
    from termin.scene import ComponentRegistry

    registry = ComponentRegistry.instance()
    type_name = "DuplicateCrossOwnerPythonComponent"
    first = _owned_component_type(
        type_name,
        "component-registration-first-owner",
        "First Category",
        "First Display Name",
    )
    try:
        with pytest.raises(RuntimeError, match="another component owns"):
            _owned_component_type(
                type_name,
                "component-registration-second-owner",
                "Second Category",
                "Second Display Name",
            )

        assert registry.get_class(type_name) is first
        info = registry.get_info(type_name)
        assert info["category"] == "First Category"
        assert info["display_name"] == "First Display Name"
    finally:
        registry.unregister_python(type_name)


def test_python_component_descriptor_owns_and_releases_factory_class() -> None:
    from termin.scene import ComponentRegistry

    registry = ComponentRegistry.instance()
    type_name = "OwnedFactoryLifetimeComponent"
    cls = type(type_name, (), {})
    class_ref = weakref.ref(cls)
    try:
        assert registry.register_python(
            type_name,
            cls,
            "component-owned-factory-lifetime-test",
            None,
            {},
            {},
            "Tests",
            "Owned factory lifetime",
            [],
            [],
        )
        assert registry.get_class(type_name) is cls
        assert registry.unregister_python(type_name)
    finally:
        registry.unregister_python(type_name)

    del cls
    gc.collect()
    assert class_ref() is None
