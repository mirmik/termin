(async () => {
  const box = document.getElementById("port-band")
  const notice = box.querySelector(".hb-status")
  const section = box.querySelector(".hb-interactive")
  const width = 960, height = 540, size = width * height
  const scene = box.querySelector(".hb-frame canvas")
  const paint = scene.getContext("2d", {alpha: false})
  const cursor = box.querySelector(".hb-aim")
  const positions = box.querySelector(".hb-coords")
  const name = box.querySelector(".hb-entity")
  const zooms = [...box.querySelectorAll(".hb-zoom")]
  const switches = [...box.querySelectorAll(".hb-mode button")]
  const presets = [...box.querySelectorAll(".hb-points button")]
  const pair = box.querySelector(".hb-pair")
  const threshold = box.querySelector(".hb-threshold")
  const count = box.querySelector(".hb-count")
  let x = 451, y = 210, mode = 0

  try {
    const bytes = Uint8Array.from(atob(terminHarborSamples.rgb), ch => ch.charCodeAt(0))
    const stream = new Blob([bytes]).stream().pipeThrough(new DecompressionStream("gzip"))
    const rgb = new Uint8Array(await new Response(stream).arrayBuffer())
    if (rgb.length !== 4 * size * 3 || terminHarborSamples.rows.length !== height)
      throw Error("Unexpected size for the Port recordings")
    const frames = zooms.map((_, n) => {
      const area = new ImageData(width, height)
      const buffer = area.data
      for (let i = 0, j = n * size * 3; i < buffer.length; i += 4) {
        buffer[i] = rgb[j++]
        buffer[i+1] = rgb[j++]
        buffer[i+2] = rgb[j++]
        buffer[i+3] = 255
      }
      return area
    })
    const chart = new ImageData(width, height)
    const maxDiff = new Uint8Array(size)
    const nice = n => new Intl.NumberFormat("ru-RU").format(n)
    const clamp = (n, extent) => Math.max(0, Math.min(n, extent - 1))

    function sample() {
      const offset = (y * width + x) * 4
      const hit = terminHarborSamples.rows[y].find(([a, b]) => a <= x && x < b)
      name.textContent = hit ? hit[2] : "нет меша"
      positions.textContent = "x " + x + "   y " + y
      cursor.style.left = (x + .5) * 100 / width + "%"
      cursor.style.top = (y + .5) * 100 / height + "%"
      for (const [i, zoom] of zooms.entries()) {
        const panel = zoom.querySelector("canvas")
        const ctx = panel.getContext("2d")
        ctx.clearRect(0, 0, panel.width, panel.height)
        ctx.putImageData(frames[i], (panel.width >> 1) - x, (panel.height >> 1) - y)
        const codes = frames[i].data.slice(offset, offset + 3)
        zoom.querySelector("output").textContent = codes.join(" · ")
        zoom.style.setProperty("--hb-color", "rgb(" + codes.join(", ") + ")")
      }
      for (const button of presets) {
        const pressed = +button.dataset.x === x && +button.dataset.y === y
        button.setAttribute("aria-pressed", String(pressed))
      }
      const value = maxDiff[y * width + x]
      box.querySelector(".hb-value").textContent = "Здесь Δ = " + value
      scene.setAttribute("aria-label", "Пиксель " + x + ", " + y + ". Луч: " + name.textContent +
        ". Перемещение стрелками, с Shift шаг в 10 пикселей.")
    }

    function measure() {
      const [ia, ib] = pair.value.split(",").map(Number)
      const a = frames[ia].data, b = frames[ib].data
      const level = Number(threshold.value)
      let total = 0
      for (let i = 0, j = 0; i < size; i++, j += 4) {
        const d = Math.max(Math.abs(a[j] - b[j]), Math.abs(a[j+1] - b[j+1]), Math.abs(a[j+2] - b[j+2]))
        maxDiff[i] = d
        const lit = d > level
        if (lit) ++total
        const q = Math.round((a[j] + a[j+1] + a[j+2]) / 13)
        chart.data[j] = lit ? 255 : 7 + q
        chart.data[j+1] = lit ? 201 : 21 + q
        chart.data[j+2] = lit ? 58 : 40 + q
        chart.data[j+3] = 255
      }
      count.textContent = nice(total) + " из " + nice(size)
    }

    function draw(index) {
      mode = index
      paint.putImageData(mode === 4 ? chart : frames[mode], 0, 0)
      for (const [i, button] of switches.entries()) button.setAttribute("aria-pressed", String(i === mode))
      sample()
    }

    function locate(u, v) {
      x = clamp(u, width)
      y = clamp(v, height)
      sample()
    }
    for (const [i, button] of switches.entries()) button.addEventListener("click", () => draw(i))
    presets.forEach(button => button.addEventListener("click", () => locate(+button.dataset.x, +button.dataset.y)))
    for (const field of [pair, threshold]) field.addEventListener("change", () => {measure(); draw(4)})
    scene.addEventListener("click", event => {
      const bounds = scene.getBoundingClientRect()
      locate(Math.floor((event.clientX - bounds.left) * width / bounds.width),
             Math.floor((event.clientY - bounds.top) * height / bounds.height))
    })
    for (const zoom of zooms) {
      const panel = zoom.querySelector("canvas")
      panel.addEventListener("click", event => {
        const r = panel.getBoundingClientRect()
        locate(x + Math.floor((event.clientX - r.left) * panel.width / r.width) - (panel.width >> 1),
               y + Math.floor((event.clientY - r.top) * panel.height / r.height) - (panel.height >> 1))
      })
    }
    scene.addEventListener("keydown", event => {
      const delta = event.shiftKey ? 10 : 1
      if (event.key === "ArrowLeft") locate(x - delta, y)
      else if (event.key === "ArrowRight") locate(x + delta, y)
      else if (event.key === "ArrowUp") locate(x, y - delta)
      else if (event.key === "ArrowDown") locate(x, y + delta)
      else if (event.key === "Home") locate(451, 210)
      else return
      event.preventDefault()
    })
    measure()
    draw(0)
    section.hidden = false
    notice.hidden = true
    box.querySelector(".hb-fallback").hidden = true
  } catch (error) {
    console.error("Port pixel comparison failed", error)
    notice.textContent = "Не удалось прочитать записи. Ниже приведены измерения на границе ленты."
  }
})()
