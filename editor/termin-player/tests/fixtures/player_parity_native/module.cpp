#include <termin_modules/native_module_abi.h>
#include <cstdio>

namespace {
    bool active = false;

    int32_t init(const termin_native_module_host_v1*, termin_native_module_error*) {
        std::puts("PARITY_NATIVE init");
        std::fflush(stdout);
        active = true;
        return 0;
    }

    int32_t stop(const termin_native_module_host_v1*, termin_native_module_error*) {
        std::puts("PARITY_NATIVE stop");
        std::fflush(stdout);
        active = false;
        return 0;
    }
}

TERMIN_NATIVE_MODULE_DESCRIPTOR_V1("parity_native", "1", "test", 0, init, stop);

extern "C" TERMIN_NATIVE_MODULE_EXPORT int parity_value() {
    // A second dlopen of the original artifact would see a fresh, uninitialized instance.
    return active ? 42 : -1;
}
