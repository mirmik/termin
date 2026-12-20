#include "tc_shader_storage_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tcbase/tc_log.h>
#include <tcbase/tc_string.h>
#include <tgfx/resources/tc_shader_program_registry.h>

static _Atomic(tc_resource_store*) store;
static uint64_t loader_token;
static tc_pool_generation_epoch epoch;
static registry_mutex bootstrap = REGISTRY_MUTEX_INITIALIZER;

// Only declare_program may install the name-only first version. Later
// explicit payloads are authored, including programs with zero phases.
enum { PROGRAM_DECLARATION_VERSION = 1 };

typedef struct phase_input {
    tc_shader* edit;
    const tc_shader* previous;
    const tc_resource_snapshot* retained;
} phase_input;

struct tc_shader_program_edit {
    tc_shader_program* data;
    uint32_t expected;
    phase_input* inputs;
};

static bool copy_required_string(char* destination, size_t capacity, const char* source, const char* field_name) {
    if (!source || source[0] == '\0') {
        tc_log_error("tc_shader_program_set_payload: %s is required", field_name);
        return false;
    }
    const size_t length = strlen(source);
    if (length >= capacity) {
        tc_log_error("tc_shader_program_set_payload: %s '%s' exceeds %zu bytes", field_name, source, capacity - 1);
        return false;
    }
    memcpy(destination, source, length + 1);
    return true;
}

static void release_phases(tc_shader_program_phase* phases, uint32_t count) {
    if (!phases)
        return;
    for (uint32_t i = 0; i < count; ++i) {
        tc_shader_read_release(phases[i].shader_version);
        tc_shader_release_handle(phases[i].shader);
    }
    free(phases);
}

static void dispose_program(void* payload) {
    tc_shader_program* program = payload;
    release_phases(program->phases, program->phase_count);
    free(program->properties);
    free(program);
}

void tc_shader_program_init(void) {
    registry_lock(&bootstrap);
    // An unregister callback must not initialize a new pool before close
    // has advanced the generation epoch of the detached one.
    if (!store && loader_token) {
        registry_unlock(&bootstrap);
        tc_log_error("tc_shader_program_init: loader teardown in progress");
        return;
    }
    if (!store) {
        tc_resource_store* created = tc_resource_store_create(&epoch, dispose_program);
        if (created)
            tc_resource_store_set_placeholder_version(created, PROGRAM_DECLARATION_VERSION);
        store = created;
    }
    registry_unlock(&bootstrap);
}
void tc_shader_program_shutdown(void) {
    tc_resource_store* closing = atomic_exchange(&store, NULL);
    if (!closing)
        return;
    if (loader_token)
        tc_resource_load_unregister(loader_token);
    loader_token = 0;
    tc_resource_store_close(closing);
}

uint64_t tc_shader_program_register_loader(tc_resource_load_provider provider) {
    if (!provider.commit) {
        tc_log_error("tc_shader_program_register_loader: typed commit is required");
        return 0;
    }
    tc_shader_program_init();
    const uint64_t token = tc_resource_load_register(store, provider);
    if (token)
        loader_token = token;
    return token;
}

tc_resource_load_result tc_shader_program_request_load(tc_shader_program_handle h, tc_resource_load_mode mode,
                                                       const tc_resource_load_context* parent,
                                                       tc_resource_load_ticket** pending) {
    return tc_resource_load_request(store, h, mode, parent, pending);
}

tc_resource_load_result tc_shader_program_enqueue_load(tc_shader_program_handle h, tc_resource_load_ticket** pending) {
    return tc_resource_load_enqueue(store, h, pending);
}
tc_shader_program_handle tc_shader_program_find(const char* uuid) {
    return store ? tc_resource_store_find(store, uuid) : TC_HANDLE_INVALID;
}
bool tc_shader_program_acquire(tc_shader_program_handle h) {
    return store && tc_resource_store_acquire(store, h);
}
bool tc_shader_program_release(tc_shader_program_handle h) {
    return store && tc_resource_store_release(store, h);
}
bool tc_shader_program_unpublish(tc_shader_program_handle h) {
    return store && tc_resource_store_unpublish(store, h);
}
bool tc_shader_program_is_valid(tc_shader_program_handle h) {
    return store && tc_resource_store_info(store, h, NULL);
}
bool tc_shader_program_contains(const char* uuid) {
    return !tc_handle_is_invalid(tc_shader_program_find(uuid));
}
size_t tc_shader_program_count(void) {
    return store ? tc_resource_store_count(store) : 0;
}
uint32_t tc_shader_program_version(tc_shader_program_handle h) {
    tc_resource_record_info info;
    return store && tc_resource_store_info(store, h, &info) ? (uint32_t)info.version : 0;
}
const char* tc_shader_program_uuid(tc_shader_program_handle h) {
    tc_resource_record_info info;
    return store && tc_resource_store_info(store, h, &info) ? tc_intern_string(info.uuid) : "";
}
const char* tc_shader_program_name(tc_shader_program_handle h) {
    tc_resource_record_info info;
    return store && tc_resource_store_info(store, h, &info) && info.name ? info.name : "";
}
const tc_shader_program* tc_shader_program_read(tc_shader_program_handle h) {
    const tc_resource_snapshot* held = NULL;
    if (!store || !tc_resource_store_read_info(store, h, NULL, &held)) {
        if (!tc_handle_is_invalid(h))
            tc_log_error("stale resource handle dereference: type=tc_shader_program index=%u generation=%u",
                         h.index,
                         h.generation);
        return NULL;
    }
    return tc_resource_snapshot_data(held);
}
const tc_shader_program* tc_shader_program_read_retain(const tc_shader_program* data) {
    return data && tc_resource_snapshot_retain(data->_snapshot) ? data : NULL;
}
void tc_shader_program_read_release(const tc_shader_program* data) {
    if (data)
        tc_resource_snapshot_release(data->_snapshot);
}
static tc_shader_program_edit* begin_edit(tc_shader_program_handle h, uint32_t expected,
                                          const tc_shader_program_payload_desc* desc);

static tc_handle declare_program(const char* uuid, const char* name, bool exclusive) {
    if (!name || !*name) {
        tc_log_error("tc_shader_program: declaration name required");
        return TC_HANDLE_INVALID;
    }
    tc_shader_program_init();
    if (!store)
        return TC_HANDLE_INVALID;
    tc_handle h = tc_resource_store_declare_named(store, uuid, NULL, exclusive);
    if (tc_handle_is_invalid(h) || tc_shader_program_version(h))
        return h;
    const tc_shader_program_payload_desc empty = {.name = name};
    tc_shader_program_edit* initial = begin_edit(h, 0, &empty);
    if (!tc_shader_program_edit_commit(initial)) {
        tc_shader_program_edit_discard(initial);
        if (!tc_shader_program_version(h)) {
            tc_shader_program_release(h);
            return TC_HANDLE_INVALID;
        }
    }
    return h;
}
tc_shader_program_handle tc_shader_program_create(const char* uuid, const char* name) {
    return declare_program(uuid, name, true);
}
tc_shader_program_handle tc_shader_program_declare(const char* uuid, const char* name) {
    return declare_program(uuid, name, false);
}
tc_shader_program_handle tc_shader_program_get_or_create(const char* uuid, const char* name) {
    return tc_shader_program_declare(uuid, name);
}

tc_shader_program_info* tc_shader_program_get_all_info(size_t* count) {
    if (!count)
        return NULL;
    *count = 0;
    if (!store)
        return NULL;
    size_t n = 0;
    tc_handle* handles = tc_resource_store_handles(store, &n);
    tc_shader_program_info* infos = n ? calloc(n, sizeof(*infos)) : NULL;
    if (n && !infos)
        tc_log_error("tc_shader_program_get_all_info: allocation failed");
    for (size_t i = 0; infos && i < n; ++i) {
        tc_resource_record_info record;
        const tc_resource_snapshot* held;
        if (!tc_resource_store_read_info(store, handles[i], &record, &held) || !held)
            continue;
        const tc_shader_program* program = tc_resource_snapshot_data(held);
        tc_shader_program_info* info = &infos[(*count)++];
        info->handle = record.handle;
        memcpy(info->uuid, record.uuid, sizeof(info->uuid));
        info->name = record.name;
        info->source_path = program->source_path ? tc_intern_string(program->source_path) : NULL;
        info->language = program->language ? tc_intern_string(program->language) : NULL;
        info->ref_count = record.owners;
        info->version = program->header.version;
        info->property_count = program->property_count;
        info->phase_count = program->phase_count;
        info->is_loaded = program->header.is_loaded;
        tc_resource_snapshot_release(held);
    }
    tc_resource_store_free_handles(handles);
    return infos;
}

static uint64_t fnv1a_append(uint64_t hash, const char* text) {
    if (!text)
        return hash;
    while (*text) {
        hash ^= (uint8_t)*text++;
        hash *= UINT64_C(0x100000001b3);
    }
    return hash;
}

void tc_shader_program_make_phase_uuid(char* out_uuid,
                                       size_t out_size,
                                       const char* program_uuid,
                                       const char* phase_mark) {
    if (!out_uuid || out_size == 0)
        return;
    uint64_t hash = UINT64_C(0xcbf29ce484222325);
    hash = fnv1a_append(hash, program_uuid);
    hash = fnv1a_append(hash, "::phase::");
    hash = fnv1a_append(hash, phase_mark);
    snprintf(out_uuid, out_size, "shader-phase-%016llx", (unsigned long long)hash);
}

static bool build_properties(const tc_shader_program_payload_desc* desc, tc_shader_program_property** out_properties) {
    *out_properties = NULL;
    if (desc->property_count == 0)
        return true;
    if (!desc->properties) {
        tc_log_error("tc_shader_program_set_payload: properties pointer is NULL");
        return false;
    }
    tc_shader_program_property* properties =
        (tc_shader_program_property*)calloc(desc->property_count, sizeof(*properties));
    if (!properties) {
        tc_log_error("tc_shader_program_set_payload: property allocation failed");
        return false;
    }
    for (uint32_t i = 0; i < desc->property_count; ++i) {
        const tc_shader_program_property_desc* input = &desc->properties[i];
        tc_shader_program_property* output = &properties[i];
        if (!copy_required_string(output->name, sizeof(output->name), input->name, "property name") ||
            !copy_required_string(
                output->property_type, sizeof(output->property_type), input->property_type, "property type")) {
            free(properties);
            return false;
        }
        for (uint32_t j = 0; j < i; ++j) {
            if (strcmp(properties[j].name, output->name) == 0) {
                tc_log_error("tc_shader_program_set_payload: duplicate property '%s'", output->name);
                free(properties);
                return false;
            }
        }
        if (input->label && input->label[0] != '\0') {
            if (strlen(input->label) >= sizeof(output->label)) {
                tc_log_error("tc_shader_program_set_payload: property label is too long");
                free(properties);
                return false;
            }
            memcpy(output->label, input->label, strlen(input->label) + 1);
        }
        if (input->default_value) {
            output->default_value = *input->default_value;
            output->has_default = 1;
        } else if (input->default_text) {
            if (strlen(input->default_text) >= sizeof(output->default_text)) {
                tc_log_error("tc_shader_program_set_payload: property default text is too long");
                free(properties);
                return false;
            }
            memcpy(output->default_text, input->default_text, strlen(input->default_text) + 1);
            output->has_default = 1;
        }
        output->range_min = input->range_min;
        output->range_max = input->range_max;
        output->has_range_min = input->has_range_min;
        output->has_range_max = input->has_range_max;
        const bool is_texture =
            strcmp(output->property_type, "Texture") == 0 || strcmp(output->property_type, "Texture2D") == 0;
        if (!is_texture && input->has_expected_encoding) {
            tc_log_error("tc_shader_program_set_payload: non-texture property '%s' has expected encoding",
                         output->name);
            free(properties);
            return false;
        }
        if (input->has_expected_encoding && input->expected_encoding != TC_TEXTURE_ENCODING_LINEAR &&
            input->expected_encoding != TC_TEXTURE_ENCODING_SRGB) {
            tc_log_error("tc_shader_program_set_payload: property '%s' has invalid expected encoding", output->name);
            free(properties);
            return false;
        }
        output->has_expected_encoding = input->has_expected_encoding;
        output->expected_encoding = input->expected_encoding;
        if (is_texture && output->has_default) {
            if (output->default_text[0] == '\0' ||
                (strcmp(output->default_text, "white") != 0 && strcmp(output->default_text, "normal") != 0)) {
                tc_log_error("tc_shader_program_set_payload: texture property '%s' "
                             "default must be 'white' or 'normal'",
                             output->name);
                free(properties);
                return false;
            }
            if (strcmp(output->default_text, "normal") == 0 && output->has_expected_encoding &&
                output->expected_encoding != TC_TEXTURE_ENCODING_LINEAR) {
                tc_log_error("tc_shader_program_set_payload: texture property '%s' "
                             "normal default requires Linear encoding",
                             output->name);
                free(properties);
                return false;
            }
        }
    }
    *out_properties = properties;
    return true;
}

static bool build_phases(const tc_shader_program* program,
                         const tc_shader_program_payload_desc* desc,
                         tc_shader_program_phase** out_phases) {
    *out_phases = NULL;
    if (desc->phase_count == 0)
        return true;
    if (!desc->phases) {
        tc_log_error("tc_shader_program_set_payload: phases pointer is NULL");
        return false;
    }
    tc_shader_program_phase* phases = (tc_shader_program_phase*)calloc(desc->phase_count, sizeof(*phases));
    if (!phases) {
        tc_log_error("tc_shader_program_set_payload: phase allocation failed");
        return false;
    }
    for (uint32_t i = 0; i < desc->phase_count; ++i) {
        const tc_shader_program_phase_desc* input = &desc->phases[i];
        tc_shader_program_phase* output = &phases[i];
        if (!copy_required_string(output->phase_mark, sizeof(output->phase_mark), input->phase_mark, "phase mark")) {
            release_phases(phases, i);
            return false;
        }
        if (input->alternatives.count >= TC_MATERIAL_MAX_MARKS ||
            !tc_phase_options_add(&output->options, input->phase_mark, input->priority, input->state)) {
            tc_log_error("tc_shader_program_set_payload: invalid options for phase '%s'", input->phase_mark);
            release_phases(phases, i);
            return false;
        }
        for (size_t j = 0; j < input->alternatives.count; ++j) {
            const tc_phase_option* option = &input->alternatives.entries[j];
            if (!memchr(option->mark, 0, sizeof(option->mark)) ||
                !tc_phase_options_add(&output->options, option->mark, option->priority, option->state)) {
                tc_log_error("tc_shader_program_set_payload: invalid alternative for phase '%s'", input->phase_mark);
                release_phases(phases, i);
                return false;
            }
        }
        for (uint32_t j = 0; j < i; ++j) {
            if (strcmp(phases[j].phase_mark, output->phase_mark) == 0) {
                tc_log_error("tc_shader_program_set_payload: duplicate phase '%s'", output->phase_mark);
                release_phases(phases, i);
                return false;
            }
        }
        char shader_uuid[TC_UUID_SIZE];
        tc_shader_program_make_phase_uuid(shader_uuid, sizeof(shader_uuid), program->header.uuid, output->phase_mark);
        output->shader = tc_shader_declare(shader_uuid);
        if (tc_handle_is_invalid(output->shader)) {
            tc_log_error("tc_shader_program_set_payload: failed to declare shader for phase '%s'", output->phase_mark);
            release_phases(phases, i);
            return false;
        }
        output->shader_version = tc_shader_read(output->shader);
        output->priority = input->priority;
        output->state = input->state;
    }
    *out_phases = phases;
    return true;
}

// Allocate the strings with the version. An old read can outlive both
// bootstrap and the process string table.
static const char* append_string(char** cursor, const char* source) {
    if (!source || !*source)
        return NULL;
    char* value = *cursor;
    size_t bytes = strlen(source) + 1;
    memcpy(value, source, bytes);
    *cursor += bytes;
    return value;
}
tc_shader_program_edit* tc_shader_program_edit_begin(tc_shader_program_handle h,
                                                     uint32_t expected,
                                                     const tc_shader_program_payload_desc* desc) {
    if (!expected) {
        tc_log_error("tc_shader_program_edit_begin: program declaration not initialized");
        return NULL;
    }
    return begin_edit(h, expected, desc);
}

static tc_shader_program_edit* begin_edit(tc_shader_program_handle h, uint32_t expected,
                                          const tc_shader_program_payload_desc* desc) {
    tc_resource_record_info info;
    if (!store || !desc || !desc->name || !*desc->name || expected == UINT32_MAX ||
        !tc_resource_store_info(store, h, &info) || !info.published || info.version != expected) {
        tc_log_error("tc_shader_program_edit_begin: invalid or stale declaration");
        return NULL;
    }
    size_t bytes = sizeof(tc_shader_program) + strlen(desc->name) + 1 +
                   (desc->source_path ? strlen(desc->source_path) + 1 : 0) +
                   (desc->language ? strlen(desc->language) + 1 : 0);
    tc_shader_program_edit* edit = calloc(1, sizeof(*edit));
    tc_shader_program* d = calloc(1, bytes);
    if (!edit || !d || (desc->phase_count && !(edit->inputs = calloc(desc->phase_count, sizeof(*edit->inputs))))) {
        free(d);
        free(edit);
        tc_log_error("tc_shader_program_edit_begin: allocation failed");
        return NULL;
    }
    edit->data = d;
    edit->expected = expected;
    d->self_handle = h;
    memcpy(d->header.uuid, info.uuid, sizeof(d->header.uuid));
    d->header.pool_index = h.index;
    d->header.version = expected + 1;
    d->header.is_loaded = d->header.version > PROGRAM_DECLARATION_VERSION;
    char* cursor = (char*)(d + 1);
    d->header.name = append_string(&cursor, desc->name);
    d->source_path = append_string(&cursor, desc->source_path);
    d->language = append_string(&cursor, desc->language);
    d->features = desc->features;
    if (!build_properties(desc, &d->properties) || !build_phases(d, desc, &d->phases)) {
        tc_shader_program_edit_discard(edit);
        return NULL;
    }
    d->property_count = desc->property_count;
    d->phase_count = desc->phase_count;
    for (uint32_t i = 0; i < d->phase_count; ++i) {
        edit->inputs[i].previous = d->phases[i].shader_version;
        if (!d->phases[i].shader_version && !tc_shader_program_edit_phase(edit, i)) {
            tc_shader_program_edit_discard(edit);
            return NULL;
        }
    }
    return edit;
}

// Phase authoring is a replacement, not a patch. Never inherit reflection
// or an ABI from a previous import. Untouched phases retain their exact read.
tc_shader* tc_shader_program_edit_phase(tc_shader_program_edit* edit, uint32_t index) {
    if (!edit || index >= edit->data->phase_count)
        return NULL;
    phase_input* in = &edit->inputs[index];
    if (!in->edit)
        in->edit = tc_shader_edit_empty(edit->data->phases[index].shader, in->previous ? in->previous->version : 0);
    return in->edit;
}

bool tc_shader_program_edit_take_phase(tc_shader_program_edit* edit, uint32_t index, tc_shader* replacement) {
    if (!edit || index >= edit->data->phase_count)
        return false;
    phase_input* in = &edit->inputs[index];
    if (in->edit == replacement ||
        !tc_shader_targets(replacement, edit->data->phases[index].shader, in->previous ? in->previous->version : 0)) {
        tc_log_error("tc_shader_program: stale or mismatched phase shader");
        return false;
    }
    tc_shader_edit_discard(in->edit);
    in->edit = replacement;
    return true;
}

void tc_shader_program_edit_discard(tc_shader_program_edit* edit) {
    if (!edit)
        return;
    if (edit->inputs) {
        for (uint32_t i = 0; i < edit->data->phase_count; ++i)
            tc_shader_edit_discard(edit->inputs[i].edit);
    }
    dispose_program(edit->data);
    free(edit->inputs);
    free(edit);
}

bool tc_shader_program_edit_commit(tc_shader_program_edit* edit) {
    if (!edit || !store)
        return false;
    tc_shader_program* d = edit->data;
    const size_t n = d->phase_count;
    tc_resource_publication* items = calloc(n + 1, sizeof(*items));
    if (!items) {
        tc_log_error("tc_shader_program_edit_commit: allocation failed");
        return false;
    }
    items[0] = (tc_resource_publication){store, d->self_handle, edit->expected, d, d->header.name, &d->_snapshot, NULL};
    size_t prepared = 0;
    for (; prepared < n; ++prepared) {
        phase_input* in = &edit->inputs[prepared];
        if (!in->edit) {
            items[prepared + 1] = tc_shader_validate_version(in->previous);
            continue;
        }
        if (!tc_shader_prepare_publication(in->edit, &items[prepared + 1], &in->retained))
            break;
        // The extra read requested from the store belongs to this phase.
        d->phases[prepared].shader_version = in->edit;
    }
    const bool success = prepared == n && tc_resource_store_publish_batch(items, n + 1);
    free(items);
    if (!success) {
        for (size_t i = 0; i < prepared; ++i) {
            phase_input* in = &edit->inputs[i];
            if (in->edit)
                tc_shader_restore_edit(in->edit);
            d->phases[i].shader_version = in->previous;
        }
        return false;
    }
    // A racing writer could already have retired d. Only the private input
    // list remains ours. Its replaced reads are released outside all locks.
    for (size_t i = 0; i < n; ++i)
        if (edit->inputs[i].edit)
            tc_shader_read_release(edit->inputs[i].previous);
    free(edit->inputs);
    free(edit);
    return true;
}
bool tc_shader_program_set_payload(tc_shader_program_handle h,
                                   uint32_t expected,
                                   const tc_shader_program_payload_desc* desc) {
    tc_shader_program_edit* edit = tc_shader_program_edit_begin(h, expected, desc);
    if (tc_shader_program_edit_commit(edit))
        return true;
    tc_shader_program_edit_discard(edit);
    return false;
}

const tc_shader_program_phase* tc_shader_program_find_phase(const tc_shader_program* program, const char* phase_mark) {
    if (!program || !phase_mark)
        return NULL;
    for (uint32_t i = 0; i < program->phase_count; ++i) {
        if (strcmp(program->phases[i].phase_mark, phase_mark) == 0)
            return &program->phases[i];
    }
    return NULL;
}
