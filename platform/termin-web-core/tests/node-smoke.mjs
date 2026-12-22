import path from "node:path";
import assert from "node:assert/strict";
import { createHash } from "node:crypto";
import { readFile } from "node:fs/promises";
import { fileURLToPath, pathToFileURL } from "node:url";

const outputDirectory = process.env.TERMIN_WEB_CORE_DIR;
if (!outputDirectory) {
    throw new Error("TERMIN_WEB_CORE_DIR is required");
}

const loaderUrl = pathToFileURL(path.join(outputDirectory, "termin-web-core.mjs"));
const { createTerminCore } = await import(loaderUrl.href);
const hostUrl = pathToFileURL(path.join(outputDirectory, "termin-web-host.mjs"));
const {
    assertTerminWebEnvironment,
    createTerminWebHost,
    terminWebEnvironment,
    TerminWebHostState,
} = await import(hostUrl.href);
const inputUrl = pathToFileURL(path.join(outputDirectory, "termin-web-input.mjs"));
const {
    createTerminWebInputAdapter,
    inputModifiers,
    pointerDevice,
    terminKeyCode,
    terminMouseButton,
    terminScanCode,
} = await import(inputUrl.href);
const core = await createTerminCore({
    locateFile: (file) => path.join(outputDirectory, file),
});
core.smoke();
core.lifecycleSmoke();

assert.deepEqual(terminWebEnvironment({
    isSecureContext: true,
    crossOriginIsolated: false,
    navigator: {gpu: {}},
}), {secureContext: true, webGpu: true, webGl2: false, crossOriginIsolated: false});
assert.throws(
    () => assertTerminWebEnvironment({isSecureContext: false, navigator: {gpu: {}}}),
    /WebGL 2, or WebGPU/);
assert.throws(
    () => assertTerminWebEnvironment({isSecureContext: true, navigator: {}}),
    /WebGL 2, or WebGPU/);
assert.equal(assertTerminWebEnvironment({
    isSecureContext: false,
    navigator: {},
    WebGL2RenderingContext: class {},
}).webGl2, true);

assert.equal(inputModifiers({shiftKey: true, ctrlKey: true, altKey: false, metaKey: true}), 11);
assert.equal(terminKeyCode({key: "w"}), 87);
assert.equal(terminKeyCode({key: "ß"}), -1);
assert.equal(terminKeyCode({key: "ArrowLeft"}), 263);
assert.equal(terminScanCode("KeyA"), 4);
assert.equal(terminMouseButton(1), 2);
assert.equal(terminMouseButton(2), 1);
assert.equal(pointerDevice(undefined), 0);

class FakeEventTarget {
    constructor() {
        this.listeners = new Map();
    }
    addEventListener(type, listener) {
        if (!this.listeners.has(type)) this.listeners.set(type, new Set());
        this.listeners.get(type).add(listener);
    }
    removeEventListener(type, listener) {
        this.listeners.get(type)?.delete(listener);
    }
    emit(type, event = {}) {
        for (const listener of this.listeners.get(type) ?? []) listener(event);
    }
}

class FakeCanvas extends FakeEventTarget {
    constructor() {
        super();
        this.width = 100;
        this.height = 50;
        this.tabIndex = -1;
        this.rect = {left: 10, top: 20, width: 200, height: 100};
    }
    hasAttribute() { return false; }
    getBoundingClientRect() { return this.rect; }
    focus() {}
    setPointerCapture() {}
    hasPointerCapture() { return true; }
    releasePointerCapture() {}
}

// Exercise the actual JS/Wasm transfer helpers with a small instrumented heap.
// The browser gate separately verifies the native data, handles and pixels.
{
    const {TerminWebChart, chartGrid, chartProfiles, chartResultCount} = await import(
        pathToFileURL(path.join(outputDirectory, "termin-web-chart.mjs")).href);
    const calls = [];
    const module = {
        HEAPU8: new Uint8Array(128),
        _malloc(bytes) { calls.push(["allocate", bytes]); return 8; },
        _free(address) { calls.push(["free", address]); },
    };
    const canvas = new FakeCanvas();
    canvas.style = {};
    const chart = new TerminWebChart(canvas, {module}, {}, 1);
    const {buffers, args} = chartProfiles({axis: "y", indices: [1, 0, 3]});
    chart.withBuffers([...buffers, [1.5], {type: BigUint64Array, data: [1, 2n ** 63n]}], (i, c, x, bins) => {
        assert.deepEqual(args(i, c), [1, 1, 8, 3, 0, 0]);
        assert.deepEqual([...new Uint32Array(module.HEAPU8.buffer, i, 3)], [1, 0, 3]);
        assert.equal(new Float64Array(module.HEAPU8.buffer, x, 1)[0], 1.5);
        assert.deepEqual([...new BigUint64Array(module.HEAPU8.buffer, bins, 2)], [1n, 2n ** 63n]);
    });
    assert.throws(() => chart.withBuffers([[1]], () => { throw Error("rejected by tcplot"); }), /rejected/);
    assert.throws(() => chart.withBuffers([{type: BigUint64Array, data: [2n ** 64n]}], () => {}), /64-bit/);
    assert.throws(() => chart.withBuffers([{type: BigUint64Array, data: [2 ** 53]}], () => {}), /64-bit/);
    assert.throws(() => chart.withBuffers([[1, "bad"]], () => {}), /numeric/);
    assert.throws(() => chart.withDoubles(1.5, () => {}), /Wasm/);
    assert.throws(() => chart.withDoubles(2 ** 28, () => {}), /Wasm/);
    assert.throws(() => chart.withBuffers([new Array(2 ** 27), new Array(2 ** 27)], () => {}), /Wasm/);
    assert.throws(() => chartGrid(new Array(65536), new Array(65536), []), /row-major/);
    assert.throws(() => chartGrid(new Array(2 ** 27), new Array(2 ** 27), []), /row-major/);
    assert.throws(() => chartResultCount(2 ** 26, "levels", 32), /levels/);
    assert.throws(() => chartProfiles({step: 0}), /step/);
    assert.throws(() => chartProfiles({indices: [0], coordinates: [0]}), /profiles/);
    assert.throws(() => chartProfiles({indices: [2 ** 32]}), /index/);
    assert.deepEqual(calls, [
        ["allocate", 40], ["free", 8], ["allocate", 8], ["free", 8], ["allocate", 8], ["free", 8],
        ["allocate", 8], ["free", 8], ["allocate", 16], ["free", 8],
    ]);
    module._malloc = () => 0;
    assert.throws(() => chart.withBuffers([[1]], () => assert.fail("null allocation accepted")), /allocate/);
    chart.disposed = true;
    assert.throws(() => chart.withBuffers([[1]], () => {}), /disposed/);
}

const inputCalls = [];
const fakeModule = new Proxy({
    ccall(name, returnType, argumentTypes, args) {
        inputCalls.push({name, args});
        return 1;
    },
}, {
    get(target, property) {
        if (property in target) return target[property];
        if (typeof property === "string" && property.startsWith("_termin_web_host_")) {
            return (...args) => {
                inputCalls.push({name: property, args});
                return 1;
            };
        }
        return undefined;
    },
});
const fakeCanvas = new FakeCanvas();
const fakeWindow = new FakeEventTarget();
const fakeDocument = new FakeEventTarget();
fakeDocument.hidden = false;
let pixelRatio = 2;
const inputAdapter = createTerminWebInputAdapter(fakeModule, {
    canvas: fakeCanvas,
    window: fakeWindow,
    document: fakeDocument,
    ResizeObserver: null,
    devicePixelRatio: () => pixelRatio,
    logger: {error() {}, warn() {}},
}).attach();
assert.deepEqual([fakeCanvas.width, fakeCanvas.height], [400, 200]);
inputAdapter.setEnabled(true);
assert.deepEqual(inputCalls.shift(), {name: "_termin_web_host_resize", args: [400, 200]});
fakeCanvas.emit("pointerdown", {
    pointerId: 7, pointerType: "mouse", button: 1, detail: 1,
    clientX: 110, clientY: 70, pressure: 0.5,
    shiftKey: false, ctrlKey: false, altKey: false, metaKey: false,
    preventDefault() {},
});
fakeCanvas.emit("pointermove", {
    pointerId: 7, pointerType: "mouse", clientX: 150, clientY: 80, pressure: 0.5,
});
assert.deepEqual(inputCalls[0], {
    name: "_termin_web_host_dispatch_mouse_button",
    args: [200, 100, 2, 1, 0, 1],
});
assert.equal(inputCalls[1].name, "_termin_web_host_dispatch_mouse_move");
assert.equal(inputCalls.length, 2);
fakeCanvas.emit("pointermove", {
    pointerId: 8, clientX: 160, clientY: 85, pressure: 0,
});
assert.equal(inputCalls.at(-1).name, "_termin_web_host_dispatch_mouse_move");
fakeCanvas.rect = {left: 10, top: 20, width: 300, height: 150};
assert.equal(inputAdapter.syncCanvasSize(), true);
assert.deepEqual(inputCalls.at(-1), {
    name: "_termin_web_host_resize",
    args: [600, 300],
});
pixelRatio = 3;
fakeCanvas.rect = {left: 10, top: 20, width: 200, height: 100};
assert.equal(inputAdapter.syncCanvasSize(), true);
assert.deepEqual([fakeCanvas.width, fakeCanvas.height], [600, 300]);
assert.equal(inputAdapter.syncCanvasSize(), false);
inputCalls.length = 0;
for (const ratio of [1, 2, 1]) {
    pixelRatio = ratio;
    assert.equal(inputAdapter.syncCanvasDensity(), true);
    assert.deepEqual(inputCalls.shift(), {
        name: "_termin_web_host_resize", args: [200 * ratio, 100 * ratio],
    });
    assert.equal(inputAdapter.syncCanvasDensity(), false);
    fakeWindow.emit("resize");
    assert.equal(inputCalls.length, 0, "a stable pixel ratio must not publish redundant native resizes");
}
// A printable character does not need a corresponding engine key code.
// Key presses, text and completed IME compositions are separate events.
inputCalls.length = 0;
fakeCanvas.emit("keydown", {key: "w", code: "KeyW"});
fakeCanvas.emit("keyup", {key: "w", code: "KeyW"});
fakeCanvas.emit("keydown", {key: "ц", code: "KeyW"});
fakeCanvas.emit("keyup", {key: "ц", code: "KeyW"});
fakeCanvas.emit("keydown", {key: "!", code: "Digit1", shiftKey: true});
fakeCanvas.emit("keydown", {key: "⚓", code: "Unidentified"});
fakeCanvas.emit("keydown", {key: "🛟", code: "Unidentified"});
fakeCanvas.emit("keydown", {key: "ю", code: "Period", ctrlKey: true});
fakeCanvas.emit("keydown", {key: "я", code: "KeyZ", metaKey: true});
fakeCanvas.emit("keydown", {key: "ж", code: "Semicolon", isComposing: true});
fakeCanvas.emit("compositionend", {data: "жёлтый"});
fakeCanvas.emit("keydown", {key: "Unidentified", code: "Unidentified"});
assert.deepEqual(inputCalls, [
    {name: "_termin_web_host_dispatch_key", args: [87, 26, 1, 0]},
    {name: "termin_web_host_dispatch_text", args: ["w"]},
    {name: "_termin_web_host_dispatch_key", args: [87, 26, 0, 0]},
    ...["ц", "!", "⚓", "🛟", "жёлтый"].map(text => ({name: "termin_web_host_dispatch_text", args: [text]})),
]);
inputAdapter.setEnabled(false);
assert.equal(inputCalls.at(-1).name, "_termin_web_host_dispatch_focus_lost");
inputAdapter.detach();

async function fetchFile(url) {
    try {
        const bytes = await readFile(fileURLToPath(url));
        return {
            ok: true,
            status: 200,
            async arrayBuffer() {
                return bytes.buffer.slice(bytes.byteOffset, bytes.byteOffset + bytes.byteLength);
            },
        };
    } catch (error) {
        if (error.code !== "ENOENT") throw error;
        return {
            ok: false,
            status: 404,
            async arrayBuffer() {
                return new ArrayBuffer(0);
            },
        };
    }
}

let nextFrame = 1;
let timestamp = 0;
const frameTimers = new Map();
function requestFrame(callback) {
    const id = nextFrame++;
    const timer = setTimeout(() => {
        frameTimers.delete(id);
        timestamp += 1000 / 60;
        callback(timestamp);
    }, 0);
    frameTimers.set(id, timer);
    return id;
}
function cancelFrame(id) {
    clearTimeout(frameTimers.get(id));
    frameTimers.delete(id);
}

const fixtures = pathToFileURL(path.join(outputDirectory, "fixtures") + path.sep);
const host = createTerminWebHost(core, {
    headless: true,
    fetch: fetchFile,
    requestAnimationFrame: requestFrame,
    cancelAnimationFrame: cancelFrame,
    logger: {error() {}},
});
await host.load(new URL("core-package/", fixtures));
assert.equal(host.metrics.packageRequests, 1);
assert.equal(host.metrics.packageProvider, "blob");
assert.equal(core.module.FS.analyzePath("/termin-runtime").exists, false);
await host.waitForFrames(3);
if (host.state !== TerminWebHostState.Running || host.entityCount() !== 1) {
    throw new Error("runtime host did not run the packaged entry scene");
}
host.onFrame = () => {
    host.onFrame = null;
    host.stop();
    host.start();
};
await host.waitForFrames(host.frameCount() + 2);
assert.equal(frameTimers.size, 1, "restart from onFrame must leave one scheduled callback");
await host.reload(new URL("core-package/", fixtures));
await host.waitForFrames(2);
if (host.entityCount() !== 1) {
    throw new Error("runtime host reload lost the entry scene");
}
await host.teardown();
if (host.state !== TerminWebHostState.Idle || host.entityCount() !== 0) {
    throw new Error("runtime host teardown did not release the package");
}
// A caller can replace a view before the first fetch, or while a custom
// loader that ignores AbortSignal is still resolving the old scene.
const packageUrl = new URL("core-package/", fixtures);
let finishFetch;
const fetchPending = new Promise((resolve) => { finishFetch = resolve; });
let notifyFetch;
const startedFetch = new Promise((resolve) => { notifyFetch = resolve; });
let fetchCount = 0;
const pendingStates = [];
const pendingHost = createTerminWebHost(core, {
    headless: true,
    async fetch(url) {
        ++fetchCount;
        notifyFetch();
        await fetchPending;
        return fetchFile(url);
    },
    requestAnimationFrame: requestFrame,
    cancelAnimationFrame: cancelFrame,
    onStateChange({state}) { pendingStates.push(state); },
    logger: {error() {}},
});
const loading = pendingHost.load(packageUrl);
const overlap = pendingHost.reload(packageUrl);
const overlapResult = assert.rejects(overlap, /load is already in progress/);
await startedFetch;
assert.equal(fetchCount, 1, "overlapping loads must not make a second request");
const closing = pendingHost.teardown();
finishFetch();
await Promise.all([overlapResult, assert.rejects(loading, {name: "AbortError"}), closing]);
assert.equal(pendingHost.state, TerminWebHostState.Idle);
assert.equal(pendingHost.entityCount(), 0);
assert.deepEqual(pendingStates, ["idle", "loading", "idle"]);
assert.equal(frameTimers.size, 0);
const cancelled = pendingHost.load(packageUrl);
await Promise.all([assert.rejects(cancelled, {name: "AbortError"}), pendingHost.teardown()]);
assert.equal(fetchCount, 1, "immediate teardown should not issue a request");
assert.deepEqual(pendingStates, ["idle", "loading", "idle"]);

// Teardown between staging a blob and opening it must drop the pending
// reader, including when graphics startup failed before allocating a player.
await pendingHost.loadPackageBlob(packageUrl);
const wasm = core.module;
assert.ok(wasm.ccall("termin_web_host_graphics_start", "number",
    ["number", "number", "number", "string"], [0, 0, 2, "#canvas"]) < 0);
assert.match(wasm.UTF8ToString(wasm._termin_web_host_graphics_error()), /size must be positive/);
await pendingHost.teardown();
assert.equal(wasm._termin_web_host_graphics_status(), 0);
assert.equal(wasm.UTF8ToString(wasm._termin_web_host_graphics_error()), "");
assert.equal(wasm.ccall("termin_web_host_load_headless", "number", ["string"], [""]), 0);
assert.match(wasm.UTF8ToString(wasm._termin_web_host_error()), /root must not be empty/);

await pendingHost.load(packageUrl, {autoStart: false});
assert.equal(pendingHost.state, TerminWebHostState.Ready);
assert.equal(pendingHost.entityCount(), 1);
// A caller can handle a missing object. The render loop must never see a
// rejected scene command as a fatal frame error on its next callback.
for (const command of [
    () => pendingHost.pickEntity(4, 5),
    () => pendingHost.setLightEnabled("missing", true),
    () => pendingHost.resetRigidBody("missing"),
]) {
    assert.throws(command, /no active browser scene/);
    assert.equal(wasm.UTF8ToString(wasm._termin_web_host_error()), "");
}
await pendingHost.teardown();

for (const [fixture, expected] of [
    ["invalid-package/", "version 4"],
    ["invalid-path-package/", "dot segments"],
    ["unsupported-component-package/", "MeshComponent"],
    ["unsupported-resource-package/", "Texture"],
    ["missing-package/", "HTTP 404"],
]) {
    try {
        await host.load(new URL(fixture, fixtures));
        throw new Error(`${fixture} unexpectedly loaded`);
    } catch (error) {
        if (!error.message.includes(expected) || host.state !== TerminWebHostState.Error) {
            throw error;
        }
    }
}
await host.teardown();
const corruptingHost = createTerminWebHost(core, {
    headless: true,
    async fetch(url) {
        const response = await fetchFile(url);
        if (!response.ok) return response;
        const bytes = new Uint8Array(await response.arrayBuffer());
        bytes[bytes.length - 1] ^= 0xff;
        return {
            ok: true,
            status: 200,
            async arrayBuffer() { return bytes.buffer; },
        };
    },
    requestAnimationFrame: requestFrame,
    cancelAnimationFrame: cancelFrame,
    logger: {error() {}},
});
await assert.rejects(
    corruptingHost.load(new URL("core-package/", fixtures)),
    /hash mismatch/);
await corruptingHost.teardown();

// Use a real indexed blob, intentionally containing only the manifest. Target
// errors must win over missing resources and Node's lack of a graphics device.
function manifestBlob(target) {
    const data = Buffer.from(JSON.stringify({version: 4, target_requirements: target}));
    const index = Buffer.from(JSON.stringify({version: 1, entries: [{
        path: "manifest.json", offset: 0, size: data.length,
        sha256: createHash("sha256").update(data).digest("hex"),
    }]}));
    const prefix = Buffer.alloc(12);
    prefix.write("TRPKG01\n");
    prefix.writeUInt32LE(index.length, 8);
    return Buffer.concat([prefix, index, data]);
}
for (const [platform, backends, requested, error] of [
    [{os: "linux", arch: "x86_64"}, ["vulkan"], "auto", /linux\/x86_64.*web\/wasm32/],
    [{os: "web", arch: "wasm32"}, ["vulkan"], "auto", /target_requirements.backends.*vulkan/],
    [{os: "web", arch: "wasm32"}, ["webgpu"], "webgl2", /only webgpu, requested webgl2/],
    [{os: "web", arch: "wasm32"}, ["webgl2"], "webgpu", /only webgl2, requested webgpu/],
]) {
    const targetHost = createTerminWebHost(core, {
        graphicsBackend: requested,
        async fetch() {
            return {ok: true, async arrayBuffer() { return manifestBlob({platform, backends}); }};
        },
        requestAnimationFrame: requestFrame,
        cancelAnimationFrame: cancelFrame,
        logger: {error() {}},
    });
    await assert.rejects(targetHost.load(packageUrl), error);
    assert.equal(targetHost.state, TerminWebHostState.Error);
    assert.equal(targetHost.entityCount(), 0);
    assert.equal(targetHost.frameCount(), 0);
    assert.equal(wasm._termin_web_host_graphics_status(), 0);
    await targetHost.teardown();
}
core.shutdown();
core.lifecycleSmoke();
core.shutdown();

const simulatedDeviceLossModule = {
    _termin_web_host_frame_count() { return 1; },
    _termin_web_host_error() { return 1; },
    _termin_web_host_loop_stop() {},
    UTF8ToString(pointer) {
        return pointer === 1 ? "device lost: simulated" : "";
    },
};
const simulatedDeviceLossHost = createTerminWebHost(simulatedDeviceLossModule, {
    fetch: fetchFile,
    requestAnimationFrame: requestFrame,
    cancelAnimationFrame: cancelFrame,
    logger: {error() {}},
});
simulatedDeviceLossHost.state = TerminWebHostState.Running;
simulatedDeviceLossHost.nativeLoaded = true;
simulatedDeviceLossHost.tick(1000 / 60);
assert.equal(simulatedDeviceLossHost.state, TerminWebHostState.Error);
assert.match(simulatedDeviceLossHost.error, /device lost: simulated/);

console.log("TERMIN_WEB_CORE_NODE_SMOKE_PASSED");
