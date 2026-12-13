from termin.bootstrap import bootstrap_player as start, shutdown_player as stop
from termin.default_assets.builtin_types import get_default_builtin_component_specs
from termin.scene import ComponentRegistry

registry = ComponentRegistry.instance()
names = {name for _, name in get_default_builtin_component_specs()}
print("CameraComponent", registry.has("CameraComponent"))
start()
try:
    registered = {name for name in names if registry.has(name)}
    print("found", len(registered), "of", len(names))
    for name in ("CameraComponent", "TweenManagerComponent", "FEMPhysicsWorldComponent"):
        print(name, name in names, registry.has(name))
finally:
    stop()
print("CameraComponent", registry.has("CameraComponent"))
