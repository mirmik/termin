#pragma once

#include <tgfx/resources/tc_shader_program.h>
#include <tcbase/tc_resource_load.h>

#ifdef __cplusplus
extern "C" {
#endif

TGFX_API void tc_shader_program_init(void);
TGFX_API void tc_shader_program_shutdown(void);

// prepare builds a private candidate. commit must publish it against
// context->expected_version and consume it only on success. Unregister with
// tc_resource_load_unregister and join executors before registry teardown.
TGFX_API uint64_t tc_shader_program_register_loader(tc_resource_load_provider provider);
TGFX_API tc_resource_load_result tc_shader_program_request_load(tc_shader_program_handle h, tc_resource_load_mode mode,
                                                                const tc_resource_load_context* parent,
                                                                tc_resource_load_ticket** pending);
TGFX_API tc_resource_load_result tc_shader_program_enqueue_load(tc_shader_program_handle h, tc_resource_load_ticket** pending);

// create, declare and get_or_create return a strong owner. find is weak.
// Version 1 contains the declaration name only. An explicit payload, even
// one without phases, marks the program loaded starting at version 2.
TGFX_API tc_shader_program_handle tc_shader_program_create(const char* uuid, const char* name);
TGFX_API tc_shader_program_handle tc_shader_program_declare(const char* uuid, const char* name);
TGFX_API tc_shader_program_handle tc_shader_program_get_or_create(const char* uuid, const char* name);
TGFX_API tc_shader_program_handle tc_shader_program_find(const char* uuid);
TGFX_API bool tc_shader_program_acquire(tc_shader_program_handle handle);
TGFX_API bool tc_shader_program_release(tc_shader_program_handle handle);
TGFX_API bool tc_shader_program_unpublish(tc_shader_program_handle handle);
TGFX_API const tc_shader_program* tc_shader_program_read(tc_shader_program_handle handle);
TGFX_API const tc_shader_program* tc_shader_program_read_retain(const tc_shader_program* data);
TGFX_API void tc_shader_program_read_release(const tc_shader_program* data);
TGFX_API const char* tc_shader_program_uuid(tc_shader_program_handle handle);
TGFX_API const char* tc_shader_program_name(tc_shader_program_handle handle);
TGFX_API bool tc_shader_program_is_valid(tc_shader_program_handle handle);
TGFX_API bool tc_shader_program_contains(const char* uuid);
TGFX_API size_t tc_shader_program_count(void);

typedef struct tc_shader_program_info {
    tc_shader_program_handle handle;
    char uuid[TC_UUID_SIZE];
    const char* name;
    const char* source_path;
    const char* language;
    uint32_t ref_count;
    uint32_t version;
    uint32_t property_count;
    uint32_t phase_count;
    uint8_t is_loaded;
    uint8_t _pad[7];
} tc_shader_program_info;

TGFX_API tc_shader_program_info* tc_shader_program_get_all_info(size_t* count);

typedef struct tc_shader_program_edit tc_shader_program_edit;
TGFX_API tc_shader_program_edit*
tc_shader_program_edit_begin(tc_shader_program_handle h, uint32_t expected, const tc_shader_program_payload_desc* desc);
// Lazily prepare an empty replacement of this phase's shader. All edits publish atomically with the program.
TGFX_API tc_shader* tc_shader_program_edit_phase(tc_shader_program_edit* edit, uint32_t index);
// Transfer a prepared phase replacement on success only. Its expected
// shader version must match the one captured at program edit_begin.
TGFX_API bool tc_shader_program_edit_take_phase(tc_shader_program_edit* edit, uint32_t index, tc_shader* replacement);
TGFX_API bool tc_shader_program_edit_commit(tc_shader_program_edit* edit);
TGFX_API void tc_shader_program_edit_discard(tc_shader_program_edit* edit);
TGFX_API bool tc_shader_program_set_payload(tc_shader_program_handle h,
                                            uint32_t expected,
                                            const tc_shader_program_payload_desc* desc);
TGFX_API uint32_t tc_shader_program_version(tc_shader_program_handle h);
TGFX_API const tc_shader_program_phase* tc_shader_program_find_phase(const tc_shader_program* program,
                                                                     const char* phase_mark);
TGFX_API void
tc_shader_program_make_phase_uuid(char* out_uuid, size_t out_size, const char* program_uuid, const char* phase_mark);

#ifdef __cplusplus
}
#endif
