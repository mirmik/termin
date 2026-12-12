(() => {
  const root = document.getElementById("termin-plane")
  if (!root) return
  const get = name => root.querySelector("#plane-" + name)
  const buttons = root.querySelectorAll("button")
  const format = (n, precision) => n.toFixed(precision).replace(".", ",").replace("-", "−")

  function update() {
    const k = +get("k").value
    // Coordinates of the intersection are proportional to (-2, -k, -k).
    const x = k === 0 ? null : 2 / k
    const inside = x !== null && Math.abs(x) <= 6
    const direction = Math.sign(k)
    get("value").textContent = format(k, 3)
    get("inverse").textContent = format(k / 2, 4)
    get("x").textContent = x === null ? "—" : format(x, 2)
    get("state").textContent = inside ? "На листе" : k === 0
      ? "Прямые параллельны" : k > 0 ? "Правее листа" : "Левее листа"
    get("line").setAttribute("d", "M30 " + (95 - 186 * k) + "L402 " + (95 + 186 * k))
    get("cross").setAttribute("cx", inside ? 216 + 31 * x : -20)
    const edge = 216 + direction * 184
    get("arrow").setAttribute("d", inside || k === 0 ? "" :
      "M" + (edge - direction * 11) + " 146L" + edge + " 157l" + (-direction * 11) + " 11")
    get("ratio").setAttribute("cx", 216 + 186 * k)
    for (const button of buttons) {
      button.setAttribute("aria-pressed", String(+button.dataset.k === k))
    }
  }

  for (const button of buttons) {
    button.addEventListener("click", () => {
      get("k").value = button.dataset.k
      update()
    })
  }
  get("k").addEventListener("input", update)
  update()
  root.hidden = false
})()
