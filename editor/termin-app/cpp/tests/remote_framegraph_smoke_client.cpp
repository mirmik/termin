#include <termin/framegraph_remote_client/client.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <utility>

using namespace std::chrono_literals;
using namespace termin::framegraph_remote;
using namespace termin::framegraph_remote_client;

namespace {
    constexpr char smoke_color[] = "remote_smoke_color";

    struct BurstProgress {
        std::uint16_t requested;
        std::uint16_t received = 0;
    };

    struct ObservedState {
        std::mutex mutex;
        std::condition_variable changed;
        std::optional<TargetHello> hello;
        std::uint64_t session_id = 0;
        std::optional<TopologySnapshot> topology;
        std::map<std::uint64_t, Status> statuses;
        std::map<std::uint64_t, std::set<StatusCode>> status_codes;
        std::map<std::uint64_t, BlobAssembler> blobs;
        std::set<std::uint64_t> completed_snapshot_requests;
        std::set<std::uint64_t> completed_preview_requests;
        std::map<std::uint64_t, BurstProgress> bursts;
        std::uint64_t drop_events = 0;
        std::string error;
        std::string disconnect_detail;
        std::atomic<bool> slow_receiver = false;
    };

    bool parse_port(const char* text, std::uint16_t& port) {
        char* end = nullptr;
        const unsigned long parsed = std::strtoul(text, &end, 10);
        if (!text[0] || !end || *end || parsed == 0 || parsed > 65535) {
            return false;
        }
        port = static_cast<std::uint16_t>(parsed);
        return true;
    }

    bool wait_for(ObservedState& state, const auto& predicate, std::chrono::milliseconds timeout = 8s) {
        std::unique_lock lock(state.mutex);
        const bool ready = state.changed.wait_for(
            lock, timeout, [&] { return !state.error.empty() || !state.disconnect_detail.empty() || predicate(); });
        if (!state.error.empty() || !state.disconnect_detail.empty()) {
            std::cerr << (state.error.empty() ? state.disconnect_detail : state.error) << '\n';
            return false;
        }
        if (!ready)
            std::cerr << "Timed out waiting for a framegraph response\n";
        return ready;
    }

    bool status_is(const ObservedState& state, std::uint64_t request_id, StatusCode code) {
        const auto found = state.status_codes.find(request_id);
        return found != state.status_codes.end() && found->second.contains(code);
    }

    Command topology_command(std::uint64_t request_id, CommandKind kind, const TopologySnapshot& topology) {
        Command command;
        command.request_id = request_id;
        command.kind = kind;
        command.target_id = topology.selected_target_id;
        command.graph_revision = topology.graph_revision;
        command.selector_kind = CaptureSelectorKind::resource;
        command.resource = smoke_color;
        return command;
    }

    void observe_message(ObservedState& observed, const DecodedMessage& decoded) {
        const bool slow_capture = std::holds_alternative<CaptureMetadata>(decoded.message) ||
                                  std::holds_alternative<BlobChunk>(decoded.message);
        if (slow_capture && observed.slow_receiver.load()) {
            std::this_thread::sleep_for(300ms);
        }

        std::lock_guard lock(observed.mutex);
        if (const auto* hello = std::get_if<TargetHello>(&decoded.message)) {
            observed.hello = *hello;
            observed.session_id = decoded.envelope.session_id;
        } else if (const auto* topology = std::get_if<TopologySnapshot>(&decoded.message)) {
            observed.topology = *topology;
        } else if (const auto* status = std::get_if<Status>(&decoded.message)) {
            observed.statuses[status->request_id] = *status;
            observed.status_codes[status->request_id].insert(status->code);
        } else if (const auto* metadata = std::get_if<CaptureMetadata>(&decoded.message)) {
            if (!observed.blobs.try_emplace(metadata->blob_id, *metadata).second)
                observed.error = "duplicate blob metadata";
        } else if (const auto* chunk = std::get_if<BlobChunk>(&decoded.message)) {
            const auto found = observed.blobs.find(chunk->blob_id);
            if (found == observed.blobs.end()) {
                observed.error = "blob chunk arrived before metadata";
            } else if (const auto result = found->second.append(*chunk); !result) {
                observed.error = result.detail;
            } else if (result.complete) {
                const auto& capture = found->second.metadata();
                if (capture.kind == CaptureKind::snapshot) {
                    observed.completed_snapshot_requests.insert(capture.request_id);
                } else if (capture.kind == CaptureKind::preview) {
                    observed.completed_preview_requests.insert(capture.request_id);
                } else if (capture.kind == CaptureKind::burst) {
                    const auto burst = observed.bursts.find(capture.request_id);
                    if (burst == observed.bursts.end() || burst->second.requested != capture.burst_count ||
                        burst->second.received != capture.burst_index) {
                        observed.error = "unexpected burst request, length or frame order";
                    } else {
                        ++burst->second.received;
                    }
                }
                observed.blobs.erase(found);
            }
        } else if (const auto* drop = std::get_if<DropEvent>(&decoded.message)) {
            observed.drop_events += drop->dropped_items;
        } else if (const auto* error = std::get_if<ErrorEvent>(&decoded.message)) {
            observed.error = "framegraph target error: " + error->detail;
        }
        observed.changed.notify_all();
    }

    auto on_disconnect(ObservedState& observed) {
        return [&observed](std::string detail) {
            std::lock_guard lock(observed.mutex);
            observed.disconnect_detail = std::move(detail);
            observed.changed.notify_all();
        };
    }

    bool send(RemoteFrameGraphClient& client, ObservedState& observed, const Command& command) {
        if (command.kind == CommandKind::capture_burst) {
            std::lock_guard lock(observed.mutex);
            observed.bursts.emplace(command.request_id, BurstProgress{command.burst_frames});
        }
        return client.send_command(command);
    }

    bool send_and_wait(RemoteFrameGraphClient& client,
                       ObservedState& observed,
                       const Command& command,
                       StatusCode code,
                       std::chrono::milliseconds timeout = 8s) {
        return send(client, observed, command) &&
               wait_for(observed, [&] { return status_is(observed, command.request_id, code); }, timeout);
    }

    int run_client(std::uint16_t port, const std::string& token) {
        ObservedState observed;
        ClientConfig config;
        config.port = port;
        config.authentication_token = token;
        config.reconnect = false;
        RemoteFrameGraphClient client(
            config,
            [&](const DecodedMessage& decoded) { observe_message(observed, decoded); },
            on_disconnect(observed));

        if (!client.start() || !wait_for(observed, [&] { return observed.hello.has_value(); })) {
            std::cerr << "Remote target handshake failed\n";
            client.stop();
            return 1;
        }

        Command refresh;
        refresh.request_id = 1;
        refresh.kind = CommandKind::refresh_topology;
        if (!client.send_command(refresh) || !wait_for(observed, [&] {
                return observed.topology.has_value() && status_is(observed, 1, StatusCode::completed);
            })) {
            std::cerr << "Topology refresh failed\n";
            client.stop();
            return 1;
        }

        TopologySnapshot topology;
        {
            std::lock_guard lock(observed.mutex);
            topology = *observed.topology;
        }
        const auto clear = std::ranges::find(topology.passes, "RemoteSmokeClear", &WirePass::name);
        if (topology.targets.empty() || clear == topology.passes.end() ||
            std::ranges::find(clear->writes, smoke_color) == clear->writes.end() ||
            std::ranges::find(topology.resources, smoke_color) == topology.resources.end() ||
            topology.selected_target_id == 0) {
            std::cerr << "Target returned an incomplete topology\n";
            client.stop();
            return 1;
        }

        Command stale = topology_command(2, CommandKind::select_target, topology);
        stale.graph_revision += 1;
        if (!send_and_wait(client, observed, stale, StatusCode::stale_revision)) {
            std::cerr << "Stale revision check failed\n";
            client.stop();
            return 1;
        }

        Command snapshot = topology_command(3, CommandKind::capture_snapshot, topology);
        snapshot.encoding = CaptureEncoding::native_pixels;
        if (!send_and_wait(client, observed, snapshot, StatusCode::accepted) || !wait_for(observed, [&] {
                return observed.completed_snapshot_requests.contains(3) &&
                       status_is(observed, 3, StatusCode::completed);
            })) {
            {
                std::lock_guard lock(observed.mutex);
                std::cerr << "Exact snapshot failed: error='" << observed.error
                          << "' pending_blobs=" << observed.blobs.size()
                          << " completed=" << observed.completed_snapshot_requests.contains(3);
                const auto found = observed.status_codes.find(3);
                if (found != observed.status_codes.end()) {
                    std::cerr << " status_codes=";
                    for (StatusCode code : found->second) {
                        std::cerr << static_cast<int>(code) << ',';
                    }
                }
                const auto latest = observed.statuses.find(3);
                if (latest != observed.statuses.end()) {
                    std::cerr << " detail='" << latest->second.detail << "'";
                }
                std::cerr << '\n';
            }
            client.stop();
            return 1;
        }

        Command stream = topology_command(4, CommandKind::start_stream, topology);
        stream.encoding = CaptureEncoding::rgba8;
        stream.max_preview_millifps = 20'000;
        stream.max_preview_long_edge = 256;
        if (!send_and_wait(client, observed, stream, StatusCode::accepted) ||
            !wait_for(observed, [&] { return observed.completed_preview_requests.contains(4); })) {
            std::cerr << "Live preview failed\n";
            client.stop();
            return 1;
        }
        Command stop = topology_command(5, CommandKind::stop_stream, topology);
        if (!send_and_wait(client, observed, stop, StatusCode::completed)) {
            std::cerr << "Live preview stop failed\n";
            client.stop();
            return 1;
        }

        Command burst = topology_command(6, CommandKind::capture_burst, topology);
        burst.encoding = CaptureEncoding::native_pixels;
        burst.burst_frames = 3;
        if (!send_and_wait(client, observed, burst, StatusCode::accepted) ||
            !wait_for(
                observed,
                [&] {
                    return observed.bursts.at(burst.request_id).received == burst.burst_frames &&
                           status_is(observed, burst.request_id, StatusCode::completed);
                },
                12s)) {
            std::cerr << "Burst capture failed\n";
            client.stop();
            return 1;
        }

        Command cancelled = topology_command(7, CommandKind::capture_burst, topology);
        cancelled.encoding = CaptureEncoding::native_pixels;
        cancelled.burst_frames = 6;
        Command cancel;
        cancel.request_id = 8;
        cancel.kind = CommandKind::cancel;
        if (!send(client, observed, cancelled) || !client.send_command(cancel) || !wait_for(observed, [&] {
                return status_is(observed, 7, StatusCode::cancelled) && status_is(observed, 8, StatusCode::cancelled);
            })) {
            std::cerr << "Capture cancellation failed\n";
            client.stop();
            return 1;
        }

        Command slow_stream = topology_command(9, CommandKind::start_stream, topology);
        slow_stream.encoding = CaptureEncoding::rgba8;
        slow_stream.max_preview_millifps = 60'000;
        slow_stream.max_preview_long_edge = 256;
        observed.slow_receiver = true;
        if (!send_and_wait(client, observed, slow_stream, StatusCode::accepted)) {
            observed.slow_receiver = false;
            std::cerr << "Slow receiver stream start failed\n";
            client.stop();
            return 1;
        }
        std::this_thread::sleep_for(4s);
        observed.slow_receiver = false;
        if (!wait_for(observed, [&] { return observed.drop_events > 0; }, 12s)) {
            std::cerr << "Slow receiver did not observe bounded drops\n";
            client.stop();
            return 1;
        }
        Command slow_stop = topology_command(10, CommandKind::stop_stream, topology);
        if (!send_and_wait(client, observed, slow_stop, StatusCode::completed)) {
            std::cerr << "Slow receiver stream stop failed\n";
            client.stop();
            return 1;
        }

        client.stop();

        ObservedState reconnected;
        RemoteFrameGraphClient second(
            std::move(config),
            [&](const DecodedMessage& decoded) { observe_message(reconnected, decoded); },
            on_disconnect(reconnected));
        if (!second.start() || !wait_for(reconnected, [&] { return reconnected.hello.has_value(); })) {
            std::cerr << "Reconnect handshake failed\n";
            second.stop();
            return 1;
        }
        Command second_refresh;
        second_refresh.request_id = 12;
        second_refresh.kind = CommandKind::refresh_topology;
        if (!second.send_command(second_refresh) || !wait_for(reconnected, [&] {
                return reconnected.topology.has_value() && status_is(reconnected, 12, StatusCode::completed);
            })) {
            std::cerr << "Reconnect topology refresh failed\n";
            second.stop();
            return 1;
        }
        second.stop();

        if (!observed.error.empty() || !reconnected.error.empty()) {
            std::cerr << observed.error << reconnected.error << '\n';
            return 1;
        }
        if (observed.session_id == reconnected.session_id) {
            std::cerr << "Target reused the first session id on reconnect\n";
            return 1;
        }
        const auto hello = *observed.hello;
        std::cout << "target=" << hello.platform << '/' << hello.abi << " pid=" << hello.process_id
                  << " topology_revision=" << topology.graph_revision << " targets=" << topology.targets.size()
                  << " passes=" << topology.passes.size() << " resources=" << topology.resources.size()
                  << " burst_received=" << observed.bursts.at(burst.request_id).received
                  << " before_cancel=" << observed.bursts.at(cancelled.request_id).received
                  << " drops=" << observed.drop_events
                  << " reconnect_sessions=" << client.status().sessions + second.status().sessions << '\n';
        return 0;
    }

} // namespace

int main(int argc, char** argv) {
    if (argc != 3) {
        std::cerr << "Usage: " << argv[0] << " PORT TOKEN\n";
        return 2;
    }
    std::uint16_t port = 0;
    if (!parse_port(argv[1], port) || !argv[2][0]) {
        std::cerr << "PORT must be in 1..65535 and TOKEN must be non-empty\n";
        return 2;
    }
    return run_client(port, argv[2]);
}
