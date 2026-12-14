import pytest

from termin.bootstrap import bootstrap_player
from termin.engine import ResourceSet, SceneMode, collect_inspect_resources, collect_scene_resources
from termin.graphics import TcTexture
from termin.inspect import inspect
from termin.materials import TcMaterial
from termin.mesh import TcMesh
from termin.scene import PythonComponent, TcScene, publish_python_component
from termin.scene.python_component import unregister_python_component_owner


def test_collect_resources_inherited_fields_and_overrides():
    bootstrap_player()
    owner = "test_scene_resource_collection"
    calls = []

    def forbidden(component):
        raise AssertionError("Getter for an unrelated or masked field was invoked")

    class ResourceBase(PythonComponent):
        inherited = inspect(None, kind="tc_mesh", is_inspectable=False, is_serializable=False)
        masked = inspect(None, kind="tc_material", getter=forbidden)

    class ResourceFields(ResourceBase):
        masked = inspect("", kind="string", getter=forbidden)
        slots = inspect(None, kind="list[tc_material]")
        optional = inspect(None, kind="tc_texture")
        computed = inspect(None, kind="tc_material", getter=lambda self: self.slots[0])

        def start(self):
            calls.append("start")

    class ResourceExtension(ResourceFields):
        def collect_resources(self):
            calls.append("extend")
            result = collect_inspect_resources(self)
            result.add(self.extra)
            return result

    class ResourceReplacement(PythonComponent):
        ignored = inspect(None, kind="tc_material", getter=forbidden)

        def collect_resources(self):
            calls.append("replace")
            return [self.extra]

    publish_python_component(ResourceExtension, owner=owner)
    publish_python_component(ResourceReplacement, owner=owner)
    scene = TcScene.create("resource-fields")
    try:
        assert len(collect_scene_resources(scene)) == 0
        mesh = TcMesh.get_or_create("test-collect-mesh")
        texture = TcTexture.get_or_create("test-collect-texture")
        material = TcMaterial.declare("test-collect-material", "cold")
        extra = TcMaterial.declare("test-collect-extra", "extra")
        component = ResourceExtension()
        component.enabled = False
        component.inherited = mesh
        component.slots = [material, None, material]
        component.extra = texture
        scene.create_entity("extension").add_component(component)
        replacement = ResourceReplacement()
        replacement.extra = extra
        scene.create_entity("replacement").add_component(replacement)
        result = collect_scene_resources(scene)
        assert sorted(calls) == ["extend", "replace"]
        assert scene.get_mode() == SceneMode.INACTIVE
        assert len(result) == 4
        assert all(item in result for item in (mesh, texture, material, extra))
        assert not material.is_loaded
        result.discard(material)
        result.discard(material)
        assert material not in result and len(result) == 3
        result.add(material)
        result.add(material)
        assert len(result) == 4
        copy = ResourceSet()
        for item in result:
            copy.add(item)
            result.discard(item)
        assert len(result) == 0 and len(copy) == 4
    finally:
        scene.destroy()
        unregister_python_component_owner(owner)


def test_native_material_slots_preserve_record_identity():
    bootstrap_player()
    from termin.render_components import MeshRenderer

    scene = TcScene.create("resource-slots")
    try:
        first = TcMaterial.declare("test-collect-first", "first")
        old = TcMaterial.declare("test-collect-slot", "slot")
        renderer = MeshRenderer(material=first)
        renderer.set_material_slot(2, old)
        scene.create_entity("renderer").add_component(renderer)
        assert old._unpublish()
        new = TcMaterial.declare("test-collect-slot", "new")
        resources = collect_scene_resources(scene)
        assert first in resources and old in resources and new not in resources
        assert len(resources) == 2
        assert not any(item.is_loaded for item in resources)
    finally:
        scene.destroy()


def test_invalid_resource_field_fails_collection_and_can_be_corrected():
    bootstrap_player()
    owner = "test_invalid_resource_field"

    class InvalidResourceField(PythonComponent):
        surface = inspect(None, kind="tc_material")

    publish_python_component(InvalidResourceField, owner=owner)
    scene = TcScene.create("invalid-resource-field")
    try:
        component = InvalidResourceField()
        material = TcMaterial.declare("test-retry-material", "retry")
        component.surface = material.uuid
        scene.create_entity("invalid").add_component(component)
        with pytest.raises(RuntimeError, match="Failed to collect scene resources"):
            collect_scene_resources(scene)
        component.surface = material
        assert material in collect_scene_resources(scene)
        assert not material.is_loaded
    finally:
        scene.destroy()
        unregister_python_component_owner(owner)
