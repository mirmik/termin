"""Print the source used by each part of a graph. Requires Graphics or Full."""

from importlib import import_module
from pathlib import Path
import sys

names = (
    "termin_build.python_overlay",
    "termin.plot",
    "termin.plot.gui_native.gallery",
    "termin.plot._plot_native",
)
before = set(sys.modules)

for name in names:
    module = import_module(name)
    print(name, "already loaded" if name in before else "new import")
    print("   ", Path(module.__file__).resolve())

print("termin.plot.__path__")
for directory in sys.modules["termin.plot"].__path__:
    print("   ", Path(directory).resolve())
