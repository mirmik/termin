(() => {
  "use strict";

  // All lengths here are in cells. A face on a grid plane touches both layers.
  function cube(shift, mode) {
    const low = -2 + shift;
    const high = 2 + shift;
    const first = mode === "box" ? Math.floor(low) : Math.ceil(low) - 1;
    const last = Math.floor(high);
    const cells = [];
    for (let x = first; x <= last; ++x) {
      for (let y = first; y <= last; ++y) {
        for (let z = first; z <= last; ++z) {
          const min = Math.min(x, y, z);
          const max = Math.max(x, y, z);
          const boundary = min === first || max === last;
          if (mode === "shell" && min > low && max + 1 < high) continue;
          if (mode === "surface" && !boundary) continue;
          const marked = (mode === "marked" || mode === "surface") && boundary;
          cells.push([x, y, z, marked ? 2 : 1]);
        }
      }
    }
    return cells;
  }

  const root = document.querySelector("#termin-slice");
  if (!root) return;
  const slider = root.querySelector("#slice-z");
  const mode = root.querySelector("select");
  const planes = [...root.querySelectorAll("svg")];
  const outputs = [...root.querySelectorAll(".slice-pair output")];

  function section(svg, shift, layer, cells) {
    svg.replaceChildren();
    function draw(tag, attrs) {
      const element = document.createElementNS("http://www.w3.org/2000/svg", tag);
      for (const [key, value] of Object.entries(attrs)) element.setAttribute(key, value);
      svg.appendChild(element);
    }

    for (let i = 0; i <= 8; ++i) {
      draw("path", {d: "M0 " + i + "h8 M" + i + " 0v8", class: "slice-grid"});
    }
    for (const [x, y, , state] of cells) {
      draw("rect", {x: x + 4.055, y: 3.055 - y, width: .89, height: .89, rx: .09,
                    class: state === 1 ? "slice-solid" : "slice-surface"});
    }
    if (layer + 1 >= -2 + shift && layer <= 2 + shift) {
      draw("rect", {x: 2 + shift, y: 2 - shift, width: 4, height: 4, class: "slice-model"});
    }
  }

  function update() {
    const z = slider.valueAsNumber;
    root.querySelector("#slice-index").textContent = String(z).replace("-", "−");
    planes.forEach((plane, i) => {
      const shift = i * .5;
      const all = cube(shift, mode.value);
      const slice = all.filter(cell => cell[2] === z);
      section(plane, shift, z, slice);
      outputs[i].textContent = "В слое " + slice.length + " · всего " + all.length;
    });
  }

  mode.addEventListener("change", update);
  slider.addEventListener("input", update);
  update();
  root.hidden = false;
})();
