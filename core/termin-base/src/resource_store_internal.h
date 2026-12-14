#pragma once
#include <tcbase/tc_resource_store.h>

// A loader can synchronously tear down and rebootstrap its registry. Keep the
// detached store control block alive through the return from that callback.
bool tc_resource_store_begin_request(tc_resource_store* store, tc_handle h);
void tc_resource_store_end_request(tc_resource_store* store, tc_handle h);
