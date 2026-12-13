#pragma once

#include <tcbase/tc_pool.h>

// For registries that must report diagnostics after unlocking. The error
// string is static. A successfully released UINT32_MAX generation retires.
tc_handle tc_pool_try_alloc(tc_pool* pool, const char** error);
bool tc_pool_try_free_slot(tc_pool* pool, tc_handle h);
