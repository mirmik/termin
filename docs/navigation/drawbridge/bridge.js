/* global terminBridgeSamples */
(() => {
  const panel = document.getElementById("termin-bridge")
  const el = key => panel.querySelector("#bridge-" + key)
  const scene = el("scene")
  const format = point => point
    ? "(" + point.map(v => v.toFixed(2).replace(".", ",")).join("  ·  ") + ")"
    : "—"

  function draw(row) {
    scene.replaceChildren()
    const { angle, points, joined, target, closest } = row
    const a = angle * Math.PI / 180
    const l = (x, y, z = 0.1) => [x, y, z]
    const r = (x, y, z = 0.1) => [x * Math.cos(a) - z * Math.sin(a), y, x * Math.sin(a) + z * Math.cos(a)]
    const start = l(-2.5, 1)
    const end = points.at(-1)
    const edges = (f, low, high, y, z) => [f(low, y, z), f(high, y, z), f(high, 4 - y, z), f(low, 4 - y, z)]
    const outlineA = edges(l, -4, 0, 0, 0)
    const outlineB = edges(r, 0, 4, 0, 0)
    const project = ([x, y, z]) => [42 * x - 19 * y, -8 * x - 24 * y - 41 * z]
    const bounds = [...outlineA, ...outlineB, r(4.8, 3, 0)].map(project)
    const offset = (axis, center) => {
      const values = bounds.map(p => p[axis])
      return center - (Math.min(...values) + Math.max(...values)) / 2
    }
    const dx = offset(0, 226), dy = offset(1, 170)
    const pos = point => {
      const [x, y] = project(point)
      return [dx + x, dy + y]
    }
    function add(tag, attrs, text) {
      const node = document.createElementNS("http://www.w3.org/2000/svg", tag)
      for (const [k, v] of Object.entries(attrs)) node.setAttribute(k, v)
      if (text) node.textContent = text
      scene.append(node)
    }
    const polygon = (p, fill, stroke) => add("polygon", {
      points: p.map(pos).join(" "), fill, stroke, "stroke-width": 1.25, "stroke-linejoin": "round"
    })
    const line = (p, stroke, width, dash = "") => add("polyline", {
      points: p.map(pos).join(" "), stroke, "stroke-width": width, "stroke-dasharray": dash || "none",
      fill: "none", "stroke-linecap": "round", "stroke-linejoin": "round"
    })
    const dot = (p, size, fill, stroke = "#10212d") => {
      const [cx, cy] = pos(p)
      add("circle", {cx, cy, r: size, fill, stroke, "stroke-width": 1.8})
    }
    for (const outline of [outlineA, outlineB]) polygon(outline, "#263e51", "#80a5b6")
    polygon(edges(l, -3.7, -0.3, 0.3), "#225957", "#68bdab")
    polygon(edges(r, 0.3, 3.7, 0.3), "#304e71", "#79a7cf")
    for (const [f, x] of [[l, -4], [r, 0]]) {
      for (let i = 1; i < 4; ++i) {
        line([f(x + i, 0.3), f(x + i, 3.7)], "#add7e04a", 1)
        line([f(x + 0.3, i), f(x + 3.7, i)], "#add7e04a", 1)
      }
    }
    if (joined) {
      const split = -0.1 * Math.tan(a / 2)
      const ridge = [l(split, 0.3), l(split, 3.7)]
      polygon([l(-0.3, 3.7), l(-0.3, 0.3), ...ridge], "#347a77", "#67b3a5")
      polygon([r(0.3, 3.7), r(0.3, 0.3), ...ridge], "#45749a", "#78bacf")
      line(ridge, "#d5e7ee", 1.7, "4 4")
    }
    for (const [name, point] of [["A", l(-3.03, 2.98)], ["B", r(2.98, 1.0)]]) {
      const [x, y] = pos(point)
      add("text", {x, y, "text-anchor": "middle", "dominant-baseline": "central",
        "font-size": 21, "font-weight": 650, fill: "#d9eef8"}, name)
    }
    if (closest) line([closest, target], "#ffca81", 1.75, "3 4")
    if (points.length) {
      line(points, "#12202b", 6.4)
      line(points, "#88edcf", 3.3)
      for (const p of points.slice(1, -1)) dot(p, 3.5, "#a2f3da")
    }
    dot(start, 6, "#132a34", "#88edcf")
    if (closest) dot(closest, 7.5, "none", "#e5ebf5")
    if (end) dot(end, 5.4, "#88edcf")
    const [tx, ty] = pos(target)
    add("path", {d: "M0 -12L10 0L0 12L-10 0Z", transform: "translate(" + tx + " " + ty + ")",
      fill: "none", stroke: "#ffcd84", "stroke-width": 2.5})
  }

  function update() {
    const row = terminBridgeSamples.find(s => s.angle === +el("angle").value &&
      s.x === +el("x").value && s.joined === el("joined").checked)
    el("degrees").textContent = row.angle + "°"
    el("result").textContent = !row.success ? "Нет опоры для цели" : row.partial ? "Путь до края A" : "Полный путь"
    el("status").textContent = "success=" + row.success + "  partial=" + row.partial
    el("segments").textContent = "Опоры участков   " + (row.owners.split("").join(" → ") || "—")
    el("target").textContent = format(row.target)
    el("closest").textContent = format(row.closest)
    el("end").textContent = format(row.points.at(-1))
    draw(row)
  }

  for (const key of ["angle", "joined", "x"]) el(key).addEventListener("input", update)
  update()
  panel.hidden = false
})()
