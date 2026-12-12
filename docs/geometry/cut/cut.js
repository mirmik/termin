(() => {
  "use strict";

  // Section of a 6 × 3 slab and a 2 × 1.5 rectangle. The thickness is 0.4.
  function section(x) {
    const left = x - 1;
    const overlap = Math.min(2, Math.max(0, 3 - left));
    const outside = 2 - overlap;
    const common = (18 - 1.5 * overlap) * 0.4;
    return {
      left, overlap, outside,
      volumes: [common + outside * 1.5 * 0.4, common]
    };
  }

  const root = document.querySelector("#termin-cut");
  if (!root) return;
  const slider = root.querySelector("#cut-x");
  const pictures = [...root.querySelectorAll("svg")];
  const format = new Intl.NumberFormat("ru-RU", {maximumFractionDigits: 2});
  const number = x => format.format(x);
  function update() {
    const x = slider.valueAsNumber;
    const {left, overlap, outside, volumes} = section(x);
    root.querySelector("#cut-position").textContent = number(x);
    pictures.forEach((svg, i) => {
      const hole = i === 0 ? 2 : overlap;
      const frame = "M-3 -1.5H3V1.5H-3Z";
      const rect = hole > 0 ? `M${left} -.75h${hole}v1.5H${left}Z` : "";
      svg.querySelector(".cut-area").setAttribute("d", frame + rect);
      svg.querySelector(".cut-tool").setAttribute("x", left);
      const piece = svg.querySelector(".cut-piece");
      piece.setAttribute("x", Math.max(left, 3));
      piece.setAttribute("width", i === 0 ? outside : 0);
      root.querySelector("#cut-volume-" + i).textContent = number(volumes[i]);
    });
    let text = "В обоих телах одинаковый проём.";
    if (x === 2) text = "Правая сторона проёма совпала с краем плиты.";
    if (x > 2) {
      text = "За краем плиты после выдавливания осталось ещё " +
             number(volumes[0] - volumes[1]) + " куб. ед.";
    }
    root.querySelector(".cut-status").textContent = text;
  }

  slider.addEventListener("input", update);
  for (const button of root.querySelectorAll("button")) {
    button.addEventListener("click", () => {
      slider.value = button.value;
      update();
    });
  }
  for (const svg of pictures) {
    function relocate(event) {
      const point = new DOMPoint(event.clientX, event.clientY).matrixTransform(svg.getScreenCTM().inverse());
      slider.value = String(Math.round(point.x * 20) / 20);
      update();
    }
    svg.addEventListener("pointerdown", event => {
      if (!event.isPrimary || event.button !== 0) return;
      svg.setPointerCapture(event.pointerId);
      relocate(event);
    });
    svg.addEventListener("pointermove", event => {
      if (svg.hasPointerCapture(event.pointerId)) relocate(event);
    });
  }
  update();
  root.hidden = false;
})();
