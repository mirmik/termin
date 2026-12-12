"""Show selected libraries mapped by two imports in a fresh Linux process."""

from pathlib import Path
import sys


def snapshot(title):
    names = {
        Path(line.split(maxsplit=5)[-1]).name
        for line in Path("/proc/self/maps").read_text().splitlines()
        if "/" in line
    }
    print(title)
    for name in sorted(names):
        if name.startswith((
            "_physics_native.", "_components_physics_native.",
            "libtermin_physics.", "libtermin_components_physics.",
            "libtermin_components_collision.", "libtermin_render.",
            "libtermin_render_core.", "libtermin_graphics2.", "libvulkan.",
        )):
            print("  ", name)
    print("  Python modules:", [name for name in sys.modules if name.startswith("termin.physics")])


snapshot("Before")
from termin.physics import RigidBody

snapshot(RigidBody.__name__)
from termin.physics_components import RigidBodyComponent

snapshot(RigidBodyComponent.__name__)
