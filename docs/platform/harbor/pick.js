// Sample the centres of consecutive framebuffer pixels in a paused Viewer.
// In the browser console, call pickRows(__terminViewer.host, y, y + 1, 960).
function pickRows(host, first, end, width) {
    const rows = [];
    for (let y = first; y < end; ++y) {
        const spans = [];
        let start = 0, last = null;
        for (let x = 0; x < width; ++x) {
            const id = host.pickEntity(x + 0.5, y + 0.5);
            if (id === last) continue;
            if (last !== null) spans.push([start, x, last]);
            start = x;
            last = id;
        }
        if (last !== null) spans.push([start, width, last]);
        rows.push(spans);
    }
    return rows;
}
