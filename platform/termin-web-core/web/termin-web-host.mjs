export const TerminWebHostState = Object.freeze({
    Idle: "idle",
    Loading: "loading",
    Ready: "ready",
    Running: "running",
    Stopped: "stopped",
    Error: "error",
});

export const TerminWebGraphicsBackend = Object.freeze({
    Auto: "auto",
    WebGPU: "webgpu",
    WebGL2: "webgl2",
});

let nextCanvasId = 1;

export function terminWebEnvironment(scope = globalThis) {
    return Object.freeze({
        secureContext: scope.isSecureContext === true,
        webGpu: Boolean(scope.navigator?.gpu),
        webGl2: Boolean(scope.WebGL2RenderingContext),
        crossOriginIsolated: scope.crossOriginIsolated === true,
    });
}

export function assertTerminWebEnvironment(scope = globalThis) {
    const environment = terminWebEnvironment(scope);
    if (!environment.webGl2 && !(environment.secureContext && environment.webGpu)) {
        throw new Error(
            "Termin Web requires WebGL 2, or WebGPU in a secure context (HTTPS or loopback localhost)");
    }
    return environment;
}

function packageBaseUrl(packageUrl) {
    const base = new URL(packageUrl, globalThis.location?.href ?? import.meta.url);
    return base.href.endsWith("/") ? base : new URL(`${base.href}/`);
}

function describeThrown(module, error) {
    if (error instanceof Error && error.message) return error.message;
    try {
        const [type, message] = module.getExceptionMessage(error);
        if (message) return type ? `${type}: ${message}` : message;
    } catch {
        // Not an Emscripten C++ exception; use its serializable JS shape below.
    }
    if (error instanceof Error && error.cause !== undefined) {
        const cause = describeThrown(module, error.cause);
        if (cause) return cause;
    }
    try {
        const serialized = JSON.stringify(error);
        if (serialized && serialized !== "{}") return serialized;
    } catch {
        // Fall through to the generic string representation.
    }
    return String(error);
}

export class TerminWebHost {
    #loading = null;

    constructor(core, options = {}) {
        this.module = core.module ?? core;
        this.canvas = options.canvas ?? null;
        this.generatedCanvasId = "";
        this.statusElement = options.statusElement ?? null;
        this.onStateChange = options.onStateChange ?? null;
        this.onFrame = options.onFrame ?? null;
        this.logger = options.logger ?? globalThis.console;
        this.headless = options.headless ?? false;
        this.requestedGraphicsBackend = options.graphicsBackend ?? TerminWebGraphicsBackend.Auto;
        this.graphicsBackend = "";
        this.fetch = options.fetch ?? globalThis.fetch?.bind(globalThis);
        this.requestFrame = options.requestAnimationFrame ??
            globalThis.requestAnimationFrame?.bind(globalThis);
        this.cancelFrame = options.cancelAnimationFrame ??
            globalThis.cancelAnimationFrame?.bind(globalThis);
        if (!this.fetch) throw new Error("TerminWebHost requires fetch");
        if (!this.requestFrame || !this.cancelFrame) {
            throw new Error("TerminWebHost requires requestAnimationFrame support");
        }
        this.state = TerminWebHostState.Idle;
        this.error = "";
        this.packageBlobUrl = "";
        this.nativeLoaded = false;
        this.graphicsStarted = false;
        this.uiButtonListeners = null;
        this.nextUiButtonId = 1;
        this.frameRequest = null;
        this.lastTimestamp = null;
        this.lastObservedFrameCount = 0;
        this.loadStartedAt = 0;
        this.metrics = {};
        this.setState(this.state);
    }

    setState(state, error = "") {
        this.state = state;
        this.error = error;
        if (this.statusElement) {
            this.statusElement.textContent = error ? `${state}: ${error}` : state;
            this.statusElement.dataset.state = state;
        }
        this.onStateChange?.({state, error});
    }

    async fetchFile(url, label, signal) {
        const response = await this.fetch(url, {signal});
        if (!response.ok) {
            throw new Error(`failed to fetch ${label}: HTTP ${response.status}`);
        }
        return new Uint8Array(await response.arrayBuffer());
    }

    async loadPackageBlob(packageUrl, signal) {
        const supplied = new URL(packageUrl, globalThis.location?.href ?? import.meta.url);
        const isBlob = supplied.protocol === "data:" || supplied.protocol === "blob:" || supplied.pathname.endsWith(".trpkg");
        const blobUrl = isBlob
            ? supplied
            : new URL("package.trpkg", packageBaseUrl(supplied));
        const startedAt = performance.now();
        const blob = await this.fetchFile(blobUrl, "runtime package blob", signal);
        signal?.throwIfAborted();
        const pointer = this.module._malloc(blob.byteLength);
        if (!pointer) throw new Error("failed to allocate runtime package blob memory");
        let packageBackends;
        try {
            this.module.HEAPU8.set(blob, pointer);
            packageBackends = this.module._termin_web_host_set_package_blob(pointer, blob.byteLength);
            if (!packageBackends) {
                const message = this.module.UTF8ToString(this.module._termin_web_host_error());
                throw new Error(message || "native runtime package blob validation failed");
            }
        } finally {
            this.module._free(pointer);
        }
        this.packageBlobUrl = blobUrl.href;
        this.metrics.packageBytes = blob.byteLength;
        this.metrics.packageRequests = 1;
        this.metrics.packageFetchMs = performance.now() - startedAt;
        return packageBackends;
    }

    async load(packageUrl, {autoStart = true} = {}) {
        if (this.#loading) throw new Error("runtime package load is already in progress");
        // Claim the host before callbacks or a second load can enter it.
        const controller = new AbortController();
        const result = Promise.resolve().then(() => this.#load(packageUrl, autoStart, controller.signal));
        this.#loading = {controller, result};
        try {
            return await result;
        } finally {
            this.#loading = null;
        }
    }

    async #load(packageUrl, autoStart, signal) {
        this.#release();
        signal.throwIfAborted();
        this.setState(TerminWebHostState.Loading);
        const loadStartedAt = performance.now();
        this.loadStartedAt = loadStartedAt;
        this.metrics = {
            packageFetchMs: 0,
            packageBytes: 0,
            packageRequests: 0,
            packageProvider: "blob",
            graphicsInitMs: 0,
            nativeLoadMs: 0,
            startupMs: 0,
            firstFrameMs: 0,
            lastFrameMs: 0,
            averageFrameMs: 0,
            maxFrameMs: 0,
            measuredFrames: 0,
            graphicsBackend: "",
        };
        try {
            signal.throwIfAborted();
            const packageBackends = await this.loadPackageBlob(packageUrl, signal);
            signal.throwIfAborted();
            const graphicsStartedAt = performance.now();
            if (!this.headless) await this.initializeGraphics(undefined, packageBackends);
            signal.throwIfAborted();
            this.metrics.graphicsInitMs = performance.now() - graphicsStartedAt;
            const nativeLoadStartedAt = performance.now();
            const loaded = this.module.ccall(
                this.headless ? "termin_web_host_load_headless" : "termin_web_host_load",
                "number", ["string"], [""]);
            if (!loaded) {
                const message = this.module.UTF8ToString(
                    this.module._termin_web_host_error());
                throw new Error(message || "native runtime package load failed");
            }
            this.metrics.nativeLoadMs = performance.now() - nativeLoadStartedAt;
            this.metrics.startupMs = performance.now() - loadStartedAt;
            this.nativeLoaded = true;
            if (!this.headless) this.uiButtonListeners = new Map();
            this.setState(TerminWebHostState.Ready);
            this.logger?.info?.("TerminWebHost startup metrics", {...this.metrics});
            signal.throwIfAborted();
            if (autoStart) this.start();
            signal.throwIfAborted();
            return this;
        } catch (error) {
            // teardown awaits this operation and owns cleanup on cancellation.
            if (signal.aborted) throw signal.reason;
            const message = describeThrown(this.module, error);
            this.#release(TerminWebHostState.Error, message);
            this.logger?.error?.("TerminWebHost load failed:", error);
            throw new Error(message, {cause: error});
        }
    }

    async initializeGraphics(timeoutMs = 5000, packageBackends = 3) {
        let requested = this.requestedGraphicsBackend;
        if (!Object.values(TerminWebGraphicsBackend).includes(requested)) {
            throw new Error(`unknown Termin Web graphics backend '${requested}'`);
        }
        // A single-backend package cannot fall back to an absent shader family.
        if (packageBackends !== 3) {
            const only = packageBackends === 1 ? TerminWebGraphicsBackend.WebGPU : TerminWebGraphicsBackend.WebGL2;
            if (requested !== TerminWebGraphicsBackend.Auto && requested !== only) {
                throw new Error(`target_requirements.backends declares only ${only}, requested ${requested}`);
            }
            requested = only;
        }
        const environment = assertTerminWebEnvironment(globalThis);
        const canvas = this.canvas ?? globalThis.document?.querySelector?.("#termin-canvas");
        if (!canvas) throw new Error("TerminWebHost requires #termin-canvas");
        if (requested === TerminWebGraphicsBackend.Auto ||
                requested === TerminWebGraphicsBackend.WebGPU) {
            let adapter = null;
            if (environment.secureContext && environment.webGpu) {
                try {
                    adapter = await globalThis.navigator.gpu.requestAdapter();
                } catch (error) {
                    this.logger?.warn?.("Termin WebGPU adapter preflight failed", error);
                }
            }
            if (adapter) {
                requested = TerminWebGraphicsBackend.WebGPU;
            } else if (requested === TerminWebGraphicsBackend.WebGPU) {
                throw new Error("WebGPU adapter request failed (requestAdapter returned null)");
            } else {
                requested = TerminWebGraphicsBackend.WebGL2;
            }
        }
        if (requested === TerminWebGraphicsBackend.WebGL2 && !environment.webGl2) {
            throw new Error("WebGL 2 is not available in this browser");
        }
        const nativeBackend = requested === TerminWebGraphicsBackend.WebGPU ? 1 : 2;
        if (!canvas.id) {
            do {
                this.generatedCanvasId = `termin-web-canvas-${nextCanvasId++}`;
            } while (document.getElementById(this.generatedCanvasId));
            canvas.id = this.generatedCanvasId;
        }
        if (document.getElementById(canvas.id) !== canvas) {
            throw new Error("TerminWebHost requires a canvas mounted in the document with a unique id");
        }
        const initial = this.module.ccall("termin_web_host_graphics_start", "number",
            ["number", "number", "number", "string"],
            [canvas.width, canvas.height, nativeBackend, `#${CSS.escape(canvas.id)}`]);
        this.graphicsStarted = initial > 0;
        const deadline = performance.now() + timeoutMs;
        let status = initial;
        while (status === 1) {
            if (performance.now() >= deadline) {
                throw new Error(`${requested} player initialization timed out`);
            }
            await new Promise((resolve) => setTimeout(resolve, 10));
            status = this.module._termin_web_host_graphics_status();
        }
        if (status !== 2) {
            const message = this.module.UTF8ToString(
                this.module._termin_web_host_graphics_error());
            throw new Error(message || `${requested} player initialization failed`);
        }
        this.graphicsBackend = this.module._termin_web_host_graphics_backend() === 1
            ? TerminWebGraphicsBackend.WebGPU
            : TerminWebGraphicsBackend.WebGL2;
        this.metrics.graphicsBackend = this.graphicsBackend;
        if (this.statusElement) this.statusElement.dataset.graphicsBackend = this.graphicsBackend;
        this.logger?.info?.(`TerminWebHost selected ${this.graphicsBackend}`);
    }

    start() {
        if (this.state !== TerminWebHostState.Ready &&
                this.state !== TerminWebHostState.Stopped) {
            throw new Error(`cannot start runtime host from state ${this.state}`);
        }
        this.lastTimestamp = null;
        this.lastObservedFrameCount = this.frameCount();
        if (!this.headless && !this.module._termin_web_host_loop_start()) {
            this.setState(TerminWebHostState.Error, this.module.UTF8ToString(
                this.module._termin_web_host_error()));
            throw new Error(this.error || "native browser frame loop failed to start");
        }
        this.frameRequest = this.requestFrame((timestamp) => this.tick(timestamp));
        this.setState(TerminWebHostState.Running);
    }

    tick(timestamp) {
        if (this.state !== TerminWebHostState.Running) return;
        const delta = this.lastTimestamp === null
            ? 0
            : Math.min(Math.max((timestamp - this.lastTimestamp) / 1000, 0), 1);
        this.lastTimestamp = timestamp;
        try {
            if (this.graphicsStarted) {
                const graphicsStatus = this.module._termin_web_host_graphics_status();
                if (graphicsStatus !== 2) {
                    const graphicsError = this.module.UTF8ToString(
                        this.module._termin_web_host_graphics_error());
                    throw new Error(
                        graphicsError || `${this.graphicsBackend} graphics device was lost`);
                }
            }
            const frameStartedAt = performance.now();
            const previousFrameCount = this.lastObservedFrameCount;
            const nativeFrameCount = this.headless
                ? previousFrameCount + Number(Boolean(this.module._termin_web_host_tick(delta)))
                : this.frameCount();
            const advanced = nativeFrameCount > previousFrameCount;
            if (this.headless && !advanced) {
                throw new Error(this.module.UTF8ToString(
                    this.module._termin_web_host_error()) || "runtime update failed");
            }
            if (!this.headless) {
                const nativeError = this.module.UTF8ToString(
                    this.module._termin_web_host_error());
                if (nativeError) throw new Error(nativeError);
            }
            this.frameRequest = this.requestFrame((next) => this.tick(next));
            if (advanced) {
                const frameMs = this.headless
                    ? performance.now() - frameStartedAt
                    : delta * 1000;
                const measuredFrames = this.metrics.measuredFrames + 1;
                this.metrics.lastFrameMs = frameMs;
                this.metrics.averageFrameMs +=
                    (frameMs - this.metrics.averageFrameMs) / measuredFrames;
                this.metrics.maxFrameMs = Math.max(this.metrics.maxFrameMs, frameMs);
                this.metrics.measuredFrames = measuredFrames;
                if (!this.metrics.firstFrameMs) {
                    this.metrics.firstFrameMs = performance.now() - this.loadStartedAt;
                }
                this.lastObservedFrameCount = nativeFrameCount;
                this.onFrame?.({
                    frameCount: nativeFrameCount,
                    timestamp,
                    metrics: this.metrics,
                });
            }
        } catch (error) {
            this.stop();
            this.setState(
                TerminWebHostState.Error,
                describeThrown(this.module, error));
            this.logger?.error?.("TerminWebHost update failed:", error);
        }
    }

    stop() {
        if (this.frameRequest !== null) this.cancelFrame(this.frameRequest);
        if (!this.headless) this.module._termin_web_host_loop_stop();
        this.frameRequest = null;
        this.lastTimestamp = null;
        if (this.state === TerminWebHostState.Running) {
            this.setState(TerminWebHostState.Stopped);
        }
    }

    frameCount() {
        return Number(this.module._termin_web_host_frame_count());
    }

    entityCount() {
        return Number(this.module._termin_web_host_entity_count());
    }

    /** Return the nearest mesh entity UUID at a top-left framebuffer pixel, or null on a miss. */
    pickEntity(x, y) {
        if (!Number.isFinite(x) || !Number.isFinite(y)) throw new TypeError("Expected finite framebuffer coordinates");
        const pointer = this.module._termin_web_host_pick_entity(x, y);
        if (!pointer) throw new Error(this.module.UTF8ToString(this.module._termin_web_host_scene_error()) || "Scene picking failed");
        return this.module.UTF8ToString(pointer) || null;
    }

    setLightEnabled(uuid, enabled) {
        if (typeof uuid !== "string" || !uuid || typeof enabled !== "boolean") {
            throw new TypeError("Expected a light entity UUID and a boolean");
        }
        const success = this.module.ccall("termin_web_host_set_light_enabled", "number",
            ["string", "number"], [uuid, Number(enabled)]);
        if (!success) throw new Error(this.module.UTF8ToString(this.module._termin_web_host_scene_error()) || "Could not update light");
    }

    resetRigidBody(uuid) {
        if (typeof uuid !== "string" || !uuid) throw new TypeError("Expected a rigid body entity UUID");
        const success = this.module.ccall("termin_web_host_reset_rigid_body", "number", ["string"], [uuid]);
        if (!success) throw new Error(this.module.UTF8ToString(this.module._termin_web_host_scene_error()) || "Could not reset rigid body");
    }

    /** Sample the body's world-space centre-of-mass Z after each fixed physics step.
     * The initial point is at t=0. Starting another measurement replaces the previous trace. */
    recordRigidBodyHeight(uuid, maxSamples) {
        if (typeof uuid !== "string" || !uuid) throw new TypeError("Expected a rigid body entity UUID");
        // Two Float64 values per point must fit in a wasm32 allocation.
        if (!Number.isSafeInteger(maxSamples) || maxSamples < 1 ||
                maxSamples > Math.floor(0xffffffff / (2 * Float64Array.BYTES_PER_ELEMENT))) {
            throw new RangeError("Invalid rigid body height trace sample limit");
        }
        const ok = this.module.ccall("termin_web_host_record_rigid_body_height", "number",
            ["string", "number"], [uuid, maxSamples]);
        if (!ok) throw new Error(this.module.UTF8ToString(this.module._termin_web_host_height_trace_error()));
    }

    /** Return a JS-owned snapshot with times in simulation seconds and heights in world units. */
    readRigidBodyHeightTrace() {
        const module = this.module;
        const count = module._termin_web_host_read_rigid_body_height_trace(0, 0);
        if (count < 0) throw new Error(module.UTF8ToString(module._termin_web_host_height_trace_error()));
        const pointer = module._malloc(count * 2 * Float64Array.BYTES_PER_ELEMENT);
        if (!pointer) throw new Error("Could not allocate rigid body height trace buffer");
        try {
            if (module._termin_web_host_read_rigid_body_height_trace(pointer, count) < 0)
                throw new Error(module.UTF8ToString(module._termin_web_host_height_trace_error()));
            const values = new Float64Array(module.HEAPU8.buffer, pointer, count * 2).slice();
            return {times: values.subarray(0, count), heights: values.subarray(count)};
        } finally {
            module._free(pointer);
        }
    }

    #callUiWidget(operation, entityUuid, widgetName, value) {
        if (!this.uiButtonListeners) throw new Error("A rendered scene must be loaded first");
        if (typeof entityUuid !== "string" || !entityUuid || typeof widgetName !== "string" || !widgetName) {
            throw new TypeError("Expected a UI entity UUID and widget name");
        }
        const error = this.module.ccall(operation, "string",
            ["string", "string", "number"], [entityUuid, widgetName, value]);
        if (error) throw new Error(error);
    }

    setUiWidgetEnabled(entityUuid, widgetName, enabled) {
        if (typeof enabled !== "boolean") throw new TypeError("Expected a boolean for widget enabled state");
        this.#callUiWidget("termin_web_host_set_ui_widget_enabled", entityUuid, widgetName, Number(enabled));
    }

    /** Listen to a named native Button until unsubscribed or the current package is unloaded. */
    onUiButtonClick(entityUuid, widgetName, callback) {
        if (typeof callback !== "function") throw new TypeError("Expected a button click callback");
        const id = this.nextUiButtonId++;
        this.#callUiWidget("termin_web_host_bind_ui_button", entityUuid, widgetName, id);
        const listeners = this.uiButtonListeners;
        listeners.set(id, callback);
        this.module.terminUiButtonListeners = listeners;
        return () => {
            if (listeners.delete(id)) this.module._termin_web_host_unbind_ui_button(id);
        };
    }

    clearUiButtonListeners() {
        const listeners = this.uiButtonListeners;
        if (!listeners) return;
        this.uiButtonListeners = null;
        for (const id of listeners.keys()) this.module._termin_web_host_unbind_ui_button(id);
        listeners.clear();
        if (this.module.terminUiButtonListeners === listeners) delete this.module.terminUiButtonListeners;
    }

    async waitForFrames(minimum, timeoutMs = 3000) {
        const deadline = performance.now() + timeoutMs;
        while (this.frameCount() < minimum) {
            if (this.state === TerminWebHostState.Error) {
                throw new Error(this.error);
            }
            if (performance.now() >= deadline) {
                throw new Error(`runtime did not reach ${minimum} frames before timeout`);
            }
            await new Promise((resolve) => setTimeout(resolve, 10));
        }
    }

    async reload(packageUrl, options = {}) {
        return this.load(packageUrl, options);
    }

    async teardown() {
        const pending = this.#loading;
        if (pending) {
            pending.controller.abort();
            // The native graphics request cannot be interrupted. Drain it before
            // releasing the device or allowing a replacement scene to use it.
            try {
                await pending.result;
            } catch (error) {
                if (error !== pending.controller.signal.reason) throw error;
            }
        }
        this.#release();
    }

    #release(state = TerminWebHostState.Idle, error = "") {
        this.clearUiButtonListeners();
        this.stop();
        if (this.nativeLoaded || this.graphicsStarted || this.packageBlobUrl) {
            this.module._termin_web_host_unload();
        }
        if (this.generatedCanvasId && this.canvas?.id === this.generatedCanvasId) {
            this.canvas.removeAttribute("id");
        }
        this.generatedCanvasId = "";
        this.nativeLoaded = false;
        this.graphicsStarted = false;
        this.graphicsBackend = "";
        this.packageBlobUrl = "";
        if (this.state !== state || this.error !== error) this.setState(state, error);
    }
}

export function createTerminWebHost(core, options = {}) {
    return new TerminWebHost(core, options);
}
