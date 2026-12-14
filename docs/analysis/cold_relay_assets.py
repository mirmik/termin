"""CPU diagnostic for #4287. Run each case in a fresh SDK process on a project copy."""

import argparse
from collections import defaultdict
from concurrent.futures import ThreadPoolExecutor
from contextlib import ExitStack
from functools import wraps
import json
from pathlib import Path
import sys
from threading import Barrier, Event
from time import perf_counter, sleep
from types import SimpleNamespace
from unittest.mock import patch

from termin.bootstrap import bootstrap_player
from termin.default_assets.mesh.asset import MeshAsset
from termin.default_assets.render.material_asset import MaterialAsset
from termin.default_assets.render.resource_loading import LoadStatus, request
from termin.default_assets.render.shader_asset import ShaderAsset
from termin.default_assets.render.texture_asset import TextureAsset
from termin.default_assets.resource_manager import DefaultResourceManager
from termin.engine import SceneKey, SceneResourcePolicy, SceneRole, world_context
from termin.player import PlayerRuntime, bake_lighting
from termin.project_modules import runtime_scene
from termin.render import BakedLighting, configure_project_render_phases, scene_render_state
from termin.stdlib import sync_stdlib
from termin_assets.data_asset import DataAsset

MENU_MATERIAL = "1882d9c8-2d00-5a36-b43a-0b7a0488c3c5"
MATERIAL = "031495ee-16ad-5160-8154-17f0c619ba26"
MESH = "4c0f57f3-03c9-56e7-8d9e-272e56fc1aba"
SIBLING = "150fed35-6403-5024-9c9d-87218fbfa385"


def initialize(game, background, *, modules=False):
    bootstrap_player()
    game._bootstrap_started = True
    configure_project_render_phases(game.render_phase_names)
    game._configure_backend_default()
    game._ensure_texture_registry()
    if not game._ensure_engine_core():
        raise RuntimeError("EngineCore initialization failed")
    game._engine.scene_manager.configure_entity_classification(game.layer_names, game.flag_names)
    if not game._configure_shader_runtime():
        raise RuntimeError("Shader runtime initialization failed")
    game._resource_manager = DefaultResourceManager.instance()
    game._register_components()
    game._scan_project_assets()
    if modules:
        game._project_modules_runtime = game._load_modules()
    if not game._engine.begin_session():
        raise RuntimeError("Cannot start diagnostic session")
    game._session_started = True
    runtime_scene.install_project_scene_provider(game._engine, game.project_path, background=background)
    game.scene = game._engine.load_initial_scene(game.scene_name)
    if game.scene is None:
        raise RuntimeError("Cannot load MainMenu")
    return game.resource_manager


def load_mission(game, identity, menu=None):
    world = world_context(game.scene)
    # Isolate population from the independent collector and preload probes below.
    if not world.preload_scene(identity, resources=SceneResourcePolicy.skip()):
        raise RuntimeError("Cannot queue mission")
    deadline = perf_counter() + 30
    count = 0
    while world.scene_load_status.pending:
        game._engine.tick(0.0)
        if not world.scene_load_status.pending:
            break
        if perf_counter() > deadline:
            raise TimeoutError("Mission did not finish")
        if menu is not None:
            if menu.read() is None:
                raise RuntimeError("Lost menu material")
            count += 1
        sleep(0.016)
    if menu is not None:
        print("PROBE menu_reads", count)
    if world.scene_load_status.error:
        raise RuntimeError(world.scene_load_status.error)
    return game._engine.scene_manager.get_scene(SceneKey(identity, SceneRole.RUNTIME))


def read(catalog, kind, uuid):
    handle = catalog.get_asset_by_uuid(uuid).cached_data
    return handle.mesh if kind == "MeshAsset" else handle.read()


def prefetch(catalog, requests):
    for kind, uuid in requests:
        if read(catalog, kind, uuid) is None:
            raise RuntimeError(f"Cannot preload {kind} {uuid}")


def measure(game, catalog, args):
    timings = defaultdict(list)
    requests = []

    def timed(func, label=None):
        @wraps(func)
        def wrapper(*a, **kw):
            start = perf_counter()
            result = func(*a, **kw)
            elapsed = (perf_counter() - start) * 1000
            name = label or type(a[0]).__name__
            timings[name].append(elapsed)
            if not label:
                asset = a[0]
                print("PROBE load", name, asset.uuid, asset.name, result, round(elapsed, 2))
                if name in ("MaterialAsset", "MeshAsset"):
                    requests.append((name, asset.uuid))
            return result
        return wrapper

    original = MaterialAsset.prepare_load

    def timed_material(asset, *a, **kw):
        start = perf_counter()
        publication = yield from original(asset, *a, **kw)
        elapsed = (perf_counter() - start) * 1000
        timings["MaterialAsset"].append(elapsed)
        requests.append(("MaterialAsset", asset.uuid))
        print("PROBE prepare MaterialAsset", asset.uuid, asset.name, round(elapsed, 2))
        return publication

    if args.preload:
        manifest = json.loads(args.preload.read_text())
        with ThreadPoolExecutor(1) as pool:
            pool.submit(timed(prefetch, "preload"), catalog, manifest).result()

    with ExitStack() as stack:
        stack.enter_context(patch.object(DataAsset, "_load", timed(DataAsset._load)))
        stack.enter_context(patch.object(MeshAsset, "prepare_geometry", timed(MeshAsset.prepare_geometry)))
        stack.enter_context(patch.object(MaterialAsset, "prepare_load", timed_material))
        for cls in (ShaderAsset, TextureAsset):
            stack.enter_context(patch.object(cls, "prepare_load", timed(cls.prepare_load, cls.__name__)))
        for cls, name in [(bake_lighting.Lighting, "read"), (bake_lighting.Geometry, "collect")]:
            wrapper = timed(vars(cls)[name].__func__, name)
            stack.enter_context(patch.object(cls, name, classmethod(wrapper)))
        # Wrap the entry point imported by the player. Keep the native handle
        # and scene attachment untouched, including on the worker path.
        native = timed(BakedLighting.load, "BakedLighting.load")
        stack.enter_context(patch("termin.render.BakedLighting", SimpleNamespace(load=native)))
        apply = timed(runtime_scene.apply_baked_lighting, "apply_baked_lighting")
        stack.enter_context(patch.object(runtime_scene, "apply_baked_lighting", apply))
        materialize = timed(load_mission, "materialize")
        menu = catalog.get_asset_by_uuid(MENU_MATERIAL).cached_data if args.worker else None
        scene = materialize(game, args.scene, menu)
    if scene is None or scene_render_state(scene).baked_lighting is None:
        raise RuntimeError("Expected a readable lighting file")
    if "BakedLighting.load" not in timings or "read" in timings or "collect" in timings:
        raise RuntimeError("Scene loading must use the native artifact reader without collecting bake inputs")
    for name, calls in timings.items():
        print("PROBE inclusive_ms", name, len(calls), round(sum(calls), 2))
    if args.save:
        args.save.write_text(json.dumps(requests, indent=2) + "\n")


def collide(game, catalog, args):
    mesh = args.block == "mesh"
    kind, uuid = ("MeshAsset", MESH) if mesh else ("MaterialAsset", MATERIAL)
    cls, method, target = ((MeshAsset, "prepare_geometry", MESH) if mesh
                           else (MaterialAsset, "prepare_load", MATERIAL))
    original = vars(cls)[method]
    entered, release, expired = Event(), Event(), Event()

    def blocked(asset, *a, **kw):
        if mesh:
            draft = original(asset, *a, **kw)
        if asset.uuid == target:
            entered.set()
            if not release.wait(30):
                expired.set()
                raise TimeoutError("Worker was not released")
        return draft if mesh else original(asset, *a, **kw)

    with patch.object(cls, method, blocked), ThreadPoolExecutor(1) as pool:
        future = pool.submit(read, catalog, kind, uuid)
        try:
            if not entered.wait(15):
                raise TimeoutError("Worker did not reach the barrier")
            if mesh:
                from termin.mesh import MeshLoadRequest

                observer = MeshLoadRequest(catalog.get_asset_by_uuid(MESH).cached_data)
                sibling = catalog.get_asset_by_uuid(SIBLING)
                print("PROBE parent_loaded", sibling.embedded_parent.is_loaded,
                      "sibling_ready", sibling.cached_data.mesh is not None)
            else:
                observer = request(catalog.get_asset_by_uuid(MATERIAL))
            print("PROBE request", observer.status)
            if observer.status != LoadStatus.PENDING:
                raise RuntimeError("Second consumer failed to join the blocked load")
            print("PROBE same_ready", read(catalog, kind, uuid) is not None,
                  "menu_version", read(catalog, "MaterialAsset", MENU_MATERIAL).version)
            scene = load_mission(game, args.scene)
            print("PROBE accepted", scene is not None, "lighting",
                  scene is not None and scene_render_state(scene).has_sky_visibility)
            if (scene is None or not scene_render_state(scene).has_sky_visibility
                    or observer.status != LoadStatus.PENDING):
                raise RuntimeError("Lighting must attach while the resource is still pending")
        finally:
            release.set()
        if future.result() is None or expired.is_set() or read(catalog, kind, uuid) is None:
            raise RuntimeError("Worker failed or published no data")
    print("PROBE request_after", observer.status)
    if observer.status != LoadStatus.LOADED:
        raise RuntimeError("Joined request did not complete")
    if mesh:
        print("PROBE sibling_after", sibling.cached_data.mesh is not None)
    print("PROBE after", scene_render_state(scene).has_sky_visibility)
    if not scene_render_state(scene).has_sky_visibility:
        raise RuntimeError("Resource publication detached lighting")


def replace_after_load(game, catalog, args):
    from termin.mesh import TcMesh

    scene = load_mission(game, args.scene)
    state = scene_render_state(scene)
    print("PROBE first_lighting", state.has_sky_visibility)
    handle = catalog.get_asset_by_uuid(MESH).cached_data
    old = handle.mesh
    vertices = old.get_vertices_buffer().copy().reshape(old.vertex_count, -1)
    vertices[:, old.layout.find("position")["offset"] // 4] += 1
    candidate = TcMesh.from_interleaved_with_submeshes(
        vertices, old.vertex_count, old.get_indices_buffer(), old.layout, old.submeshes)
    handle._replace_content(candidate, old.version)
    print("PROBE replaced", old.version, handle.mesh.version, "lighting", state.has_sky_visibility)
    if old.version == handle.mesh.version or not state.has_sky_visibility:
        raise RuntimeError("Expected new geometry with the same lighting attached")


def measure_sharing(args):
    from termin.scene import TcScene

    path = bake_lighting.lighting_path(args.project / args.scene)
    readers = args.share
    barrier = Barrier(readers)

    def load():
        barrier.wait(timeout=15)
        result = BakedLighting.load(path)
        if result is None:
            raise RuntimeError(f"Missing file {path}")
        return result

    def memory():
        with Path("/proc/self/status").open() as stream:
            return {key: int(value.split()[0]) / 1024 for key, value in
                    (line.split(":", 1) for line in stream) if key in {"VmRSS", "VmHWM"}}

    def report(step, start, before):
        elapsed = (perf_counter() - start) * 1000
        after = memory()
        print("PROBE", step, "ms", round(elapsed, 2), "rss_delta_MiB", round(after["VmRSS"] - before["VmRSS"], 2),
              "peak_MiB", round(after["VmHWM"], 2))

    with ExitStack() as stack:
        scenes = []
        for i in range(readers + 1):
            scene = TcScene.create(f"lighting-{i}")
            stack.callback(scene.destroy)
            scenes.append(scene_render_state(scene))
        before = memory()
        start = perf_counter()
        with ThreadPoolExecutor(readers) as pool:
            jobs = [pool.submit(load) for _ in range(readers)]
            for state, job in zip(scenes[:-1], jobs, strict=True):
                state.set_baked_lighting(job.result())
        report("cold", start, before)
        before = memory()
        start = perf_counter()
        scenes[-1].set_baked_lighting(BakedLighting.load(path))
        report("repeat", start, before)
        versions = {(b.index, b.generation, b.version) for b in (state.baked_lighting for state in scenes)}
        if len(versions) != 1 or not all(state.has_lightmaps for state in scenes):
            raise RuntimeError("Expected one shared lighting resource with an atlas")
        print("PROBE readers", readers, "shared", versions.pop())


SNOW = {
    "45aa9b10-29e6-5567-a13c-2e2d28671723": "FrostTrackedPlateau",
    "ca9bfd14-602f-5e79-92ad-dd21cc53c7d0": "FrostTrackedTrail",
}


def select_snow(resources):
    from termin.materials import TcMaterial

    for item in resources:
        if not isinstance(item, TcMaterial) or item.uuid not in SNOW:
            resources.discard(item)
    if len(resources) != 2:
        raise RuntimeError("Expected two selected snow records")
    return resources


def collect_mission(game, args):
    from collections import Counter
    from termin.engine import SceneMode, collect_scene_resources, preload_resources
    from termin.materials import TcMaterial

    scene = load_mission(game, args.scene)
    if scene is None or scene.get_mode() != SceneMode.INACTIVE:
        raise RuntimeError("ColdRelay must still be inactive")
    if not scene.count_components_of_type("SnowFootprints") or scene.count_components_of_type("UnknownComponent"):
        raise RuntimeError("Missing game component types")
    calls = Counter()
    def profile(frame, event, arg):
        if event == "call" and frame.f_code.co_name in {"prepare_load", "prepare_geometry", "_load", "start"}:
            calls[frame.f_code.co_qualname] += 1

    print("PROBE begin collection", flush=True)
    sys.setprofile(profile)
    try:
        start = perf_counter()
        resources = collect_scene_resources(scene)
        ms = (perf_counter() - start) * 1000
    finally:
        sys.setprofile(None)
        print("PROBE end collection", flush=True)
    found = {item.uuid: item for item in resources if isinstance(item, TcMaterial) and item.uuid in SNOW}
    print("PROBE resources", Counter(type(item).__name__ for item in resources), "ms", round(ms, 3))
    print("PROBE snow", {SNOW[key]: value.is_loaded for key, value in found.items()}, "callbacks", calls)
    if calls or scene.get_mode() != SceneMode.INACTIVE or found.keys() != SNOW.keys() or any(
        value.is_loaded for value in found.values()
    ):
        raise RuntimeError("Expected both cold snow records and no provider or start calls")
    if not (args.preload_snow or args.preload_all):
        return
    if args.preload_snow:
        select_snow(resources)
    woke = Event()
    events = []

    def signal(status):
        events.append(status)
        woke.set()

    start = perf_counter()
    op = preload_resources(resources)
    submitted = perf_counter()
    op.on_complete(signal)
    if not woke.wait(60):
        raise TimeoutError("Preload never woke the idle consumer")
    elapsed = (perf_counter() - start) * 1000
    print("PROBE preload", len(resources), op.status, "submit_ms", round((submitted - start) * 1000, 3),
          "total_ms", round(elapsed, 2), "error", op.error, flush=True)
    if events != [LoadStatus.LOADED] or op.status != LoadStatus.LOADED:
        raise RuntimeError(f"Unexpected preload completion {events}: {op.error}")
    if scene.get_mode() != SceneMode.INACTIVE or not all(item.is_loaded for item in found.values()):
        raise RuntimeError("Expected resident snow materials on the inactive mission")
    print("PROBE resident", {SNOW[key]: value.version for key, value in found.items()})
    # SnowFootprints::apply makes this copy on first contact. Measure that
    # particular operation before any second request can warm the records.
    sys.setprofile(profile)
    try:
        start = perf_counter()
        copies = [value.copy() for value in found.values()]
        copy_ms = (perf_counter() - start) * 1000
    finally:
        sys.setprofile(None)
    print("PROBE snow_copy_ms", round(copy_ms, 3), "callbacks", calls)
    if calls or not all(item.is_loaded for item in copies):
        raise RuntimeError("First snow copies must use the resident publications")
    repeat = preload_resources(resources)
    if repeat.status != LoadStatus.LOADED:
        raise RuntimeError(f"Resident repeat returned {repeat.status}: {repeat.error}")


def run(game, args):
    inspect_scene = args.collect or args.preload_snow or args.preload_all
    catalog = initialize(game, args.worker, modules=inspect_scene)
    if inspect_scene:
        return collect_mission(game, args)
    menu = read(catalog, "MaterialAsset", MENU_MATERIAL)
    print("PROBE gil", sys._is_gil_enabled(), "menu_version", menu.version)
    if args.share:
        measure_sharing(args)
    elif args.replace:
        replace_after_load(game, catalog, args)
    elif args.block:
        collide(game, catalog, args)
    else:
        measure(game, catalog, args)
    print("PROBE retained_menu", menu.version, len(menu.phases))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("project", type=Path, help="Disposable ChronoSquad project directory")
    parser.add_argument("--scene", default="Scenes/ColdRelay.scene",
                        help="Project-relative ColdRelay mission path with the original asset UUIDs")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--collect", action="store_true", help="Collect direct references without loading resources")
    mode.add_argument("--preload-snow", action="store_true", help="Preload only the two snow materials and dependencies")
    mode.add_argument("--preload-all", action="store_true", help="Preload all direct roots and their dependencies")
    mode.add_argument("--worker", action="store_true", help="Run materialization on one isolated worker")
    mode.add_argument("--replace", action="store_true", help="Change geometry after installing lighting")
    mode.add_argument("--save", type=Path, help="Write cold mesh and material requests to JSON")
    mode.add_argument("--preload", type=Path, help="Replay saved requests on one worker before loading")
    mode.add_argument("--share", type=int, choices=[1, 4], help="Linux only, load one file into multiple scenes")
    mode.add_argument("--block", choices=["mesh", "material"])
    options = parser.parse_args()
    options.project = options.project.resolve()
    if not (options.project / options.scene).is_file() or not (options.project / (options.scene + ".lighting")).is_file():
        parser.error(f"{options.scene} and its .lighting file are required")
    # Match the source Player entry point even on a copy made from tracked files.
    sync_stdlib(options.project)
    print("PROBE scene", options.scene)
    runtime = PlayerRuntime(options.project, "Scenes/MainMenu.scene")
    try:
        run(runtime, options)
    finally:
        runtime.shutdown()
