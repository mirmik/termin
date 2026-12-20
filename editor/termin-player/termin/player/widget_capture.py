"""Resolve HUD widgets against the last UI passes composited into the Player display."""

from __future__ import annotations

from math import ceil, floor

from termin.gui_native import TcDocument, WidgetRef


def _named_widgets(document: TcDocument, name: str):
    roots = [document.root_at(i) for i in range(document.root_count)]
    roots.extend(document.overlay_at(i) for i in range(document.overlay_count))
    pending = [document.ref(handle) for handle in roots]
    while pending:
        widget = pending.pop()
        if widget.name == name:
            yield widget
        pending.extend(widget.children)


def _painted_documents(display, viewport):
    for view in display.viewports:
        if not view.enabled or (viewport is not None and view.handle != viewport.handle):
            continue
        target = view.render_target
        if target is None or not target.enabled:
            continue
        pipeline = target.pipeline
        if pipeline is None:
            continue
        for render_pass in pipeline.passes:
            if render_pass.type_name != "UIWidgetPass" or not render_pass.enabled or render_pass.passthrough:
                continue
            for paint in render_pass.to_python().painted_documents:
                yield view.pixel_rect, paint


def _display_region(rect, extent, viewport, display_size):
    """Match DisplayPresenter's full-target blit, rounding only the final edges."""
    x, y, w, h = rect
    width, height = extent
    vx, vy, vw, vh = viewport
    dw, dh = display_size
    if w <= 0 or h <= 0 or vw <= 0 or vh <= 0:
        return None
    left = max(0, vx, floor(vx + x * vw / width))
    top = max(0, vy, floor(vy + y * vh / height))
    right = min(dw, vx + vw, ceil(vx + (x + w) * vw / width))
    bottom = min(dh, vy + vh, ceil(vy + (y + h) * vh / height))
    if left < right and top < bottom:
        return left, top, right, bottom
    return None


def widget_region(display, widget: str | WidgetRef, *, document=None, viewport=None) -> tuple[int, int, int, int]:
    if isinstance(widget, str):
        if not widget:
            raise ValueError("Widget name must not be empty")
        name = widget
    elif isinstance(widget, WidgetRef):
        if not widget.alive:
            raise ValueError("Stale widget reference")
        if document is not None and document != widget.document:
            raise ValueError("Widget belongs to a different document")
        document = widget.document
        name = widget.name
    else:
        raise TypeError("Expected a widget name or WidgetRef")

    if document is not None and not document.valid:
        raise ValueError("Stale UI document")
    painted = False
    matches = []
    for viewport_rect, (doc, width, height, regions) in _painted_documents(display, viewport):
        painted = True
        if document is not None and doc != document:
            continue
        candidates = _named_widgets(doc, name) if isinstance(widget, str) else (widget,)
        for candidate in candidates:
            handle = candidate.handle
            rect = regions.get((handle.index, handle.generation))
            matches.append((rect, (width, height), viewport_rect))

    if not painted:
        raise RuntimeError("No rendered UI documents. Check the viewport and UIWidgetPass, then call player.render()")
    if not matches:
        raise ValueError(f"Widget {name!r} not found in rendered UI documents")
    if len(matches) > 1:
        raise ValueError(f"Ambiguous widget {name!r}. Pass a WidgetRef or select document= and viewport=")
    rect, extent, viewport_rect = matches[0]
    if rect is None:
        raise ValueError(f"Widget {name!r} is hidden or was not painted in the last frame")
    region = _display_region(rect, extent, viewport_rect, display.framebuffer_size())
    if region is None:
        raise ValueError(f"Widget {name!r} is fully clipped or has empty bounds")
    return region
