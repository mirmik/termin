#include "termin/dispatch/dispatcher.hpp"

#include <cstdio>
#include <cstdlib>

int main() {
    int value = 0;
    termin::Dispatcher dispatcher;
    const auto call = dispatcher.defer([&] { ++value; });
    if (!call) {
        std::fputs("Failed to enqueue the C++ callback\n", stderr);
        return EXIT_FAILURE;
    }
    const termin::DispatchStats stats = dispatcher.drain();
    const bool cancelled = call.cancel();
    if (cancelled || stats.executed != 1 || stats.failed || stats.internal_error || value != 1) {
        std::fprintf(stderr, "C++ dispatch failed: cancelled=%d executed=%zu failed=%zu error=%d value=%d\n",
                     cancelled, stats.executed, stats.failed, stats.internal_error, value);
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}
