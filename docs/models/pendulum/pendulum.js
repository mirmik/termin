(() => {
  const panel = document.getElementById("termin-pendulum")
  if (!panel || !panel.recordings) return
  const get = name => panel.querySelector("#pend-" + name)
  const slider = get("frame")
  const buttons = panel.querySelectorAll("button[data-second]")
  const framesPerSecond = 25
  const last = panel.recordings[100].length - 1
  const length = 3
  const format = (v, places) => v.toFixed(places).replace(".", ",").replace("-", "−")
  const position = ([x, z]) => [224 + 34 * x, 94 - 34 * z]
  const anchor = [0, 0]
  const rates = {100: "10 мс", 200: "5 мс", 400: "2,5 мс"}
  const curve = (i, separation) => [23 + 402 * i / last, 411 - 6 * separation]

  function sample([u, v, change]) {
    const a = u / 1e6, b = (u + v) / 1e6
    const pin = [-length * Math.sin(a), -length * Math.cos(a)]
    const tip = [pin[0] - length * Math.sin(b), pin[1] - length * Math.cos(b)]
    return {pin, tip, change}
  }
  const recordings = {}
  for (const hz of [100, 200, 400]) recordings[hz] = panel.recordings[hz].map(sample)
  let first, second, separation, timer = null

  function draw(series, name, i) {
    const {pin, tip, change} = series[i]
    const path = [anchor, pin, tip].map(position)
    get(name + "-rod").setAttribute("d", "M" + path.join("L"))
    get(name + "-joint").setAttribute("transform", "translate(" + path[1] + ")")
    get(name + "-end").setAttribute("transform", "translate(" + path[2] + ")")
    const trace = series.slice(Math.max(0, i - 16), i + 1).map(p => position(p.tip))
    get(name + "-tail").setAttribute("points", trace.join(" "))
    get(name + "-energy").textContent = (change > 0 ? "+" : "") + format(change / 1000, 3) + " мДж"
  }

  function show() {
    const i = +slider.value
    draw(first, "a", i)
    draw(second, "b", i)
    const gap = separation[i]
    const [x, y] = curve(i, gap)
    get("cursor").setAttribute("d", "M" + x + " 343V411")
    get("spot").setAttribute("transform", "translate(" + x + " " + y + ")")
    get("ruler").setAttribute("d", "M" + position(first[i].tip) + "L" + position(second[i].tip))
    get("distance").textContent = gap < 0.1 ? format(gap * 1000, 2) + " мм" : format(gap, 3) + " м"
    const time = format(i / framesPerSecond, 2) + " с"
    get("time").textContent = time
    slider.setAttribute("aria-valuetext", time)
    for (const button of buttons) {
      button.setAttribute("aria-pressed", String(+button.dataset.second * framesPerSecond === i))
    }
  }

  function compare() {
    const [p, q] = get("pair").value.split("-")
    first = recordings[p]
    second = recordings[q]
    get("a-step").textContent = rates[p]
    get("b-step").textContent = rates[q]
    separation = first.map(({tip}, i) =>
      Math.hypot(tip[0] - second[i].tip[0], tip[1] - second[i].tip[1]))
    get("graph").setAttribute("points", separation.map((gap, i) => curve(i, gap).join(",")).join(" "))
    show()
  }

  function pause() {
    clearInterval(timer)
    timer = null
    get("play").textContent = "Пуск"
    get("numbers").setAttribute("aria-live", "polite")
  }

  get("play").addEventListener("click", () => {
    if (timer !== null) {
      pause()
      return
    }
    get("numbers").setAttribute("aria-live", "off")
    get("play").textContent = "Пауза"
    if (+slider.value === last) slider.value = 0
    show()
    timer = setInterval(() => {
      slider.value = +slider.value + 1
      show()
      if (+slider.value >= last) pause()
    }, 1000 / framesPerSecond)
  })
  for (const button of buttons) {
    button.addEventListener("click", () => {
      pause()
      slider.value = +button.dataset.second * framesPerSecond
      show()
    })
  }
  slider.max = last
  slider.addEventListener("input", () => { pause(); show() })
  get("pair").addEventListener("change", compare)
  document.addEventListener("visibilitychange", () => { if (document.hidden) pause() })
  compare()
  panel.hidden = false
})()
