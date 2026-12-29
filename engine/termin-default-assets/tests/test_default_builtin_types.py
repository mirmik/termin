import ast
from collections import Counter
from pathlib import Path

from termin.default_assets.builtin_types import (
    get_default_builtin_component_specs,
    get_default_builtin_frame_pass_specs,
)


def test_builtin_specs_include_default_components_and_passes() -> None:
    components = get_default_builtin_component_specs()
    passes = get_default_builtin_frame_pass_specs()

    for specs in (components, passes):
        counts = Counter(name for _, name in specs)
        assert not {name: n for name, n in counts.items() if n > 1}

    assert {
        ("termin.render_components", "CameraComponent"),
        ("termin.render_components", "CameraController"),
        ("termin.ui_components", "UIComponent"),
        ("termin.colliders.teleport_component", "TeleportComponent"),
        ("termin.audio.components.audio_source", "AudioSource"),
        ("termin.mesh.components.mesh_component", "MeshComponent"),
        ("termin.animation_components", "AnimationPlayer"),
        ("termin.skeleton_components", "SkeletonController"),
        ("termin.kinematic.kinematic_components", "ArticulationComponent"),
        ("termin.navmesh.agent_component", "NavMeshAgentComponent"),
        ("termin.render_passes", "ColorGradingComponent"),
        ("termin_voxel_components.component", "VoxelGridComponent"),
        ("termin.tween_components.component", "TweenManagerComponent"),
    } <= set(components)
    assert {
        ("termin.render_passes", "UIWidgetPass"),
        ("termin.render_passes", "HighlightPass"),
        ("termin.render_passes", "ImmediateDepthPass"),
        ("termin.render_passes", "UnifiedGizmoPass"),
        ("termin.render_components", "MaterialPass"),
        ("termin.render_framework", "GraphAliasPass"),
    } <= set(passes)


def test_default_builtin_components_exclude_experimental_physics_fem() -> None:
    component_specs = get_default_builtin_component_specs()

    assert not any(
        module_name == "termin.physics_fem"
        or module_name.startswith("termin.physics_fem.")
        for module_name, _class_name in component_specs
    )


def _default_assets_install_requirements() -> set[str]:
    setup_path = Path(__file__).resolve().parents[1] / "setup.py"
    tree = ast.parse(setup_path.read_text(encoding="utf-8"), filename=str(setup_path))
    setup_call = next(
        node
        for node in ast.walk(tree)
        if isinstance(node, ast.Call)
        and isinstance(node.func, ast.Name)
        and node.func.id == "setup"
    )
    install_requires = next(
        keyword.value
        for keyword in setup_call.keywords
        if keyword.arg == "install_requires"
    )
    return {
        item.value
        for item in install_requires.elts
        if isinstance(item, ast.Constant) and isinstance(item.value, str)
    }


def test_default_assets_do_not_require_experimental_physics_or_legacy_gui() -> None:
    assert not _default_assets_install_requirements() & {"termin-physics-fem", "tcgui"}
