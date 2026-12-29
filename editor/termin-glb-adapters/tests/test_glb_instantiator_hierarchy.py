from types import SimpleNamespace

import numpy as np

import termin_assets
from termin.glb_adapters.asset import GLBAsset
from termin.glb_adapters.instantiator import instantiate_glb
from termin.glb.loader import GLBNodeData, GLBSceneData


def test_instantiate_glb_preserves_single_imported_root_node(monkeypatch):
    materials = {"CookTorrancePBR": SimpleNamespace(is_valid=True)}
    manager = SimpleNamespace(get_material=materials.get)
    monkeypatch.setattr(termin_assets, "get_resource_manager", lambda: manager)

    scene_data = GLBSceneData()
    scene_data.nodes.append(
        GLBNodeData(
            name="Armature",
            children=[],
            mesh_index=None,
            translation=np.array([1.0, 2.0, 3.0], dtype=np.float32),
            rotation=np.array([0.0, 0.0, 0.0, 1.0], dtype=np.float32),
            scale=np.array([1.0, 1.0, 1.0], dtype=np.float32),
        )
    )
    scene_data.root_nodes = [0]

    result = instantiate_glb(GLBAsset(scene_data, name="Arthur"), name="Model")

    assert result.entity.name == "Model"
    children = result.entity.transform.children
    assert len(children) == 1
    imported_root = children[0].entity
    assert imported_root.name == "Armature"
    assert tuple(imported_root.transform.local_position()) == (1.0, 2.0, 3.0)
