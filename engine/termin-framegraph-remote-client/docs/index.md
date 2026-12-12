# Remote Framegraph Client

[Устройство сеанса](../../../docs/diagnostics/graph-remote.md) ·
[Выбор прохода](../../../docs/diagnostics/graph.md) ·
[Чтение пикселей](../../../docs/diagnostics/pixels.md)

`termin-framegraph-remote-client` owns the desktop-side loopback TCP transport
for the versioned framegraph protocol. It has no editor, Python, engine or GPU
dependency. One network thread performs connect/reconnect, handshake, framing
and callbacks. A bounded SPSC queue accepts commands from one editor thread;
commands left by a disconnected session are discarded and never replayed.

The client validates monotonic sequence and session identity before publishing
messages. Authentication, malformed streams, callback failures, queue overflow
and abnormal disconnects are logged and also delivered through the disconnect
callback where possible.

The client advertises exact color/HDR/depth snapshot reception. Blob assembly
belongs to the editor source rather than this transport: metadata and chunks
remain ordinary validated protocol messages here, preserving the client's
engine/GPU independence.

## Reciprocal smoke

The [test setup](../../../docs/diagnostics/graph-remote.md#условия-проверки)
uses a [standalone CMake project](../../../docs/diagnostics/graph-remote/CMakeLists.txt)
to build a matched client and Vulkan target against the installed SDK.
From the repository root with a single-config generator, run

```bash
cmake -S docs/diagnostics/graph-remote -B build/framegraph-pair \
    -DCMAKE_PREFIX_PATH="$PWD/sdk" -DTERMIN_SOURCE="$PWD"
cmake --build build/framegraph-pair
```

Start the target first. Wait for `READY` and run the client in another
terminal. Use the same disposable test token in both terminals.

```bash
build/framegraph-pair/bin/termin_framegraph_remote_smoke_target 46125 "${TEST_TOKEN:?}"
build/framegraph-pair/bin/termin_framegraph_remote_smoke_client 46125 "${TEST_TOKEN:?}"
```

The target executes a clear-only 256 × 256 graph. The client checks
authentication, topology, stale revisions, snapshot transfer, live preview,
ordered bursts, cancellation, visible drops and reconnection. During one
phase it deliberately slows down reception. The target prints capture,
readback, conversion and transfer counters. Both programs return a
non-zero exit status on failure.
