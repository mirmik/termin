(() => {
  const box = document.getElementById("sail-experiment");
  if (!box) return;
  const select = selector => box.querySelector(selector);
  const buttons = box.querySelectorAll("[data-mode]");
  const swap = select(".sa-order");
  const slider = select("input");
  const frame = select("img");
  const base = frame.src;
  const weights = box.querySelectorAll(".sa-key b");
  const bar = box.querySelectorAll(".sa-bar i");
  const percent = new Intl.NumberFormat("ru", {style: "percent", maximumFractionDigits: 2});
  const scalar = new Intl.NumberFormat("ru", {minimumFractionDigits: 3, maximumFractionDigits: 3});
  const sun = [1, .875, .5], red = [1, .125, .03125], blue = [.015625, .5, .75];
  let front = "blue";
  let mode = "paths";

  function paint() {
    const n = Number(slider.value);
    const a = n / 8;
    const pass = 1 - a;
    const back = mode === "paths" ? a * pass : 0;
    const parts = [pass - back, front === "red" ? a : back, front === "blue" ? a : back];
    const rgb = sun.map((s, i) => parts[0] * s + parts[1] * red[i] + parts[2] * blue[i]);
    const once = a * a + pass;
    const alpha = mode === "paths" ? a * a + pass * once : once;

    const src = new URL(front + "-" + mode + ".png", base).href;
    if (frame.src !== src) frame.src = src;
    frame.style.left = -100 * (n % 3) + "%";
    frame.style.top = -100 * Math.floor(n / 3) + "%";
    const sail = front === "blue" ? "голубой" : "красный";
    swap.textContent = "Впереди " + sail;
    swap.setAttribute("aria-label", "Поменять порядок. Впереди " + sail + " парус");
    buttons.forEach(b => b.setAttribute("aria-pressed", String(mode === b.dataset.mode)));
    frame.alt = "Две яхты на фоне солнца. Впереди " + sail + " парус. " +
      (mode === "paths" ? "Два отдельных паруса" : "Готовый рисунок") +
      ", непрозрачность " + percent.format(a);
    slider.setAttribute("aria-valuetext", percent.format(a));
    select("output").value = percent.format(a);
    parts.forEach((value, i) => {
      weights[i].textContent = percent.format(value);
      bar[i].style.width = value * 100 + "%";
    });
    select(".sa-readout").textContent = "RGB " + rgb.map(c => scalar.format(c)).join(" · ") +
      "　A " + scalar.format(alpha);
  }
  buttons.forEach(b => b.addEventListener("click", () => {mode = b.dataset.mode; paint();}));
  swap.addEventListener("click", () => {front = front === "blue" ? "red" : "blue"; paint();});
  slider.addEventListener("input", paint);
  select(".sa-reset").addEventListener("click", () => {
    front = "blue";
    mode = "paths";
    slider.value = 4;
    paint();
  });
  paint();
  box.querySelectorAll("[hidden]").forEach(el => {el.hidden = false;});
})();
