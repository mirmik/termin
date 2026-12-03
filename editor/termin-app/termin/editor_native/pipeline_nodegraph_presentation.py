"""Presentation policy for render pipeline graphs."""

from termin.nodegraph.model import Node, Socket


_SOCKET_COLORS = {
    "fbo": (0.39, 0.70, 0.39, 1.0),
    "color_texture": (0.30, 0.62, 0.92, 1.0),
    "depth_texture": (0.74, 0.56, 0.28, 1.0),
    "texture": (0.78, 0.62, 0.35, 1.0),
    "shadow": (0.45, 0.45, 0.70, 1.0),
    "flow": (0.88, 0.88, 0.90, 1.0),
}

_NODE_PALETTES = {
    "resource": {
        "body": (0.18, 0.24, 0.20, 1.0),
        "title": (0.26, 0.37, 0.28, 1.0),
        "border": (0.40, 0.52, 0.41, 1.0),
    },
    "effect": {
        "body": (0.28, 0.23, 0.18, 1.0),
        "title": (0.42, 0.31, 0.22, 1.0),
        "border": (0.56, 0.43, 0.32, 1.0),
    },
}
_SHADOW_MAP_PALETTE = {
    "body": (0.22, 0.20, 0.30, 1.0),
    "title": (0.34, 0.30, 0.47, 1.0),
    "border": (0.48, 0.44, 0.62, 1.0),
}
_OUTPUT_PALETTE = {
    "body": (0.21, 0.17, 0.24, 1.0),
    "title": (0.36, 0.23, 0.42, 1.0),
    "border": (0.54, 0.37, 0.62, 1.0),
}


def pipeline_node_palette(node: Node) -> dict[str, tuple[float, float, float, float]] | None:
    kind = node.data.get("node_type", node.kind)
    if kind == "resource" and node.data.get("graph_type", node.title) == "Shadow Maps":
        return _SHADOW_MAP_PALETTE
    if kind in ("output", "pipeline_output"):
        return _OUTPUT_PALETTE
    return _NODE_PALETTES.get(kind)


def pipeline_socket_color(
    _node: Node,
    socket: Socket,
    _direction: str,
) -> tuple[float, float, float, float] | None:
    return _SOCKET_COLORS.get(socket.socket_type)
