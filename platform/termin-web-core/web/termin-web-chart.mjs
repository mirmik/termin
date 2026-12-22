import {createTerminCore, webAssetUrl} from "./termin-web-core.mjs?v=20261222-scientific";
import {createTerminWebHost} from "./termin-web-host.mjs?v=20261124-srgb1";

const mounted = new WeakSet();

// This Emscripten target uses the default 2 GiB heap limit, with signed byte offsets.
const maxBytes = 0x7fffffff;
const encoder = new TextEncoder();

export function chartLength(values, label, min = 0, bytes = Float64Array.BYTES_PER_ELEMENT) {
    if ((!Array.isArray(values) && !ArrayBuffer.isView(values)) ||
        !Number.isSafeInteger(values.length) || values.length < min) {
        throw new TypeError(`${label} must be a numeric array with at least ${min} elements`);
    }
    if (values.length > maxBytes / bytes) throw new RangeError(`${label} exceeds Wasm memory`);
    return values.length;
}

export function chartGrid(x, y, z, min = 2) {
    const columns = chartLength(x, "x", min);
    const rows = chartLength(y, "y", min);
    const count = columns * rows;
    if (!Number.isSafeInteger(count) || count > maxBytes / 8 || chartLength(z, "z") !== count) {
        throw new RangeError("A grid needs x.length * y.length heights in row-major order");
    }
    return {columns, rows, count};
}

export function chartInteger(value, label, min = 1, max = 0xffffffff) {
    if (!Number.isSafeInteger(value) || value < min || value > max) {
        throw new RangeError(`${label} must be an integer from ${min} to ${max}`);
    }
    return value;
}

export function chartResultCount(value, label, bytesPerEntry) {
    return chartInteger(value, label, 1, Math.floor(maxBytes / bytesPerEntry));
}

export function chartChoice(value, label, choices) {
    const index = choices.indexOf(value);
    if (index < 0) throw new TypeError(`${label} must be one of ${choices.join(", ")}`);
    return index;
}

export function chartText(text) {
    if (typeof text !== "string" || text.includes("\0")) throw new TypeError("Expected a text label without NUL");
    return {type: Uint8Array, data: encoder.encode(text + "\0")};
}

// Only small named options travel as UTF-8. Data arrays go straight into the Wasm heap.
export function chartOptions(options) {
    if (!options || typeof options !== "object" || Array.isArray(options)) {
        throw new TypeError("Expected chart options");
    }
    return chartText(JSON.stringify(options));
}

export function chartProfiles({axis = "x", step = 1, indices, coordinates}) {
    const direction = chartChoice(axis, "axis", ["x", "y"]);
    chartInteger(step, "step");
    if ((indices !== undefined && coordinates !== undefined) ||
        (step !== 1 && (indices !== undefined || coordinates !== undefined))) {
        throw new RangeError("Select profiles by step, indices or coordinates");
    }
    if (indices !== undefined) {
        chartLength(indices, "indices", 1);
        for (const index of indices) chartInteger(index, "index", 0);
    }
    if (coordinates !== undefined) chartLength(coordinates, "coordinates", 1);
    return {
        buffers: [{type: Uint32Array, data: indices ?? []}, coordinates ?? []],
        args: (i, c) => [direction, step, i, indices?.length ?? 0, c, coordinates?.length ?? 0],
    };
}

function viewport(canvas) {
    const rect = canvas.getBoundingClientRect();
    const scale = window.devicePixelRatio || 1;
    return {
        width: Math.max(1, Math.round(rect.width * scale)),
        height: Math.max(1, Math.round(rect.height * scale)),
        scale,
    };
}

async function releaseChartHost(core, host) {
    try {
        await host?.teardown();
    } finally {
        core?.shutdown();
    }
}

export async function mountTerminChart(canvas, options, ChartType) {
    if (!(canvas instanceof HTMLCanvasElement) || canvas.getRootNode() !== document) {
        throw new TypeError(`${ChartType.name} requires a canvas mounted in the document`);
    }
    if (mounted.has(canvas)) throw new Error("This canvas already has a Termin chart");
    mounted.add(canvas);
    let core;
    let host;
    let chart;
    try {
        const initial = viewport(canvas);
        canvas.width = initial.width;
        canvas.height = initial.height;
        core = await createTerminCore();
        host = createTerminWebHost(core, {canvas, graphicsBackend: options.backend ?? "auto"});
        await host.initializeGraphics();
        await host.loadPackageBlob(options.packageUrl ?? webAssetUrl("graphics.trpkg"));
        chart = new ChartType(canvas, core, host, initial.scale);
        chart.initialize(options);
        chart.attachInput();
        chart.observeSize();
        return chart;
    } catch (error) {
        if (chart) await chart.dispose();
        else {
            try {
                await releaseChartHost(core, host);
            } finally {
                mounted.delete(canvas);
            }
        }
        throw error;
    }
}

export class TerminWebChart {
    constructor(canvas, core, host, scale) {
        this.canvas = canvas;
        this.core = core;
        this.host = host;
        this.module = core.module;
        this.backend = host.graphicsBackend;
        this.scale = scale;
        this.disposed = false;
        this.events = new AbortController();
        this.resizeObserver = null;
        this.previousTouchAction = canvas.style.touchAction;
        this.addedTabIndex = !canvas.hasAttribute("tabindex");
        canvas.style.touchAction = "none";
        if (this.addedTabIndex) canvas.tabIndex = 0;
    }

    check(success) {
        if (!success) {
            const pointer = this.module[`${this.constructor.nativePrefix}_error`]();
            throw new Error(this.module.UTF8ToString(pointer) || `Native ${this.constructor.name} operation failed`);
        }
    }

    ensureLive() {
        if (this.disposed) throw new Error("This Termin chart has been disposed");
    }

    render() {
        this.ensureLive();
        this.check(this.module[`${this.constructor.nativePrefix}_render`]());
    }

    withDoubles(count, operation) {
        const bytes = count * Float64Array.BYTES_PER_ELEMENT;
        if (!Number.isSafeInteger(count) || count < 0 || bytes > maxBytes) {
            throw new RangeError("Chart data exceeds Wasm memory");
        }
        const pointer = bytes ? this.module._malloc(bytes) : 0;
        if (bytes && !pointer) throw new Error("Failed to allocate chart data in Wasm");
        try {
            return operation(pointer);
        } finally {
            if (pointer) this.module._free(pointer);
        }
    }

    // One temporary allocation, aligned for every view. A native call can grow memory,
    // so callers use the offsets to construct fresh output views after it returns.
    withBuffers(buffers, operation) {
        this.ensureLive();
        let slots = 0;
        const parts = buffers.map(buffer => {
            const {type = Float64Array, data = buffer} = buffer;
            const length = chartLength(data, "Chart data", 0, type.BYTES_PER_ELEMENT);
            const offset = slots * 8;
            slots += Math.ceil(length * type.BYTES_PER_ELEMENT / 8);
            return {type, data, length, offset};
        });
        return this.withDoubles(slots, base => {
            const addresses = parts.map(({type, data, length, offset}) => {
                if (!length) return 0;
                const address = base + offset;
                const view = new type(this.module.HEAPU8.buffer, address, length);
                if (type === BigUint64Array && !(data instanceof BigUint64Array)) {
                    for (let i = 0; i < length; ++i) {
                        const value = data[i];
                        if ((typeof value !== "bigint" && !Number.isSafeInteger(value)) ||
                            value < 0 || value > 0xffffffffffffffffn) {
                            throw new RangeError("Histogram counts must be unsigned 64-bit integers");
                        }
                        view[i] = BigInt(value);
                    }
                } else if (type === Float64Array && Array.isArray(data)) {
                    for (let i = 0; i < length; ++i) {
                        const value = data[i];
                        if (typeof value !== "number") throw new TypeError("Expected numeric chart data");
                        view[i] = value;
                    }
                } else {
                    view.set(data);
                }
                return address;
            });
            return operation(...addresses);
        });
    }

    resize() {
        this.ensureLive();
        const {width, height, scale} = viewport(this.canvas);
        if (width === this.canvas.width && height === this.canvas.height && scale === this.scale) return;
        this.canvas.width = width;
        this.canvas.height = height;
        this.resizeNative(width, height, scale);
        this.scale = scale;
        this.render();
    }

    observeSize() {
        this.resizeObserver = new ResizeObserver(() => this.resize());
        this.resizeObserver.observe(this.canvas);
        window.addEventListener("resize", () => this.resize(), {signal: this.events.signal});
    }

    dispose() {
        this.disposal ??= this.#release();
        return this.disposal;
    }

    async #release() {
        this.disposed = true;
        this.resizeObserver?.disconnect();
        this.events.abort();
        this.canvas.style.touchAction = this.previousTouchAction;
        if (this.addedTabIndex) this.canvas.removeAttribute("tabindex");
        try {
            try {
                this.check(this.module[`${this.constructor.nativePrefix}_destroy`]());
            } finally {
                await releaseChartHost(this.core, this.host);
            }
        } finally {
            mounted.delete(this.canvas);
            this.host = null;
            this.core = null;
            this.module = null;
        }
    }
}
