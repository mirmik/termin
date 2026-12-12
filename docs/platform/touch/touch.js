(() => {
  const box = document.getElementById("term-touch")
  const group = selector => Array.from(box.querySelectorAll(selector + " button"))
  const choices = group(".tt-controls")
  const steps = group(".tt-steps")
  const fields = box.querySelectorAll(".tt-read b")
  const photos = box.querySelectorAll(".tt-stage img")
  const svg = box.querySelector("svg")
  const [a, b] = svg.querySelectorAll("circle")
  // The repeated frames were byte-identical across the two recordings.
  const captures = [[0, 1, 1, 0], [0, 0, 2, 2]]
  let row = 0, step = 2

  function mark(circle, x, y) {
    circle.setAttribute("cx", x)
    circle.setAttribute("cy", y)
  }

  function show() {
    const y = 168 + row
    const x2 = step < 2 ? 1106 : 926
    const y2 = step < 2 ? y : y + 43
    const shot = captures[row][step]
    photos.forEach((image, i) => { image.hidden = i !== shot })
    choices.forEach((button, i) => button.setAttribute("aria-pressed", i === row))
    steps.forEach((button, i) => button.setAttribute("aria-pressed", i === step))
    svg.toggleAttribute("hidden", step === 0)
    svg.querySelectorAll("path").forEach(line => {
      line.setAttribute("d", `M 1106 ${y} L ${x2} ${y2}`)
    })
    mark(a, 1106, y)
    mark(b, x2, y2)
    b.setAttribute("fill", step === 3 ? "none" : "#ffda77")
    fields[0].textContent = step === 0 ? "—" : `(${x2}, ${y2})`
    fields[1].textContent = shot === 1 ? "Нажата" : "Свободна"
    fields[2].textContent = shot === 2 ? "2,51651  /  −7,84428  /  5,16925" : "0  /  −9  /  4,5"
  }

  choices.forEach((button, i) => button.addEventListener("click", () => { row = i; show() }))
  steps.forEach((button, i) => button.addEventListener("click", () => { step = i; show() }))
  box.querySelectorAll(".tt-controls, .tt-steps, .tt-read").forEach(el => { el.hidden = false })
  show()
})()
