(() => {
  const meter = document.getElementById("term-meter")
  const frame = meter.querySelector(".meter-frame")
  const photos = Array.from(frame.querySelectorAll("img"))
  const tabs = meter.querySelectorAll(".meter-tabs button")
  const picks = meter.querySelectorAll(".meter-picks button")
  const marker = meter.querySelector(".meter-mark")
  const position = meter.querySelector("#meter-position")
  const info = meter.querySelector("#meter-range")
  const cells = meter.querySelector(".meter-readout").children
  const w = 960, h = 540
  let values, x = 620, y = 200

  const clamp = value => Math.max(0, Math.min(1, value))
  function exportByte(value) {
    return Math.trunc(clamp(value) * 255)
  }
  function displayByte(value) {
    const t = clamp(value)
    return Math.round(255 * (t <= 0.0031308 ? 12.92 * t : 1.055 * t ** (1 / 2.4) - 0.055))
  }

  function measure(u, v) {
    x = Math.min(w - 1, Math.max(0, u))
    y = Math.min(h - 1, Math.max(0, v))
    marker.style.left = (x + .5) / w * 100 + "%"
    marker.style.top = (y + .5) / h * 100 + "%"
    position.textContent = x + ", " + y
    let hdr = false
    for (let c = 0; c < 3; ++c) {
      const value = values.getFloat32(((w * y + x) * 4 + c) * 4, true)
      cells[5 + c].textContent = value.toFixed(4).replace(".", ",")
      cells[5 + c].classList.toggle("meter-high", value > 1)
      cells[9 + c].textContent = exportByte(value)
      cells[13 + c].textContent = displayByte(value)
      hdr ||= value > 1
    }
    info.textContent = hdr ? "Выше 1 · часть цвета потеряна в PNG" : "Все каналы в пределах 0…1"
    for (const pick of picks) pick.setAttribute("aria-pressed", String(pick.dataset.xy === x + "," + y))
  }

  function show(n) {
    photos.forEach((image, index) => {
      image.hidden = index !== n
      image.draggable = false
      tabs[index].setAttribute("aria-pressed", String(n === index))
    })
  }

  function sample(event) {
    const box = frame.getBoundingClientRect()
    measure(Math.floor(w * (event.clientX - box.left) / box.width),
            Math.floor(h * (event.clientY - box.top) / box.height))
  }

  async function load() {
    const encoded = Uint8Array.from(atob(terminForwardSample), ch => ch.charCodeAt(0))
    const stream = new Blob([encoded]).stream().pipeThrough(new DecompressionStream("gzip"))
    const raw = await new Response(stream).arrayBuffer()
    // NumPy v1 stores the header length as a little-endian uint16 at offset 8.
    const start = 10 + new DataView(raw).getUint16(8, true)
    if (raw.byteLength !== start + w * h * 16) throw new Error("Unexpected RGBA length")
    values = new DataView(raw, start)
    meter.querySelector("a").href = URL.createObjectURL(new Blob([raw], {type: "application/octet-stream"}))
    for (const pick of picks) pick.addEventListener("click", () => measure(...pick.dataset.xy.split(",").map(Number)))
    frame.tabIndex = 0
    frame.setAttribute("role", "group")
    frame.setAttribute("aria-label", "Выбор пикселя по изображению. Стрелки перемещают точку, Shift увеличивает шаг.")
    const directions = {ArrowLeft: [-1, 0], ArrowRight: [1, 0], ArrowUp: [0, -1], ArrowDown: [0, 1]}
    frame.addEventListener("keydown", event => {
      const move = directions[event.key]
      if (!move) return
      event.preventDefault()
      const step = event.shiftKey ? 10 : 1
      measure(x + move[0] * step, y + move[1] * step)
    })
    frame.addEventListener("click", sample)
    frame.addEventListener("pointermove", e => {
      if (e.pointerType === "mouse" && e.buttons === 1) sample(e)
    })
    measure(x, y)
    marker.hidden = false
    meter.querySelector(".meter-bottom").hidden = false
  }

  show(0)
  tabs.forEach((tab, n) => tab.addEventListener("click", () => show(n)))
  meter.querySelector(".meter-tabs").hidden = false
  load().catch(error => {
    console.error("Could not load the framegraph sample", error)
    meter.querySelector(".meter-error").hidden = false
  })
})()
