import {
    chartChoice, chartGrid, chartInteger, chartLength, chartOptions, chartProfiles, chartResultCount,
    chartText, mountTerminChart, TerminWebChart,
} from "./termin-web-chart.mjs?v=20261222-scientific";
import {canvasPoint, normalizedWheelDelta, TerminPointerPhase} from "./termin-web-input.mjs?v=20261124-srgb1";

/** Mount an interactive tcplot chart. Give the canvas a size in CSS pixels. */
export async function createTerminChart2D(canvas, options = {}) {
    return mountTerminChart(canvas, options, RetainedChart2D);
}

function paired(x, y) {
    const count = chartLength(x, "x");
    if (chartLength(y, "y") !== count) throw new RangeError("x and y must have the same length");
    return count;
}

function exactCount(count) {
    return count <= Number.MAX_SAFE_INTEGER ? Number(count) : count;
}

function errors(values, count, label) {
    if (values === undefined) return [[], []];
    function distances(array) {
        if (typeof array === "number") return [array];
        const n = chartLength(array, label);
        if (n !== 1 && n !== count) throw new RangeError(`${label} needs one value or one per point`);
        return array;
    }
    if (values && typeof values === "object" && ("minus" in values || "plus" in values)) {
        return [distances(values.minus), distances(values.plus)];
    }
    return [distances(values), []];
}

// Each adapter validates the public call shape and specifies the native argument
// order. Binning, interpolation and contour extraction are shared with desktop.
const adapters = {
    polar(angles, radii, options = {}) {
        const count = paired(angles, radii);
        const degrees = chartChoice(options.units ?? "radians", "units", ["radians", "degrees"]);
        return {options, buffers: [angles, radii], args: (a, r) => [a, r, count, degrees]};
    },

    histogram(samples, options = {}) {
        const {counts, edges, bins, range, normalization = "count"} = options;
        const n = chartLength(samples, "samples");
        const e = edges === undefined ? 0 : chartLength(edges, "edges", 2);
        const c = counts === undefined ? 0 : chartLength(counts, "counts", 1);
        if (c && (n || e !== c + 1)) throw new RangeError("Use empty samples and counts.length + 1 edges with counts");
        if (e && (bins !== undefined || range !== undefined)) throw new RangeError("Use edges or bins and range");
        if (range !== undefined && (chartLength(range, "range") !== 2 ||
            !Number.isFinite(range[0]) || !Number.isFinite(range[1]) || range[0] >= range[1])) {
            throw new RangeError("Expected an increasing finite histogram range");
        }
        const mode = chartChoice(normalization, "normalization", ["count", "probability", "density"]);
        // tcplot holds an edge, count and height while constructing each 32-byte retained bin.
        const intervals = chartResultCount(e ? e - 1 : bins ?? 10, "bins", 3 * 8 + 32);
        return {
            options, buffers: [samples, edges ?? [], {type: BigUint64Array, data: counts ?? []}],
            args: (s, ep, cp) => [s, n, ep, e, cp, c, e ? 0 : intervals, range?.[0] ?? 0, range?.[1] ?? 0,
                range !== undefined, mode],
        };
    },

    stem(x, y, options = {}) {
        const count = paired(x, y);
        return {options, buffers: [x, y], args: (xp, yp) => [xp, yp, count]};
    },

    errorbar(x, y, options = {}) {
        const count = paired(x, y);
        const distances = [...errors(options.xError, count, "xError"), ...errors(options.yError, count, "yError")];
        return {
            options, buffers: [x, y, ...distances],
            args: (xp, yp, ...p) => [xp, yp, count, ...p.flatMap((ptr, i) => [ptr, distances[i].length])],
        };
    },

    cross_sections(x, y, z, options = {}) {
        const {columns, rows, count} = chartGrid(x, y, z, 1);
        const profiles = chartProfiles(options);
        return {
            options, buffers: [x, y, z, ...profiles.buffers],
            args: (xp, yp, zp, ip, cp) => [xp, columns, yp, rows, zp, count, ...profiles.args(ip, cp)],
        };
    },

    contour(x, y, z, options = {}) {
        const {columns, rows, count} = chartGrid(x, y, z);
        const {levels = 10} = options;
        const automatic = typeof levels === "number";
        const n = automatic ? 0 : chartLength(levels, "levels", 1);
        // Even a level with no paths needs its scalar, path vector and retained level value.
        const requested = chartResultCount(automatic ? levels : n, "levels", 32);
        return {
            options, buffers: [x, y, z, automatic ? [] : levels],
            args: (xp, yp, zp, lp) => [xp, columns, yp, rows, zp, count, lp, n, automatic ? requested : 0],
        };
    },
};

class ScientificSeries {
    #chart;
    #kind;
    #id = new Uint8Array(16);

    constructor(chart, kind, args) {
        this.#chart = chart;
        this.#kind = kind;
        this.#write(true, args);
    }

    #withId(buffers, operation) {
        if (!this.#id) throw new Error("This series has been removed");
        return this.#chart.withBuffers([{type: Uint8Array, data: this.#id}, ...buffers], operation);
    }

    #write(create, input) {
        const chart = this.#chart;
        chart.ensureLive();
        const {options, buffers, args} = adapters[this.#kind](...input);
        const {name = "", legend = Boolean(name), style, fit = chart.fitNextSeries} = options;
        if (!create && (style !== undefined || options.name !== undefined || options.legend !== undefined)) {
            throw new TypeError("setData replaces the dataset only. Use setStyle to change the series style");
        }
        const metadata = create ? chartOptions({name, legend, style}) : [];
        this.#withId([metadata, ...buffers], (id, opts, ...addresses) => {
            chart.check(chart.module[`_termin_web_chart2d_${this.#kind}`](id, opts, Boolean(fit), ...args(...addresses)));
            if (create) this.#id.set(new Uint8Array(chart.module.HEAPU8.buffer, id, this.#id.length));
        });
        chart.fitNextSeries = false;
        chart.render();
    }

    setData(...args) {
        this.#write(false, args);
    }

    setStyle(style) {
        this.#withId([chartOptions(style)], (id, pointer) => {
            this.#chart.check(this.#chart.module._termin_web_chart2d_set_style(id, pointer));
        });
        this.#chart.render();
    }

    setVisible(visible) {
        this.#withId([], id => this.#chart.check(this.#chart.module._termin_web_chart2d_set_visible(id, Boolean(visible))));
        this.#chart.render();
    }

    remove() {
        this.#withId([], id => this.#chart.check(this.#chart.module._termin_web_chart2d_remove_series(id)));
        this.#id = null;
        this.#chart.render();
    }

    /** Canvas-local CSS pixels in, native data coordinates out. */
    nearest(x, y, radius = 8) {
        if (![x, y, radius].every(Number.isFinite) || radius < 0) throw new RangeError("Invalid chart query");
        const chart = this.#chart;
        return this.#withId([], id => chart.withDoubles(11, out => {
            const scale = chart.scale;
            const found = chart.module._termin_web_chart2d_nearest(id, x * scale, y * scale, radius * scale, out);
            chart.check(found >= 0);
            if (!found) return null;
            const [index, part, valueX, valueY, xMin, xMax, yMin, yMax, coordinate, distance] =
                new Float64Array(chart.module.HEAPU8.buffer, out, 10);
            const count = new BigUint64Array(chart.module.HEAPU8.buffer, out + 80, 1)[0];
            return {index, part, x: valueX, y: valueY, xMin, xMax, yMin, yMax, coordinate,
                distance: distance / scale, count: exactCount(count)};
        }));
    }

    #read(operation, size, read) {
        const chart = this.#chart;
        return this.#withId([], id => {
            const count = operation(id, 0, 0);
            chart.check(count >= 0);
            return chart.withDoubles(size(count), out => {
                chart.check(operation(id, out, count) === count);
                return read(chart.module.HEAPU8.buffer, out, count);
            });
        });
    }

    getBins() {
        return this.#read((...args) => this.#chart.module._termin_web_chart2d_histogram_bins(...args),
            n => 4 * n, (buffer, out, n) => {
                const values = new Float64Array(buffer, out, 4 * n);
                const counts = new BigUint64Array(buffer, out, 4 * n);
                return Array.from({length: n}, (_, i) => {
                    const k = 4 * i;
                    return {left: values[k], right: values[k + 1], height: values[k + 2], count: exactCount(counts[k + 3])};
                });
            });
    }

    getLevels() {
        return this.#read((...args) => this.#chart.module._termin_web_chart2d_contour_levels(...args),
            n => n, (buffer, out, n) => new Float64Array(buffer, out, n).slice());
    }

    getProfileCount() {
        return this.#withId([], id => {
            const count = this.#chart.module._termin_web_chart2d_profile_count(id);
            this.#chart.check(count >= 0);
            return count;
        });
    }

    getProfile(index) {
        chartInteger(index, "index", 0);
        return this.#read((id, out, capacity) => this.#chart.module._termin_web_chart2d_profile(id, index, out, capacity),
            n => 1 + 2 * n, (buffer, out, n) => {
                const values = new Float64Array(buffer, out, 1 + 2 * n);
                return {coordinate: values[0], x: values.slice(1, n + 1), y: values.slice(n + 1)};
            });
    }

    setProfileStyle(index, style) {
        chartInteger(index, "index", 0);
        this.#withId([chartOptions(style)], (id, pointer) => {
            this.#chart.check(this.#chart.module._termin_web_chart2d_set_profile_style(id, index, pointer));
        });
        this.#chart.render();
    }
}

class RetainedChart2D extends TerminWebChart {
    static nativePrefix = "_termin_web_chart2d";

    initialize({title = "", xLabel = "", yLabel = "", seriesName = "Series", range, polarAxes}) {
        this.fitNextSeries = true;
        this.withBuffers([title, xLabel, yLabel, seriesName].map(chartText), (...strings) => {
            this.check(this.module._termin_web_chart2d_create(...strings, this.scale));
        });
        if (polarAxes && range) throw new TypeError("Choose Cartesian range or polarAxes");
        if (polarAxes) this.setPolarAxes(polarAxes);
        else if (range) this.setRange(range);
        else this.render();
    }

    addPolar(angles, radii, options) { return new ScientificSeries(this, "polar", [angles, radii, options]); }
    addHistogram(samples, options) { return new ScientificSeries(this, "histogram", [samples, options]); }
    addStem(x, y, options) { return new ScientificSeries(this, "stem", [x, y, options]); }
    addErrorbar(x, y, options) { return new ScientificSeries(this, "errorbar", [x, y, options]); }
    addCrossSections(x, y, z, options) { return new ScientificSeries(this, "cross_sections", [x, y, z, options]); }
    addContour(x, y, z, options) { return new ScientificSeries(this, "contour", [x, y, z, options]); }

    setAxisLabels(xLabel, yLabel) {
        this.withBuffers([chartText(xLabel), chartText(yLabel)], (x, y) => {
            this.check(this.module._termin_web_chart2d_set_axis_labels(x, y));
        });
        this.render();
    }

    getPolarAxes() {
        this.ensureLive();
        return this.withDoubles(7, pointer => {
            this.check(this.module._termin_web_chart2d_polar_axes(pointer));
            const [radialMin, radialMax, zeroAngleRad, clockwise, degrees, angularTicks, radialTicks] =
                new Float64Array(this.module.HEAPU8.buffer, pointer, 7);
            return {radialMin, radialMax, zeroAngleRad, clockwise: Boolean(clockwise),
                labelUnits: degrees ? "degrees" : "radians", angularTicks, radialTicks};
        });
    }

    setPolarAxes(axes) {
        const {radialMin, radialMax, zeroAngleRad, clockwise, labelUnits, angularTicks, radialTicks} =
            {...this.getPolarAxes(), ...axes};
        const degrees = chartChoice(labelUnits, "labelUnits", ["radians", "degrees"]);
        this.check(this.module._termin_web_chart2d_set_polar_axes(radialMin, radialMax, zeroAngleRad, Boolean(clockwise),
            degrees, chartInteger(angularTicks, "angularTicks"), chartInteger(radialTicks, "radialTicks")));
        this.fitNextSeries = false;
        this.render();
    }

    /** Replace the series. Fit its first dataset, then preserve pan and zoom unless fit is requested. */
    setData(x, y, {fit = this.fitNextSeries} = {}) {
        this.ensureLive();
        if (!x || !y || !Number.isSafeInteger(x.length) || x.length !== y.length || x.length < 0) {
            throw new TypeError("Chart x and y must be numeric arrays of the same length");
        }
        const count = x.length;
        this.withDoubles(2 * count, (pointer) => {
            if (count) {
                const values = new Float64Array(this.module.HEAPU8.buffer, pointer, count * 2);
                values.set(x);
                values.set(y, count);
            }
            this.check(this.module._termin_web_chart2d_set_data(
                pointer, pointer + count * Float64Array.BYTES_PER_ELEMENT, count, Boolean(fit && count)));
        });
        if (count) this.fitNextSeries = false;
        this.render();
    }

    setRange({xMin, xMax, yMin, yMax}) {
        this.ensureLive();
        this.check(this.module._termin_web_chart2d_set_range(xMin, xMax, yMin, yMax));
        this.fitNextSeries = false;
        this.render();
    }

    getRange() {
        this.ensureLive();
        return this.withDoubles(4, (pointer) => {
            this.check(this.module._termin_web_chart2d_range(pointer));
            const [xMin, xMax, yMin, yMax] = new Float64Array(this.module.HEAPU8.buffer, pointer, 4);
            return {xMin, xMax, yMin, yMax};
        });
    }

    resizeNative(width, height, scale) {
        this.check(this.module._termin_web_chart2d_resize(width, height, scale));
    }

    attachInput() {
        const canvas = this.canvas;
        const signal = this.events.signal;
        const panButton = 2; // tcplot uses middle-button drag; map touch and primary drags to pan too.
        let pointerId = null;
        const dispatch = (phase, event) => {
            const {x, y} = canvasPoint(canvas, event);
            return this.module._termin_web_chart2d_pointer(phase, x, y, panButton);
        };
        canvas.addEventListener("pointerdown", (event) => {
            if (pointerId !== null || (event.button !== 0 && event.button !== 1)) return;
            if (dispatch(TerminPointerPhase.Down, event)) {
                pointerId = event.pointerId;
                canvas.setPointerCapture(pointerId);
                canvas.focus({preventScroll: true});
                event.preventDefault();
            }
        }, {signal});
        canvas.addEventListener("pointermove", (event) => {
            if (pointerId === event.pointerId && dispatch(TerminPointerPhase.Move, event)) this.render();
        }, {signal});
        const endPan = (event) => {
            if (event.pointerId !== pointerId) return;
            dispatch(event.type === "pointerup" ? TerminPointerPhase.Up : TerminPointerPhase.Cancel, event);
            pointerId = null;
        };
        for (const type of ["pointerup", "pointercancel", "lostpointercapture"]) {
            canvas.addEventListener(type, endPan, {signal});
        }
        canvas.addEventListener("wheel", (event) => {
            const {x, y} = canvasPoint(canvas, event);
            const [, steps] = normalizedWheelDelta(event, canvas.clientHeight);
            if (this.module._termin_web_chart2d_wheel(x, y, steps, event.shiftKey)) {
                event.preventDefault();
                this.render();
            }
        }, {signal, passive: false});
        canvas.addEventListener("keydown", (event) => {
            if (event.ctrlKey || event.altKey || event.metaKey || pointerId !== null) return;
            const x = canvas.width / 2;
            const y = canvas.height / 2;
            let changed = false;
            if (event.key === "+" || event.key === "=" || event.key === "-") {
                changed = this.module._termin_web_chart2d_wheel(x, y, event.key === "-" ? -1 : 1, false);
            } else {
                const dx = Number(event.key === "ArrowLeft") - Number(event.key === "ArrowRight");
                const dy = Number(event.key === "ArrowUp") - Number(event.key === "ArrowDown");
                if ((!dx && !dy) || !this.module._termin_web_chart2d_pointer(TerminPointerPhase.Down, x, y, panButton)) return;
                changed = this.module._termin_web_chart2d_pointer(TerminPointerPhase.Move,
                    x + dx * canvas.width * 0.1, y + dy * canvas.height * 0.1, panButton);
                this.module._termin_web_chart2d_pointer(TerminPointerPhase.Up, x, y, panButton);
            }
            if (changed) {
                event.preventDefault();
                this.render();
            }
        }, {signal});
    }
}
