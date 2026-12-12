#include "guard_main.h"

#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <termin/profiler_app/session.hpp>

using termin::profiler_app::RemoteProfilerSession;

TEST_CASE("Standalone profiler validates endpoint without exposing token") {
    RemoteProfilerSession session(32);

    CHECK(session.gpu_summary_model()->text().find("GPU: unavailable") != std::string::npos);
    CHECK(session.gpu_summary_model()->text().find("GPU: 0.000") == std::string::npos);
    CHECK(session.gpu_detail_model()->text().find("GPU: unavailable") != std::string::npos);

    CHECK(!session.connect("", "secret-token"));
    CHECK(session.connection_model()->text().find("Port") != std::string::npos);
    CHECK(session.connection_model()->text().find("secret-token") == std::string::npos);

    CHECK(!session.connect("0", "secret-token"));
    CHECK(!session.connect("65536", "secret-token"));
    CHECK(!session.connect("not-a-port", "secret-token"));
    CHECK(!session.connect("46051", ""));
    CHECK(session.connection_model()->text().find("Token") != std::string::npos);
}

TEST_CASE("Standalone profiler connection lifecycle is idempotent") {
    RemoteProfilerSession session(32);

    CHECK(session.connect("65534", "lifecycle-token"));
    CHECK(session.connection_requested());
    CHECK_EQ(session.port(), 65534);
    CHECK(session.connection_model()->text().find("lifecycle-token") == std::string::npos);

    session.disconnect();
    CHECK(!session.connection_requested());
    CHECK_EQ(session.port(), 0);
    CHECK(session.connection_model()->text().find("Disconnected") != std::string::npos);

    session.disconnect();
    session.close();
    session.close();
    CHECK(session.connection_model()->text().find("closed") != std::string::npos);
}

TEST_CASE("Remote controls follow acknowledgements received between UI updates") {
    using namespace termin::profiler_remote;
    std::vector<Control> sent;
    auto source = std::make_unique<termin::RemoteFrameProfilerSource>(8, [&](const Control& command) {
        sent.push_back(command);
        return true;
    });
    auto* incoming = source.get();
    std::uint64_t sequence = 0;
    const auto receive = [&](const Message& message) {
        Envelope envelope{};
        envelope.type = message_type(message);
        envelope.sequence = ++sequence;
        envelope.session_id = 1;
        return incoming->ingest({envelope, message});
    };
    TargetHello hello;
    hello.capabilities = static_cast<std::uint64_t>(Capability::cadence_capture) |
                         static_cast<std::uint64_t>(Capability::hierarchical_sections);
    REQUIRE(receive(hello));
    termin::FrameProfilerController controller(std::move(source));

    // The CLI can complete a short capture before the timeline refreshes.
    controller.start_capture();
    REQUIRE(sent.size() == 1);
    CHECK(sent.back().kind == ControlKind::start_capture);
    Status status;
    status.capturing = true;
    status.request_id = sent.back().request_id;
    REQUIRE(receive(status));
    controller.pause();
    REQUIRE(sent.size() == 2);
    CHECK(sent.back().kind == ControlKind::pause_capture);
    status.capturing = false;
    status.request_id = sent.back().request_id;
    REQUIRE(receive(status));
    controller.start_capture();
    REQUIRE(sent.size() == 3);
    CHECK(sent.back().kind == ControlKind::start_capture);

    controller.set_profiling(true);
    REQUIRE(sent.size() == 4);
    status.capturing = true;
    status.profiling_sections = true;
    status.request_id = sent.back().request_id;
    REQUIRE(receive(status));
    controller.set_profiling(false);
    REQUIRE(sent.size() == 5);
    CHECK(sent.back().kind == ControlKind::set_sections);
    CHECK_FALSE(sent.back().enabled);
}

GUARD_TEST_MAIN();
