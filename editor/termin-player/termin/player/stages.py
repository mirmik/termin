"""One-shot frame graph inspection for the windowed source Player."""

from __future__ import annotations

from collections.abc import Callable, Mapping
from contextlib import ExitStack, closing
from dataclasses import dataclass, field

import numpy as np

from termin.engine import FrameGraphDebugger, FrameGraphDebuggerState, render

StageSource = str | tuple[str, str]


@dataclass(frozen=True)
class CapturePass:
    """One pipeline pass, its output fields and the resources it writes."""

    name: str
    enabled: bool
    passthrough: bool
    outputs: dict[str, str]
    writes: tuple[str, ...]


@dataclass(frozen=True)
class CaptureTarget:
    """Snapshot of one graph. The identity includes the native handle generations."""

    label: str
    renderable: bool
    passes: tuple[CapturePass, ...]
    resources: tuple[str, ...]
    _id: render.RenderExecutionTargetId = field(repr=False)
    _pipeline: tuple[int, int] = field(repr=False)


@dataclass(frozen=True)
class StageCapture:
    """Independent top-down float32 images. Color is RGBA and depth is scalar."""

    target: str
    stages: dict[str, np.ndarray]
    resources: dict[str, str]
    display: np.ndarray | None


def _describe(model: FrameGraphDebugger, target: render.RenderExecutionTargetInfo) -> CaptureTarget:
    passes = []
    resources = {}
    if target.renderable:
        if not model.select_target(target.id) or model.resolved_pipeline_handle != target.pipeline_handle:
            raise RuntimeError(f"Capture target changed: {target.label}")
        pipeline = target.pipeline
        resources = dict.fromkeys(model.resources())
        for info in model.passes():
            data = pipeline.get_pass_at(info.index).serialize_data() or {}
            writes = tuple(info.writes)
            # A demand-only target may not have a compiled schedule yet.
            resources.update(dict.fromkeys(writes))
            outputs = {key: value for key, value in data.items() if isinstance(value, str) and value in writes}
            passes.append(CapturePass(info.name, info.enabled, info.passthrough, outputs, writes))
    return CaptureTarget(target.label, target.renderable, tuple(passes), tuple(resources),
                         target.id, target.pipeline_handle)


def _capture_targets(manager) -> tuple[CaptureTarget, ...]:
    with closing(FrameGraphDebugger(manager)) as model:
        return tuple(_describe(model, target) for target in model.targets)


def _choose_target(model: FrameGraphDebugger, selector: str | CaptureTarget | None) -> CaptureTarget:
    targets = model.targets
    if isinstance(selector, CaptureTarget):
        matches = [t for t in targets if t.id == selector._id and t.pipeline_handle == selector._pipeline]
        name = selector.label
    else:
        matches = [t for t in targets if selector is None or t.label == selector]
        name = selector
    if len(matches) != 1:
        reason = "Ambiguous" if matches else "Unknown or stale"
        labels = [t.label for t in targets]
        raise ValueError(f"{reason} capture target {name!r}. Select a target from capture_targets(): {labels}")
    if not matches[0].renderable:
        raise RuntimeError(f"Capture target is not renderable: {matches[0].label}")
    return _describe(model, matches[0])


def _resolve(target: CaptureTarget, source: StageSource) -> str:
    if isinstance(source, str):
        resource = source
    elif isinstance(source, tuple) and len(source) == 2 and all(isinstance(s, str) for s in source):
        name, output = source
        matches = [p for p in target.passes if p.name == name]
        if len(matches) != 1:
            reason = "Ambiguous" if matches else "Unknown"
            raise ValueError(f"{reason} pass {name!r} in {target.label}. Passes: {[p.name for p in target.passes]}")
        frame_pass = matches[0]
        if output not in frame_pass.outputs:
            raise ValueError(f"Unknown output {output!r} of {name!r}. Outputs: {frame_pass.outputs}, "
                             f"written resources: {frame_pass.writes}")
        resource = frame_pass.outputs[output]
    else:
        raise ValueError(f"Expected a resource name or (pass, output) pair, got {source!r}")
    if resource not in target.resources:
        raise ValueError(f"Unknown resource {resource!r} in {target.label}. Resources: {target.resources}")
    return resource


def _check_writers(passes, resources: set[str]) -> None:
    # A passthrough can legitimately return the preceding writer's texture.
    # Such a copy does not represent the named pass requested by the caller.
    for writer in passes:
        if (not writer.enabled or writer.passthrough) and resources.intersection(writer.writes):
            reason = "disabled" if not writer.enabled else "passthrough"
            raise RuntimeError(f"Cannot capture pass {writer.name!r}: {reason}")


def _require_capture(observer, target: CaptureTarget, label: str):
    observer.refresh()
    if observer.resolved_pipeline_handle != target._pipeline:
        raise RuntimeError(f"Pipeline changed during capture of {label}")
    capture = observer.capture
    if observer.state == FrameGraphDebuggerState.Captured and capture.has_capture() and not capture.error:
        return capture
    reason = capture.error
    if not reason:
        if observer.state == FrameGraphDebuggerState.Suspended:
            reason = str(observer.suspend_reason)
        elif observer.state == FrameGraphDebuggerState.Error:
            reason = "resource unavailable or its capture boundary was skipped"
        else:
            reason = f"target did not produce the requested frame ({observer.state})"
    raise RuntimeError(f"No capture for {label}: {reason}")


def _read(device, texture, width: int, height: int, label: str, *, depth: bool = False) -> np.ndarray:
    if width <= 0 or height <= 0:
        raise RuntimeError(f"Invalid size {width}x{height} for {label}")
    pixels = np.empty((height, width) if depth else (height, width, 4), dtype=np.float32)
    read = device.read_texture_depth_float if depth else device.read_texture_rgba_float
    try:
        ok = read(texture, pixels)
    except Exception as error:
        raise RuntimeError(f"Readback failed for {label}: {error}") from error
    if not ok:
        raise RuntimeError(f"Readback failed for {label} ({width}x{height})")
    return pixels


def _capture_stages(
    manager, draw: Callable[[], None], display, sources: Mapping[str, StageSource],
    selector: str | CaptureTarget | None,
) -> StageCapture:
    if not isinstance(sources, Mapping) or not sources or any(not isinstance(k, str) or not k for k in sources):
        raise ValueError("Provide a non-empty mapping of stage names to resources or (pass, output) pairs")
    with ExitStack() as stack:
        first = stack.enter_context(closing(FrameGraphDebugger(manager)))
        target = _choose_target(first, selector)
        resources = {name: _resolve(target, source) for name, source in sources.items()}
        requested = set(resources.values())
        _check_writers(target.passes, requested)

        # Every request must be active before execution. In-place passes may
        # overwrite the same physical texture several times within one draw.
        observers = {}
        for resource in resources.values():
            if resource in observers:
                continue
            observer = first
            if observers:
                observer = stack.enter_context(closing(FrameGraphDebugger(manager)))
                if not observer.select_target(target._id) or observer.resolved_pipeline_handle != target._pipeline:
                    raise RuntimeError(f"Capture target changed: {target.label}")
            observer.request_resource(resource)
            observers[resource] = observer

        draw()
        # Render preparation can change a pass between selection and execution.
        _check_writers(first.passes(), requested)
        device = manager.render_engine.tgfx2_device
        if device is None:
            raise RuntimeError("No render device for stage capture")
        stages, images = {}, {}
        for name, resource in resources.items():
            if resource in images:
                stages[name] = images[resource].copy()
                continue
            label = f"{target.label} / {name} ({resource})"
            capture = _require_capture(observers[resource], target, label)
            images[resource] = stages[name] = _read(
                device, capture.capture_tex, capture.width, capture.height, label, depth=capture.is_depth,
            )
        final = None
        if display is not None:
            final = _read(device, display.color_tex, *display.framebuffer_size(), "Player display")
        return StageCapture(target.label, stages, resources, final)
