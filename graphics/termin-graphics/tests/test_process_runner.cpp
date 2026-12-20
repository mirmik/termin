#include <tgfx2/internal/process_runner.hpp>

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <string>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

int main(int argc, char** argv) {
    const std::string payload(256 * 1024, 'x');
    if (argc > 1) {
        if (std::string(argv[1]) == "quiet")
            return 7;
#ifdef _WIN32
        if (std::string(argv[1]) == "signal") {
            const auto id = static_cast<std::uintptr_t>(std::stoull(argv[2]));
            SetEvent(reinterpret_cast<HANDLE>(id));
            return 0;
        }
#endif
        // More than an anonymous pipe can hold. The parent must drain the
        // stream while this process is running, including on failure.
        std::fputs("start|", stdout);
        std::fflush(stdout);
        std::fputs(payload.c_str(), stderr);
        std::fflush(stderr);
        std::fputs("|end", stdout);
        return 9;
    }

    using tgfx::internal::run_process;
    const auto captured = run_process({argv[0], "with output"}, true);
    assert(captured.start_error.empty());
    assert(captured.exit_code == 9);
    assert(captured.output == "start|" + payload + "|end");

    const auto direct = run_process({argv[0], "quiet"});
    assert(direct.start_error.empty() && direct.exit_code == 7 && direct.output.empty());
    const auto missing = run_process({std::string(argv[0]) + ".does-not-exist"}, true);
    assert(missing.exit_code != 0);
    assert(!missing.start_error.empty() || !missing.output.empty());

#ifdef _WIN32
    // A concurrent launch can have another inheritable pipe writer open.
    // Inheriting it would keep the other command from reaching EOF.
    SECURITY_ATTRIBUTES security{sizeof(security), nullptr, TRUE};
    HANDLE unrelated = CreateEventW(&security, TRUE, FALSE, nullptr);
    assert(unrelated);
    for (bool capture : {true, false}) {
        const auto id = std::to_string(reinterpret_cast<std::uintptr_t>(unrelated));
        const auto result = run_process({argv[0], "signal", id}, capture);
        assert(result.start_error.empty() && result.exit_code == 0);
        assert(WaitForSingleObject(unrelated, 0) == WAIT_TIMEOUT);
    }
    CloseHandle(unrelated);
#endif
}
