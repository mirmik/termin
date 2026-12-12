(() => {
  const box = document.getElementById("xr-pair")
  const frame = box.querySelector(".xr-images")
  const eyes = frame.querySelectorAll("img")
  const buttons = box.querySelectorAll("button")
  const selector = box.querySelector("select")
  const ring = frame.querySelector(".xr-ring")
  const arrow = frame.querySelector(".xr-arrow")
  const fields = box.querySelectorAll(".xr-values b")
  // The actual view and projection matrices for the same two-layer frame.
  // Continuous pixel coordinates from the upper left. Both eyes share y.
  const points = [
    { name: "Зелёный брусок", x: [532.933572, 485.558366], y: 741.139431 },
    { name: "Красный кубик", x: [179.31637, 135.796384], y: 748.111474 },
    { name: "Синий брусок", x: [819.202645, 778.203662], y: 735.16481 },
    { name: "Верх панели", x: [311.216842, 294.417273], y: 161.499839 },
    { name: "Низ панели", x: [636.692945, 622.508576], y: 396.024178 },
    { name: "Голубая стойка", x: [155.242899, 146.178592], y: 524.361539 },
    { name: "Пурпурная стойка", x: [753.879704, 746.443004], y: 481.572926 },
  ]
  if (eyes.length !== 2) return
  const format = (n, digits) => n.toFixed(digits).replace(".", ",")
  const where = p => (100 * p / 960) + "%"
  let eye = 0

  function update() {
    const point = points[selector.selectedIndex]
    eyes.forEach((photo, i) => { photo.hidden = i !== eye })
    buttons.forEach((button, i) => button.setAttribute("aria-pressed", String(i === eye)))
    ring.style.left = where(point.x[eye])
    ring.style.top = where(point.y)
    const shift = point.x[0] - point.x[1]
    arrow.style.left = where(point.x[1])
    arrow.style.width = where(shift)
    arrow.style.top = "calc(" + where(point.y) + " - 1.15em)"
    fields[0].textContent = format(point.x[0], 2)
    fields[1].textContent = format(point.x[1], 2)
    fields[2].textContent = format(shift, 2) + " пкс"
    fields[3].textContent = format(480 * .064 / shift, 3) + " м"
    frame.setAttribute("aria-label", point.name + ", " + buttons[eye].textContent.toLowerCase() +
      ". Стрелки вправо и влево меняют глаз, вверх и вниз выбирают точку.")
  }
  for (const point of points) selector.add(new Option(point.name))
  selector.addEventListener("change", update)
  buttons.forEach((button, i) => button.addEventListener("click", () => { eye = i; update() }))
  frame.addEventListener("click", event => {
    const r = frame.getBoundingClientRect()
    const x = (event.clientX - r.left) * 960 / r.width
    const y = (event.clientY - r.top) * 960 / r.height
    const distances = points.map(p => Math.hypot(x - p.x[eye], y - p.y))
    selector.selectedIndex = distances.indexOf(Math.min(...distances))
    update()
  })
  frame.addEventListener("keydown", event => {
    if (event.key === "ArrowLeft") eye = 0
    else if (event.key === "ArrowRight") eye = 1
    else if (event.key === "ArrowDown" || event.key === "ArrowUp") {
      const delta = event.key === "ArrowUp" ? -1 : 1
      selector.selectedIndex = (selector.selectedIndex + delta + points.length) % points.length
    } else return
    event.preventDefault()
    update()
  })
  for (const node of box.querySelectorAll("[hidden]")) node.hidden = false
  frame.tabIndex = 0
  update()
})()
