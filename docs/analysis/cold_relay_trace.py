"""GDB Python commands for cold_relay_callbacks.py, Linux x86-64 System V."""

import json
import os
import re
from collections import Counter, defaultdict

import gdb

# Record entry counts, not durations. Set probes only after module loading.
FUNCTIONS = """
tc_component_registry_create tc_component_new_python tc_component_free_python
tc_runtime_type_registry_link_instance tc_runtime_type_registry_unlink_instance
tc_runtime_type_registry_foreach_instance tc_runtime_type_registry_commit_descriptor
tc_runtime_type_registry_commit_owner_unload tc_runtime_type_registry_set_binding
tc_inspect_set_checked tc_inspect_deserialize tc_inspect_deserialize_checked
tc_scene_pool_get_all_info tc_scene_set_mode tc_scene_update tc_scene_pool_alloc
tc_scene_ext_attach tc_scene_ext_detach_all tc_scene_ext_deserialize_scene
tc_scene_ext_on_component_registered tc_scene_ext_on_component_unregistering
tc_event_bus_subscribe tc_event_bus_unsubscribe tc_event_bus_publish
tc_world_context_acquire_from_scene tc_world_context_acquire_from_component
tc_world_context_primary_scene tc_world_context_transition_to tc_world_context_controller
tc_profiler_enabled tc_profiler_begin_section tc_profiler_begin_frame_with_info
tc_resource_request_load tc_resource_load_request tc_resource_load_enqueue
tc_resource_load_defer tc_resource_store_publish
tc_log_set_callback tc_log_set_level tc_log_capture_set_wakeup tc_log
tc_material_read_loaded tc_texture_read_loaded tc_mesh_read_loaded tc_shader_read
tc_scene_new tc_scene_free tc_scene_ext_register
tc_resource_store_publish_batch tc_resource_load_enqueue tc_resource_load_wait
tc_texture_read tc_material_read tc_mesh_read tc_shader_declare
tc_material_set_uniform_in_place tc_texture_publish tc_material_edit_commit
tc_render_lifecycle_notify_component_registered tc_render_lifecycle_notify_component_unregistering
tc_component_capability_register_with_destructor tc_component_capability_register
tc_render_lifecycle_notify_scene_attach tc_render_lifecycle_notify_scene_detach
""".split()

PREFIXES = (
    "tc_animation_", "tc_skeleton_", "tc_navmesh_", "py_vtable_",
    "termin::CxxComponent::_cb_", "termin::CxxComponent::CxxComponent",
    "termin::gui_native::TcUiDocumentAsset::", "termin::UIComponent::instantiate_document",
    "termin::MeshRenderer::bind_mesh_component", "termin::MeshRenderer::on_added",
    "termin::MeshComponent::on_added", "termin::CameraComponent::on_",
    "termin::ColliderComponent::on_", "termin::SkeletonController::on_",
    "chrono::TimelineController::on_added", "chrono::ActionServerComponent::on_",
    "chrono::ClickController::on_destroy", "chrono::LedgeComponent::on_destroy",
    "chrono::ChronosphereController::~", "chrono::ChronosphereController::on_scene_",
    "collision_world_ext_", "render_state_", "render_mount_",
    "tgfx::VulkanRenderDevice::", "tgfx::VulkanSwapchain::",
)
state = "off"
counts = defaultdict(Counter)
details = defaultdict(lambda: defaultdict(Counter))
sites = defaultdict(lambda: defaultdict(Counter))
probes = []
type_offset = 0
link_offset = 0


def arg(frame, n):
    return int(frame.read_register(("rdi", "rsi", "rdx")[n]))


def string(address):
    return gdb.Value(address).cast(gdb.lookup_type("char").pointer()).string(errors="replace") if address else "-"


class Entry(gdb.Breakpoint):
    def __init__(self, address, name):
        super().__init__("*" + address, internal=True)
        self.name = name

    def stop(self):
        if state in ("off", "done"):
            return False
        frame = gdb.newest_frame()
        name = self.name
        counts[state][name] += 1
        detail = None
        if name in ("tc_component_registry_create", "tc_runtime_type_registry_link_instance"):
            detail = string(arg(frame, 0))
        elif name == "tc_runtime_type_registry_unlink_instance":
            link = arg(frame, 0)
            data = gdb.selected_inferior().read_memory(link + link_offset, 8) if link else b""
            detail = string(int.from_bytes(data, "little"))
        elif name == "tc_inspect_set_checked":
            detail = string(arg(frame, 1)) + "." + string(arg(frame, 2))
        elif name in ("tc_component_new_python", "termin::CxxComponent::CxxComponent",
                      "tc_event_bus_subscribe", "tc_inspect_deserialize",
                      "tc_inspect_deserialize_checked"):
            detail = string(arg(frame, 1))
        elif name.startswith(("termin::CxxComponent::_cb_", "py_vtable_")):
            data = gdb.selected_inferior().read_memory(arg(frame, 0) + type_offset, 8)
            detail = string(int.from_bytes(data, "little"))
        elif name == "tc_event_bus_publish":
            data = gdb.selected_inferior().read_memory(arg(frame, 1), 8)
            detail = string(int.from_bytes(data, "little"))
        elif name in ("tc_material_read_loaded", "tc_material_read", "tc_texture_read_loaded",
                      "tc_texture_read", "tc_mesh_read_loaded", "tc_mesh_read", "tc_shader_read",
                      "tc_material_set_uniform_in_place"):
            # tc_handle is two uint32_t fields passed in one integer register.
            handle = arg(frame, 0)
            detail = f"{handle & 0xffffffff}:{handle >> 32}"
        elif name == "tc_scene_ext_attach":
            detail = str(arg(frame, 1))
        if detail is not None:
            details[state][name][detail] += 1
        if name.startswith(("tc_world_context_", "tc_profiler_", "tc_event_bus_sub",
                            "tc_animation_", "tc_navmesh_", "tc_skeleton_")) or name in (
                                "tc_scene_pool_get_all_info", "tc_runtime_type_registry_foreach_instance"):
            caller = frame.older()
            sites[state][name][(caller.name() if caller else None) or "?"] += 1
        return False


def install():
    # Resolve exact entry PCs, including the local extension/vtable functions.
    seen = set()
    for prefix in ("tc_", "py_vtable_", "termin::", "chrono::", "render_mount_",
                   "render_state_", "collision_world_ext_", "tgfx::Vulkan"):
        for line in gdb.execute("info functions ^" + prefix, to_string=True).splitlines():
            match = re.match(r"(0x[0-9a-f]+)\s+([^(@]+)", line)
            if not match or "@plt" in line or " [clone " in line:
                continue
            address, name = match.groups()
            if address in seen or not (name in FUNCTIONS or name.startswith(PREFIXES)):
                continue
            seen.add(address)
            probes.append(Entry(address, name))
    print("PROBES", len(probes), flush=True)


class Stage(gdb.Breakpoint):
    def stop(self):
        global state, type_offset, link_offset
        frame = gdb.newest_frame()
        state = string(arg(frame, 0))
        if state == "first":
            type_offset = arg(frame, 1)
            link_offset = arg(frame, 2)
            install()
        if state != "off":
            print("STAGE", state, flush=True)
        if state == "done":
            names = sorted({probe.name for probe in probes})
            with open(os.environ["NATIVE_TRACE"], "w", encoding="utf-8") as out:
                json.dump(dict(probes=names, missing=sorted(set(FUNCTIONS) - set(names)),
                               counts=counts, details=details, callers=sites), out, indent=2, sort_keys=True)
            for probe in probes:
                probe.enabled = False
        return False


gdb.execute("set pagination off")
gdb.execute("set print thread-events off")
gdb.execute("set breakpoint pending on")
gdb.execute("set breakpoint always-inserted on")
gdb.execute("set debuginfod enabled off")
Stage("trace_stage", internal=True)
gdb.execute("run")
if state != "done" or int(gdb.parse_and_eval("$_exitcode")) != 0:
    raise gdb.GdbError("The Player probe did not complete")
missing = set(FUNCTIONS) - {probe.name for probe in probes}
if missing:
    raise gdb.GdbError("Missing entry points: " + ", ".join(sorted(missing)))
linked = details["load"]["tc_runtime_type_registry_link_instance"]
unlinked = details["discard"]["tc_runtime_type_registry_unlink_instance"].copy()
unlinked.pop("-", None)  # Already detached links have no type_name.
if not linked or linked != unlinked or linked != details["load"]["tc_component_registry_create"]:
    raise gdb.GdbError("Component type counts differ across construction, link and unlink")
for constructor, prefix in (("termin::CxxComponent::CxxComponent", "termin::CxxComponent::_cb_"),
                            ("tc_component_new_python", "py_vtable_")):
    created = details["load"][constructor]
    for callback in ("on_added_to_entity", "on_added", "on_removed", "on_removed_from_entity", "on_destroy"):
        stage = "load" if callback.startswith("on_added") else "discard"
        if not created or created != details[stage][prefix + callback]:
            raise gdb.GdbError("Component type counts differ for " + prefix + callback)
for stage, frames in (("first", 1), ("menu", 4), ("resume", 1)):
    if counts[stage]["tc_scene_update"] != frames or counts[stage]["tgfx::VulkanSwapchain::present"] != frames:
        raise gdb.GdbError("Incomplete frame trace: " + stage)
