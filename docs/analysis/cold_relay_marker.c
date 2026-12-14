// Diagnostic marker only. Pass the ABI offset from this SDK to the debugger.
#include <core/tc_component.h>
#include <inspect/tc_runtime_type_registry.h>
#include <stddef.h>

__attribute__((noinline)) void trace_stage(const char* name, size_t declared_type_offset,
                                          size_t link_type_offset) {
    (void)name;
    (void)declared_type_offset;
    (void)link_type_offset;
}

void mark_stage(const char* name) {
    trace_stage(name, offsetof(tc_component, declared_type_name),
                offsetof(tc_runtime_type_instance_link, type_name));
}
