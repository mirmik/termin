(() => {
  // A single translating mass of 1 kg, N = 1 N·s, mu = 0.5.
  // The admissible impulse closest to the requested point minimizes
  // the remaining kinetic energy in this two-dimensional example.
  function project(sides, degrees, speed) {
    const radius = 0.5
    const a = degrees * Math.PI / 180
    const point = [speed * Math.cos(a), speed * Math.sin(a)]
    const sector = 2 * Math.PI / sides
    const vertices = Array.from({length: sides}, (_, i) =>
      [radius * Math.cos(i * sector), radius * Math.sin(i * sector)])
    const axis = sector * (Math.floor(a / sector) + 0.5)
    const normal = [Math.cos(axis), Math.sin(axis)]
    const along = [-normal[1], normal[0]]
    const dot = v => point[0] * v[0] + point[1] * v[1]
    const height = radius * Math.cos(sector / 2)
    const half = radius * Math.sin(sector / 2)
    const offset = Math.max(-half, Math.min(half, dot(along)))
    const impulse = dot(normal) <= height ? point :
      normal.map((v, i) => height * v + offset * along[i])
    const slip = Math.hypot(point[0] - impulse[0], point[1] - impulse[1])
    return {vertices, point, impulse, slip}
  }

  const root = document.getElementById("termin-disk")
  if (!root) return
  const get = name => root.querySelector("#disk-" + name)
  const buttons = root.querySelectorAll("button")
  const format = (v, digits = 3) => v.toFixed(digits).replace(".", ",")
  const pos = ([x, y]) => [188 + 330 * x, 246 - 330 * y]
  let sides = 6

  function update() {
    const degrees = +get("angle").value
    const speed = +get("speed").value / 100
    const {vertices, point, impulse, slip} = project(sides, degrees, speed)
    get("degrees").textContent = degrees + "°"
    get("incoming").textContent = format(speed, 2) + " м/с"
    get("impulse").textContent = format(Math.hypot(...impulse)) + " Н·с"
    get("slip").textContent = format(slip, 4) + " м/с"
    get("regime").textContent = slip > 1e-8 ? "Скольжение" : "Остановка"
    get("region").setAttribute("points", vertices.map(pos).join(" "))
    get("aim").setAttribute("d", "M188 246L" + pos(point))
    get("short").setAttribute("d", "M" + pos(point) + "L" + pos(impulse))
    get("want").setAttribute("transform", "translate(" + pos(point) + ")")
    get("have").setAttribute("transform", "translate(" + pos(impulse) + ")")
    for (const button of buttons) {
      button.setAttribute("aria-pressed", String(button.dataset.sides
        ? +button.dataset.sides === sides : +button.dataset.angle === degrees))
    }
  }
  for (const button of buttons) {
    button.addEventListener("click", () => {
      if (button.dataset.sides) sides = +button.dataset.sides
      else get("angle").value = button.dataset.angle
      update()
    })
  }
  get("angle").addEventListener("input", update)
  get("speed").addEventListener("input", update)
  update()
  root.hidden = false
})()
