(() => {
  "use strict";

  // Axial section at z = 0, unit radii, ray direction +X.
  // The range control moves in increments of 0.05, well outside hit tolerances.
  function axialSample(x, capsule) {
    if (x > 1) return {point: null, normal: 0, travel: null, gap: x - 1};
    const overlap = capsule && x > -1 && x < 1;
    const point = overlap ? x : x <= -1 ? -1 : 1;
    return {point, normal: overlap ? 0 : point, travel: point - x, gap: 0};
  }

  const root = document.querySelector("#termin-ray-study");
  if (!root) return;
  const slider = root.querySelector("input");
  const buttons = [...root.querySelectorAll("button")];
  const cards = [...root.querySelectorAll(".ray-unit")];
  const number = new Intl.NumberFormat("ru-RU", {maximumFractionDigits: 2});
  const fmt = n => n == null ? "—" : number.format(n).replace("-", "−");
  const coord = x => 220 + x * 60;

  function redraw() {
    const x = Number(slider.value);
    root.querySelector("#ray-value").textContent = fmt(x);
    buttons.forEach(button => button.setAttribute("aria-pressed", String(x === Number(button.value))));
    cards.forEach((card, i) => {
      const {point, normal, travel, gap} = axialSample(x, i === 1);
      const element = key => card.querySelector(".ray-" + key);
      const label = point == null ? "Промах" : normal === 0 ? "Внутри" : "На границе";
      element("where").textContent = label;
      element("travel").textContent = fmt(travel);
      element("gap").textContent = fmt(gap);
      element("normal").textContent = point == null ? "—" : normal === 0 ? "нулевая" : normal > 0 ? "+X" : "−X";
      element("start").setAttribute("cx", coord(x));
      element("axis").setAttribute("x1", coord(x));
      element("segment").setAttribute("d", point == null ? "" : "M" + coord(x) + " 118H" + coord(point));
      element("contact").setAttribute("visibility", point == null ? "hidden" : "visible");
      element("contact").setAttribute("cx", coord(point ?? 0));
      element("arrow").setAttribute("visibility", normal === 0 ? "hidden" : "visible");
      element("arrow").setAttribute("transform", "translate(" + coord(point ?? 0) + ",118) scale(" + (normal || 1) + ",1)");
    });
  }

  slider.addEventListener("input", redraw);
  buttons.forEach(button => button.addEventListener("click", () => {
    slider.value = button.value;
    redraw();
  }));
  redraw();
  root.hidden = false;
})();
