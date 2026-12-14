#pragma once
#include "tc_profiler.h"

namespace tc {
    // Fixed-name CPU scope. No allocation when profiling is disabled.
    class ProfilerScope {
    public:
        // Excluding a scope also mutes nested sections until this scope ends.
        explicit ProfilerScope(const char* name, bool include = true) : enabled_(tc_profiler_enabled()) {
            if (!enabled_)
                return;
            if (include)
                tc_profiler_begin_section(name);
            else
                tc_profiler_begin_section_muted(name);
        }
        ~ProfilerScope() {
            if (enabled_) tc_profiler_end_section();
        }
        ProfilerScope(const ProfilerScope&) = delete;
        ProfilerScope& operator=(const ProfilerScope&) = delete;
    private:
        bool enabled_;
    };
}
