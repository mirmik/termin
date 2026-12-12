(() => {
  const panel = document.querySelector(".surface-budget");
  if (!panel) return;
  const get = selector => panel.querySelector(selector);
  const number = new Intl.NumberFormat("ru");
  const count = value => number.format(value);
  const bytes = value => count(value) + " Б";
  const aligned = value => Math.ceil(value / 16) * 16;
  const capacity = 8 * 1024 * 1024;
  const width = value => 100 * value / capacity + "%";
  const sheets = [...panel.querySelectorAll("button[data-view]")];
  const sizes = [...panel.querySelectorAll("button[data-size]")];
  let view = "grid";
  let size = 25;

  function redraw() {
    const cells = (size - 1) ** 2;
    const solid = view === "wire" ? 0 : cells * 6 * 76;
    const lines = view === "both" || view === "wire" ? cells * 12 * 76 : 0;
    const available = capacity - aligned(solid);
    const separate = aligned(lines) > available;
    const remaining = separate ? available : available - aligned(lines);
    const mode = sheets.find(item => item.dataset.view === view);
    for (const button of sheets) button.setAttribute("aria-pressed", String(mode === button));
    for (const button of sizes) button.setAttribute("aria-pressed", String(Number(button.dataset.size) === size));
    const url = size + "-" + view + ".png";
    get("img").alt = "График sin(r)/r, " + size + " × " + size + ". " + mode.textContent;
    get(".surface-image").href = url;
    get("img").src = url;
    get(".surface-summary span").textContent = "Треугольники · " + bytes(solid);
    get(".surface-summary span + span").textContent = "Рёбра · " + bytes(lines);
    get(".surface-rail .surface-fill").style.width = width(aligned(solid));
    get(".surface-rail .surface-wire").style.width = width(separate ? 0 : aligned(lines));
    get(".surface-rest").textContent = "Свободно " + bytes(remaining);
    get(".surface-spill").hidden = !separate;
    get(".surface-spill i").style.width = width(separate ? lines : 0);
    get(".surface-spill span").textContent = separate ? "Отдельный буфер · " + bytes(lines) : "";
    const step = Math.max(1, Math.floor((size - 1) / 8));
    const notes = {
      fill: "На каждую ячейку приходится два треугольника, шесть вершин.",
      grid: "Шаг линий по строкам и столбцам равен " + step + ". Число вершин такое же, как при заливке.",
      wire: "Каждый треугольник даёт три отрезка. У каждого отрезка два конца.",
      both: separate
        ? "Для рёбер не хватает " + bytes(aligned(lines) - available) + ". Весь второй массив размещается отдельно."
        : "Вначале записаны треугольники, вслед за ними все рёбра. Оба массива поместились."
    };
    get(".surface-explain").textContent = "Число ячеек — " + count(cells) + ". " + notes[view];
  }
  for (const button of sheets) {
    button.addEventListener("click", () => { view = button.dataset.view; redraw(); });
  }
  for (const button of sizes) {
    button.addEventListener("click", () => { size = Number(button.dataset.size); redraw(); });
  }
  redraw();
  get(".surface-controls").hidden = false;
  get(".surface-details").hidden = false;
})();
