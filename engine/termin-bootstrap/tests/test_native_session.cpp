#include <termin/bootstrap/bootstrap.hpp>

#include <cstdio>

namespace {
    int interpreter_queries = 0;
}

// Only this test executable exports the probe. The regular Python-enabled
// bootstrap library must not query an interpreter in a native session.
extern "C" __attribute__((visibility("default"))) int Py_IsInitialized() {
    ++interpreter_queries;
    return 0;
}

int main() {
    for (int i = 0; i < 2; ++i) {
        termin::bootstrap::bootstrap_runtime();
        termin::bootstrap::shutdown_runtime();
    }
    if (interpreter_queries != 0) {
        std::fprintf(stderr, "Native bootstrap queried CPython %d times\n", interpreter_queries);
        return 1;
    }
    return 0;
}
