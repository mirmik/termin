from termin_nanobind.runtime import preload_sdk_libs

preload_sdk_libs("termin_components_mesh")

from termin.mesh.components._components_mesh_native import MeshComponent

__all__ = ["MeshComponent"]
