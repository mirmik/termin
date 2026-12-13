(() => {
  const box = document.getElementById("termin-rotors")
  if (!box) return
  const get = id => box.querySelector("#dr-" + id)
  const text = (id, value) => { get(id).textContent = value }
  const input = get("input"), limit = get("limit"), gain = get("gain")
  const picks = box.querySelectorAll("[data-dr-input]")
  const number = (x, places = 3) => {
    const s = (+x.toFixed(places)).toString()
    return s.replace(".", ",").replace("-", "−")
  }

  // This closed form applies to two initially stationary coaxial rotors.
  // The second motor never reaches 10 N m in the displayed range.
  function sample(u, cap, k) {
    const half = .0025
    const ratio = .01 / (.01 + half * k)
    const inertia = .02 + .01 * (1 - ratio)
    const free = u / (inertia + half * 18)
    const first = Math.max(-cap, Math.min(cap, inertia * free))
    const a = first / inertia, b = -ratio * a
    const second = -half * k * b
    const command = u - half * 18 * a
    const edge = cap * (1 + half * 18 / inertia)
    return { first, second, a, b, command, edge }
  }

  function arrow(index, m) {
    const path = get("arrow" + index)
    path.removeAttribute("marker-end")
    path.removeAttribute("marker-start")
    path.style.visibility = m ? "visible" : "hidden"
    if (m) path.setAttribute(m > 0 ? "marker-end" : "marker-start", "url(#dr-arr" + index + ")")
  }

  function render() {
    const u = Number(input.value), cap = Number(limit.value), k = Number(gain.value)
    const here = sample(u, cap, k)
    const [max, span] = [sample(40, cap, k).second, Math.min(40, here.edge)]
    const scale = max <= .125 ? .2 : max <= .4 ? .5 : max <= 1.25 ? 1.5 : 4
    const x = t => 239 + 175 * t / 40
    const y = t => 274 - 84 * t / scale
    const unit = " Н·м"
    const motors = [number(here.first), number(here.second)]
    text("input-value", number(u) + unit)
    input.setAttribute("aria-valuetext", number(u) + unit)
    text("command", number(here.command, 5) + unit)
    text("cam", motors[1])
    text("desk", motors[0])
    text("m1", motors[0] + unit)
    text("m2", motors[1] + unit)
    text("a1", number(here.a))
    text("a2", number(here.b))
    text("world", number(here.a + here.b))
    text("top", number(scale))
    text("bottom", number(-scale))
    text("boundary", Math.abs(u) > here.edge ? "На пределе" : "В пределах")
    const dots = [-40, -span, span, 40].map(t => [x(t), y(sample(t, cap, k).second)])
    get("line").setAttribute("d", "M" + dots.map(d => d.join(" ")).join("L"))
    get("guide").setAttribute("d", "M" + x(u) + " 190V358")
    get("point").setAttribute("cx", x(u))
    get("point").setAttribute("cy", y(here.second))
    for (const id of ["sat-minus", "sat-plus"]) get(id).setAttribute("width", 414 - x(span))
    get("sat-plus").setAttribute("x", x(span))
    arrow(1, here.first)
    arrow(2, here.second)
    for (const b of picks) b.setAttribute("aria-pressed", Number(b.dataset.drInput) === u)
  }

  for (const control of [input, limit, gain]) control.addEventListener("input", render)
  for (const b of picks) b.addEventListener("click", () => { input.value = b.dataset.drInput; render() })
  get("reset").addEventListener("click", () => {
    input.value = input.defaultValue
    limit.value = "1.5"
    gain.value = "8"
    render()
  })
  render()
  box.hidden = false
})()
