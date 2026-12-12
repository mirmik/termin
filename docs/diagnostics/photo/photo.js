(() => {
  const root = document.getElementById("termin-trace")
  if (!root) return
  const get = id => document.getElementById("trace-" + id)
  const csv = get("csv").textContent.trim()
  const frames = csv.split(/\r?\n/).slice(1).map(row => {
    const [id, interval, active, gpu, draw, png] = row.split(",").map(field => field ? +field : null)
    return {id, interval, active, gpu, draw, png}
  })
  const width = ms => (ms * 100 / 90) + "%"
  const time = ms => ms.toFixed(2).replace(".", ",") + " мс"
  const range = get("position")
  const picks = root.querySelectorAll("button[data-jump]")
  const notes = {
    0: "Для первого старта нет предыдущего интервала.",
    5: "Внутри Draw отправка команд заняла 86,64 мс.",
    6: "Самый длинный интервал. Почти всё время прошло в кадре № 5.",
    11: "Снимок ещё внутри кадра. Измерение PNG займёт " + time(frames[11].png) + ".",
    12: "В предыдущем кадре " + time(frames[11].png) + " пришлись на PNG.",
    21: "Сразу за правой границей этого кадра начнётся сохранение снимка.",
    22: "Снимок записан снаружи. Время ушло в паузу после кадра № 21."
  }
  const bars = frames.map(({id, interval}) => {
    const bar = document.createElement("span")
    bar.style.height = width(interval)
    bar.title = "№ " + id + (id ? " · " + time(interval) : " · первый старт")
    bar.addEventListener("click", () => select(id))
    get("bars").appendChild(bar)
    return bar
  })

  function select(index) {
    range.value = index
    const f = frames[index]
    const prev = frames[index - 1]
    const gap = prev ? Math.max(f.interval - prev.active, 0) : 0
    get("prev").disabled = index === 0
    get("next").disabled = index === frames.length - 1
    bars.forEach((bar, i) => bar.classList.toggle("trace-selected", i === index))
    for (const pick of picks) pick.setAttribute("aria-pressed", String(+pick.dataset.jump === index))

    get("span").textContent = prev ? "Старт № " + prev.id + " → № " + index : "Начало серии"
    get("interval").textContent = prev ? time(f.interval) : "—"
    get("before").style.width = width(prev ? prev.active : 0)
    get("gap").style.width = width(gap)
    get("previous").textContent = prev ? "В кадре " + time(prev.active) : "Первый кадр"
    get("idle").textContent = prev ? "Пауза " + time(gap) : ""
    get("current").textContent = "Активное время № " + index
    get("active").textContent = time(f.active)
    get("today").style.width = width(f.active)
    get("command").textContent = "Draw " + time(f.draw)
    get("gpu").textContent = f.gpu === null ? "GPU без данных" : "GPU " + time(f.gpu)
    get("note").textContent = notes[index] || (f.gpu === null
      ? "К концу серии отметка устройства ещё не поступила."
      : "Обычная отрисовка без сохранения файла.")
  }

  get("save").href = "data:text/csv;charset=utf-8," + encodeURIComponent(csv + "\n")
  for (const pick of picks) pick.addEventListener("click", () => select(+pick.dataset.jump))
  get("prev").addEventListener("click", () => select(Math.max(0, +range.value - 1)))
  get("next").addEventListener("click", () => select(Math.min(frames.length - 1, +range.value + 1)))
  range.addEventListener("input", () => select(+range.value))
  select(+range.value)
  root.hidden = false
})()
