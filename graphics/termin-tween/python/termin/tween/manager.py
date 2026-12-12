"""TweenManager - manages and updates all active tweens."""

from __future__ import annotations

from collections.abc import Iterator
from typing import TYPE_CHECKING

from termin.tween.ease import Ease
from termin.tween.tween import (
    MoveTween,
    QuatValue,
    RotateTween,
    ScaleTween,
    Tween,
    TweenState,
    Vec3Value,
)

if TYPE_CHECKING:
    from termin.scene import Entity, GeneralTransform3


_TRANSFORM_TWEENS = (MoveTween, RotateTween, ScaleTween)


class TweenManager:
    """
    Manages active tweens and provides factory methods.

    Usage:
        tweens = TweenManager()

        # Create tweens
        tweens.move(entity.transform, target_pos, 1.0, ease=Ease.OUT_QUAD)
        tweens.rotate(entity.transform, target_quat, 0.5)
        tweens.scale(entity.transform, 2.0, 0.3)

        # In game loop
        tweens.update(dt)
    """

    def __init__(self):
        self._tweens: list[Tween] = []

    def update(self, dt: float) -> None:
        """Advance the initial batch once. Chained tweens start on the next tick."""
        try:
            for tween in tuple(self._tweens):
                if isinstance(tween, _TRANSFORM_TWEENS) and not tween.transform:
                    tween.kill()
                else:
                    tween.update(dt)
        finally:
            # Callbacks can append, kill or clear, including earlier entries.
            self._tweens = [tween for tween in self._tweens if tween.is_alive]

    def add(self, tween: Tween) -> Tween:
        """Add a custom tween to the manager."""
        self._tweens.append(tween)
        return tween

    def move(
        self,
        transform: "GeneralTransform3",
        target: Vec3Value,
        duration: float,
        ease: Ease = Ease.LINEAR,
        delay: float = 0.0,
    ) -> MoveTween:
        """Create a position tween."""
        tween = MoveTween(transform, target, duration, ease, delay)
        self._tweens.append(tween)
        return tween

    def rotate(
        self,
        transform: "GeneralTransform3",
        target: QuatValue,
        duration: float,
        ease: Ease = Ease.LINEAR,
        delay: float = 0.0,
    ) -> RotateTween:
        """Create a rotation tween (target is quaternion xyzw)."""
        tween = RotateTween(transform, target, duration, ease, delay)
        self._tweens.append(tween)
        return tween

    def scale(
        self,
        transform: "GeneralTransform3",
        target: Vec3Value | float,
        duration: float,
        ease: Ease = Ease.LINEAR,
        delay: float = 0.0,
    ) -> ScaleTween:
        """Create a scale tween (target can be float for uniform or vec3)."""
        tween = ScaleTween(transform, target, duration, ease, delay)
        self._tweens.append(tween)
        return tween

    def _matching(self, transform: GeneralTransform3 | None) -> Iterator[Tween]:
        for tween in self._tweens:
            if transform is None or (
                isinstance(tween, _TRANSFORM_TWEENS) and tween.transform == transform
            ):
                yield tween

    def kill_all(self, transform: GeneralTransform3 | None = None) -> int:
        """Kill running or paused tweens and return the number cancelled."""
        killed = 0
        for tween in self._matching(transform):
            if tween.is_alive:
                tween.kill()
                killed += 1
        return killed

    def kill_entity(self, entity: Entity) -> int:
        """Kill all tweens targeting this entity's transform."""
        return self.kill_all(entity.transform)

    def pause_all(self, transform: GeneralTransform3 | None = None) -> int:
        """Pause running tweens and return the number paused."""
        paused = 0
        for tween in self._matching(transform):
            if tween.state == TweenState.RUNNING:
                tween.pause()
                paused += 1
        return paused

    def resume_all(self, transform: GeneralTransform3 | None = None) -> int:
        """Resume paused tweens and return the number resumed."""
        resumed = 0
        for tween in self._matching(transform):
            if tween.state == TweenState.PAUSED:
                tween.resume()
                resumed += 1
        return resumed

    @property
    def count(self) -> int:
        """Entries retained until the next update, including paused tweens."""
        return len(self._tweens)

    def clear(self) -> None:
        """Remove all tweens without calling callbacks."""
        self.kill_all()
        self._tweens.clear()
