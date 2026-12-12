// tc_component_csharp.cpp - C# component implementation
// Analogous to tc_component_python.cpp
#include <stdlib.h>
#include <string.h>
#include <tcbase/tc_log.h>
#include <termin_csharp/tc_component_csharp.h>

// Global C# callbacks (set once at initialization)
static tc_csharp_callbacks g_cs_callbacks = {0};
static tc_csharp_render_lifecycle_callbacks g_cs_render_callbacks = {0};

static void cs_render_attach(tc_component* c, const tc_render_attachment_context* context) {
    if (g_cs_render_callbacks.on_render_attach && c->body) {
        g_cs_render_callbacks.on_render_attach(c->body, context);
    }
}

static void cs_render_prepare(tc_component* c, const tc_render_prepare_context* context) {
    if (g_cs_render_callbacks.prepare_render && c->body) {
        g_cs_render_callbacks.prepare_render(c->body, context);
    }
}

static void cs_render_detach(tc_component* c, const tc_render_attachment_context* context) {
    if (g_cs_render_callbacks.on_render_detach && c->body) {
        g_cs_render_callbacks.on_render_detach(c->body, context);
    }
}

static const tc_render_lifecycle_vtable g_cs_render_vtable = {
    cs_render_attach,
    cs_render_prepare,
    cs_render_detach,
};

// ============================================================================
// C# vtable callbacks - dispatch to global C# callbacks
// ============================================================================

static void cs_vtable_start(tc_component* c) {
    if (g_cs_callbacks.start && c->body)
        g_cs_callbacks.start(c->body);
}

static void cs_vtable_update(tc_component* c, float dt) {
    if (g_cs_callbacks.update && c->body)
        g_cs_callbacks.update(c->body, dt);
}

static void cs_vtable_fixed_update(tc_component* c, float dt) {
    if (g_cs_callbacks.fixed_update && c->body)
        g_cs_callbacks.fixed_update(c->body, dt);
}

static void cs_vtable_late_update(tc_component* c, float dt) {
    if (g_cs_callbacks.late_update && c->body)
        g_cs_callbacks.late_update(c->body, dt);
}

static void cs_vtable_on_destroy(tc_component* c) {
    if (g_cs_callbacks.on_destroy && c->body)
        g_cs_callbacks.on_destroy(c->body);
}

static void cs_vtable_on_added_to_entity(tc_component* c) {
    if (g_cs_callbacks.on_added_to_entity && c->body)
        g_cs_callbacks.on_added_to_entity(c->body);
}

static void cs_vtable_on_removed_from_entity(tc_component* c) {
    if (g_cs_callbacks.on_removed_from_entity && c->body)
        g_cs_callbacks.on_removed_from_entity(c->body);
}

static void cs_vtable_on_added(tc_component* c) {
    if (g_cs_callbacks.on_added && c->body)
        g_cs_callbacks.on_added(c->body);
}

static void cs_vtable_on_removed(tc_component* c) {
    if (g_cs_callbacks.on_removed && c->body)
        g_cs_callbacks.on_removed(c->body);
}

static void cs_vtable_on_scene_inactive(tc_component* c) {
    if (g_cs_callbacks.on_scene_inactive && c->body)
        g_cs_callbacks.on_scene_inactive(c->body);
}

static void cs_vtable_on_scene_active(tc_component* c) {
    if (g_cs_callbacks.on_scene_active && c->body)
        g_cs_callbacks.on_scene_active(c->body);
}

// ============================================================================
// C# ref_vtable — prevent GC collection
// ============================================================================

// The scene takes temporary references while running lifecycle hooks. Keep
// the GC root and the native component until the final reference is gone.
struct CSharpComponentState {
    tc_component component;
    size_t refs;
};

static void cs_ref_retain(tc_component* c) {
    auto* state = reinterpret_cast<CSharpComponentState*>(c);
    if (++state->refs == 1 && g_cs_callbacks.ref_add && c->body)
        g_cs_callbacks.ref_add(c->body);
}

static void cs_ref_drop(tc_component* c) {
    if (g_cs_callbacks.ref_release && c->body)
        g_cs_callbacks.ref_release(c->body);
    tc_component_free_csharp(c);
}

static void cs_ref_release(tc_component* c) {
    auto* state = reinterpret_cast<CSharpComponentState*>(c);
    if (state->refs == 0) {
        tc_log(TC_LOG_ERROR, "[CSharpComponent] release without retain");
        return;
    }
    if (--state->refs == 0)
        cs_ref_drop(c);
}

static const tc_component_ref_vtable g_cs_ref_vtable = {
    cs_ref_retain,
    cs_ref_release,
    cs_ref_drop,
};

// ============================================================================
// C# component vtable (shared by all C# components)
// ============================================================================

static const tc_component_vtable g_csharp_vtable = {
    .start = cs_vtable_start,
    .update = cs_vtable_update,
    .fixed_update = cs_vtable_fixed_update,
    .late_update = cs_vtable_late_update,
    .on_destroy = cs_vtable_on_destroy,
    .on_added_to_entity = cs_vtable_on_added_to_entity,
    .on_removed_from_entity = cs_vtable_on_removed_from_entity,
    .on_added = cs_vtable_on_added,
    .on_removed = cs_vtable_on_removed,
    .on_scene_inactive = cs_vtable_on_scene_inactive,
    .on_scene_active = cs_vtable_on_scene_active,
    .on_editor_start = NULL,
    .setup_editor_defaults = NULL,
    .serialize = NULL,
    .deserialize = NULL,
};

// ============================================================================
// Public API
// ============================================================================

void tc_component_set_csharp_callbacks(const tc_csharp_callbacks* callbacks) {
    if (callbacks) {
        g_cs_callbacks = *callbacks;
    }
}

void tc_component_set_csharp_render_lifecycle_callbacks(const tc_csharp_render_lifecycle_callbacks* callbacks) {
    if (callbacks) {
        g_cs_render_callbacks = *callbacks;
    }
}

bool tc_component_install_csharp_render_lifecycle(tc_component* component) {
    return tc_render_lifecycle_capability_attach(component, &g_cs_render_vtable, component ? component->body : NULL);
}

tc_component* tc_component_new_csharp(void* cs_self, const char* type_name) {
    auto* state = (CSharpComponentState*)calloc(1, sizeof(CSharpComponentState));
    if (!state)
        return NULL;

    tc_component* c = &state->component;
    tc_component_init(c, &g_csharp_vtable);
    c->ref_vtable = &g_cs_ref_vtable;

    // Store C# GCHandle pointer as body
    c->body = cs_self;
    c->native_language = TC_LANGUAGE_CSHARP;
    c->kind = TC_CSHARP_COMPONENT;

    // Link to type registry
    if (type_name) {
        tc_component_set_declared_type_name(c, type_name);
    }

    return c;
}

void tc_component_free_csharp(tc_component* c) {
    if (c) {
        tc_component_clear_capabilities(c);
        tc_component_unlink_from_registry(c);
        free(reinterpret_cast<CSharpComponentState*>(c));
    }
}
