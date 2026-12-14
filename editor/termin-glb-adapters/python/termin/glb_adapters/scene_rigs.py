"""Plan GLB animation and skeleton preparation without writing live pools from a worker."""

from __future__ import annotations

from dataclasses import dataclass

from termin.animation import TcAnimationClip
from termin.animation._animation_native import AnimationTrackDraft, tc_animation_is_loaded
from termin.default_assets.animation.asset import AnimationClipAsset
from termin.default_assets.skeleton.asset import SkeletonAsset
from termin.glb.native import NativeGLBSceneData
from termin.skeleton import TcSkeleton
from termin_assets import get_resource_manager

from .asset import GLBAsset


@dataclass(frozen=True)
class _Child:
    parent: GLBAsset
    key: str
    uuid: str
    record: TcAnimationClip | TcSkeleton
    asset_version: int
    record_version: int

    @property
    def skeleton(self):
        return isinstance(self.record, TcSkeleton)

    def prepare(self, source):
        if self.skeleton:
            index = 0 if self.key == "skeleton" else int(self.key.removeprefix("skeleton_"))
            if isinstance(source, NativeGLBSceneData):
                return source.native_document.prepare_skeleton_bones(index, **_rig_options(source))
            from .instantiator import glb_skin_bones

            return glb_skin_bones(source.skins[index], source.nodes)

        if isinstance(source, NativeGLBSceneData):
            clip = next((item for item in source.animations if item.resource_key == self.key), None)
            if clip is not None:
                tracks = source.native_document.prepare_animation_tracks(clip.native_index, **_rig_options(source))
                return AnimationTrackDraft(tracks)
        else:
            from termin.animation.clip import glb_track_data

            clip = next((item for item in source.animations if item.name == self.key), None)
            if clip is not None:
                return AnimationTrackDraft(glb_track_data(clip))
        raise ValueError(f"Missing animation '{self.key}' in '{self.parent.name}'")

    def validate(self, manager):
        asset = manager.get_asset_by_uuid(self.uuid)
        if (not isinstance(asset, (AnimationClipAsset, SkeletonAsset))
                or asset.embedded_parent is not self.parent or asset.embedded_parent_key != self.key):
            raise RuntimeError(f"GLB child '{self.uuid}' was replaced during scene preparation")
        record = asset.cached_data
        kind = TcSkeleton if self.skeleton else TcAnimationClip
        if (not isinstance(record, kind) or not self.record._same_record(record)
                or not record._same_record(kind.from_uuid(self.uuid))):
            raise RuntimeError(f"GLB record '{self.uuid}' is no longer published")
        if _loaded(record):
            return None  # Another consumer already supplied this record.
        if asset.version != self.asset_version or record.version != self.record_version:
            raise RuntimeError(f"Stale GLB preparation for '{self.uuid}'")
        return asset


def _rig_options(source):
    return dict(convert_to_z_up=source.convert_to_z_up, blender_z_up_fix=source.blender_z_up_fix,
                normalize_scale=source.normalize_scale)


def _loaded(record):
    return record.is_loaded if isinstance(record, TcSkeleton) else tc_animation_is_loaded(record)


def plan_scene_rigs(scene, manager):
    """Snapshot only GLB-backed declarations. Leave external clip formats to their providers."""
    groups = {}
    seen = set()

    def include(record):
        if record is None or not record.is_valid or _loaded(record) or record.uuid in seen:
            return
        asset = manager.get_asset_by_uuid(record.uuid)
        if not isinstance(asset, (AnimationClipAsset, SkeletonAsset)) or not isinstance(asset.embedded_parent, GLBAsset):
            return
        if asset.cached_data is None or not record._same_record(asset.cached_data):
            raise RuntimeError(f"Scene references a retired GLB child '{record.uuid}'")
        seen.add(record.uuid)
        parent = asset.embedded_parent
        groups.setdefault(parent, []).append(_Child(
            parent, asset.embedded_parent_key, record.uuid, record,
            asset.version, record.version,
        ))

    for player in scene.get_components_of_type("AnimationPlayer"):
        for clip in player.clips:
            include(clip)
    for controller in scene.get_components_of_type("SkeletonController"):
        include(controller.skeleton)
    if not groups:
        return None

    def prepare(cancelled):
        drafts = []
        for parent, children in groups.items():
            if cancelled():
                return None
            source = parent.child_source()
            for child in children:
                if cancelled():
                    return None
                drafts.append((child, child.prepare(source)))

        def publish():
            if get_resource_manager() is not manager:
                raise RuntimeError("Project catalog changed during GLB preparation")
            # Validate the whole batch before the first write to a legacy pool.
            targets = [child.validate(manager) for child, _ in drafts]
            for (child, data), asset in zip(drafts, targets, strict=True):
                if asset is None:
                    continue
                record = asset.cached_data
                if child.skeleton:
                    record.set_bones(data)
                else:
                    TcAnimationClip.publish_tracks(child.key, child.uuid, 1.0, True, data)
                asset.set_runtime_data(record, loaded=True)

        return publish

    return prepare
