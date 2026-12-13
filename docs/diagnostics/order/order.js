(() => {
  const box = document.getElementById("termin-order")
  if (!box || !window.terminOrderData) return
  const get = name => box.querySelector("#so-" + name)
  const write = (name, value) => { get(name).textContent = value }
  const index = get("index")
  const step = (a, b) => ((b - a + 384) % 256) - 128
  const ms = (seconds, precision = 2) => (seconds * 1000).toFixed(precision).replace(".", ",") + " мс"
  const buttons = name => box.querySelectorAll("[data-" + name + "]")
  let mode = "vsync", stride = 1, rows = [], visible, edge
  const draw = (id, row) => {
    const canvas = get(id)
    canvas.setAttribute("aria-label", "Верхний ряд " + row.top + ", нижний " + row.bottom + ", черта с x = " + row.left)
    const c = canvas.getContext("2d")
    c.fillStyle = "#020a12"
    c.fillRect(0, 0, 800, 400)
    c.fillStyle = "#b5bec4"
    c.fillRect(0, 0, 800, 20)
    c.fillRect(0, 380, 800, 20)
    c.fillStyle = "white"
    for (let bit = 0; bit < 8; ++bit) {
      if (row.top & (1 << bit)) c.fillRect(40 + 90 * bit, 40, 70, 70)
      if (row.bottom & (1 << bit)) c.fillRect(40 + 90 * bit, 130, 70, 70)
    }
    c.fillRect(row.left, 230, row.width, 130)
  }
  function show(n) {
    const last = visible.length - 1
    n = Math.min(last, Math.max(1, n))
    index.value = n
    const a = visible[n - 1], b = visible[n]
    const change = step(a.top, b.top)
    draw("before", a)
    draw("after", b)
    write("first", "№ " + a.id)
    write("second", "№ " + b.id)
    write("previous", a.top)
    write("current", b.top)
    write("t0", ms(a.begin) + " · x = " + a.left)
    write("t1", ms(b.begin) + " · x = " + b.left)
    write("difference", change === 0 ? "Повтор" : "Шаг " + (change > 0 ? "+" : "") + change)
    write("interval", "Между чтениями " + ms(b.begin - a.begin))
    get("prev").disabled = n === 1
    get("next").disabled = n === last
    const ruler = get("ruler")
    const first = Math.max(0, Math.min(last - 6, n - 3))
    for (let j = 0; j < 7; ++j) {
      const i = first + j, item = visible[i], button = ruler.children[j]
      button.textContent = item.top
      button.title = "Снимок № " + item.id
      button.setAttribute("aria-label", button.title + ", код " + item.top)
      button.setAttribute("aria-pressed", i === n ? "true" : "false")
      button.classList.toggle("so-from", i === n - 1)
      button.disabled = i === 0
      button.onclick = () => show(i)
    }
  }
  function selectStride(next, keep = true) {
    const at = Number(index.value) * stride
    stride = next
    visible = rows.filter(r => r.id % stride === 0)
    edge = visible.findIndex((r, i) => i > 0 && r.top < visible[i - 1].top)
    const counts = new Map()
    for (let i = 1; i < visible.length; ++i) {
      const d = step(visible[i - 1].top, visible[i].top)
      counts.set(d, (counts.get(d) || 0) + 1)
    }
    index.max = visible.length - 1
    const tally = [...counts].sort(([a],[b]) => a - b).map(([d, count]) =>
      (d === 0 ? "повторов" : "с шагом " + (d > 0 ? "+" : "") + d) + " — " + count)
    write("counts", "Снимков " + visible.length + " · " + tally.join(" · "))
    for (const b of buttons("step")) b.setAttribute("aria-pressed", String(+b.dataset.step === stride))
    show(keep ? Math.round(at / stride) : edge)
  }
  function download(name, data) {
    const a = get(name)
    if (a.href) URL.revokeObjectURL(a.href)
    a.href = URL.createObjectURL(new Blob([data], {type: "text/csv;charset=utf-8"}))
    a.download = "termin-" + mode + "-" + name + ".csv"
  }
  function selectMode(next, keep = true) {
    mode = next
    const data = window.terminOrderData[mode]
    rows = data.seen.trim().split(/\r?\n/).slice(1).map((line, id) => {
      const [begin, end, top, bottom, left, width] = line.split(",").map(Number)
      return {id, begin, end, top, bottom, left, width}
    })
    for (const b of buttons("mode")) b.setAttribute("aria-pressed", String(b.dataset.mode === mode))
    download("window", data.seen)
    download("sender", data.sent)
    selectStride(stride, keep)
  }
  for (let i = 0; i < 7; ++i) {
    const button = document.createElement("button")
    button.type = "button"
    get("ruler").append(button)
  }
  for (const b of buttons("step")) b.onclick = () => selectStride(+b.dataset.step)
  for (const b of buttons("mode")) b.onclick = () => selectMode(b.dataset.mode)
  get("start").onclick = () => show(1)
  get("end").onclick = () => show(visible.length - 1)
  get("edge").onclick = () => show(edge)
  get("prev").onclick = () => show(+index.value - 1)
  get("next").onclick = () => show(+index.value + 1)
  index.oninput = () => show(+index.value)
  selectMode(mode, false)
  box.hidden = false
})()
