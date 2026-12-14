#pragma once

#include <termin/python_host/python_host.hpp>

#include <cstdio>

namespace termin::test {

    inline bool initialize_python(const char* host_name) {
        python_host::Config config;
        config.host_name = host_name;
        config.home = TERMIN_TEST_PYTHON_HOME;
        config.site_import = false;
        const auto result = python_host::initialize(config);
        if (!result.ok) {
            std::fprintf(stderr, "%s (SDK Python home: %s)\n", result.error.c_str(), TERMIN_TEST_PYTHON_HOME);
        }
        return result.ok;
    }

} // namespace termin::test
