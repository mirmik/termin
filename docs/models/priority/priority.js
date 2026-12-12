(() => {
  function solve(angle, mode, cap) {
    const t = angle * Math.PI / 180
    const x = -Math.sin(t), y = angle === 90 ? 0 : Math.cos(t)
    let w
    if (mode === "firstX" || mode === "firstY") {
      const first = mode === "firstX" ? x : y
      w = 1 / (first === 0 ? x + y : first)
    } else {
      const weight = mode === "heavy" ? 3 : 1
      w = (weight * x + y) / (weight * x * x + y * y)
    }
    w = Math.max(-cap, Math.min(cap, w))
    return { x, y, w, vx: x * w, vy: y * w }
  }

  const root = document.getElementById("termin-priority")
  if (!root) return
  const get = name => root.querySelector("#joint-" + name)
  const buttons = root.querySelectorAll("button")
  const format = k => (Math.abs(k) < 0.0005 ? 0 : k).toFixed(3).replace(".", ",").replace("-", "−")
  let cap = 2

  function update() {
    const angle = +get("angle").value
    const {x, y, w, vx, vy} = solve(angle, get("mode").value, cap)
    get("degrees").textContent = angle + "°"
    get("speed").textContent = format(w) + " рад/с"
    get("x").textContent = format(vx) + " м/с"
    get("y").textContent = format(vy) + " м/с"
    for (const button of buttons) {
      button.setAttribute("aria-pressed", String(button.dataset.cap
        ? +button.dataset.cap === cap : +button.dataset.degree === angle))
    }
    const tx = 166 + 130 * y, ty = 220 + 130 * x
    const point = [tx, ty]
    const endpoint = sign => [tx + sign * 66 * cap * x, ty - sign * 66 * cap * y]
    const bar = p => "M" + [p[0] - 6 * y, p[1] - 6 * x] + "l" + [12 * y, 12 * x]
    get("sector").setAttribute("d", "M166 220H203A37 37 0 0 0 " + [166 + 37 * y, 220 + 37 * x] + "Z")
    get("arm").setAttribute("d", "M166 220L" + point)
    get("reach").setAttribute("d", "M" + endpoint(-1) + "L" + endpoint(1))
    get("edge").setAttribute("d", bar(endpoint(-1)) + bar(endpoint(1)))
    get("vectors").setAttribute("transform", "translate(" + point + ")")
    const actual = [66 * vx, -66 * vy]
    get("error").setAttribute("d", "M66 -66L" + actual)
    get("actual").setAttribute("d", "M0 0L" + actual)
    get("actual").setAttribute("marker-end", Math.abs(w) > 0.1 ? "url(#joint-get)" : "none")
    get("tip").setAttribute("stroke", Math.abs(w) > 0.1 ? "#f1f8fb" : "#7cf2cf")
  }
  for (const button of buttons) {
    button.addEventListener("click", () => {
      if (button.dataset.cap) cap = +button.dataset.cap
      else get("angle").value = button.dataset.degree
      update()
    })
  }
  get("angle").addEventListener("input", update)
  get("mode").addEventListener("change", update)
  update()
  root.hidden = false
})()
