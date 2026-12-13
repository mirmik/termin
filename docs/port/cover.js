// Both preview cameras look along the same direction. All 43 boxes are axis-aligned.
function coverProjection(key) {
  const { offset, parts, height } = portCover;
  const [width, radius, target] = portCover.views[key];
  const unit = v => v.map(n => n / Math.hypot(...v));
  const [x, y, z] = unit(offset);
  const right = unit([-y, x, 0]);
  const up = [-z * right[1], z * right[0], Math.hypot(x, y)];
  const dot = (a, b) => a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
  const scale = height / (2 * radius);

  // The six corners on the silhouette viewed from (+X, -Y, +Z).
  function outline(part) {
    const box = part[key];
    return [[-1,-1,-1], [-1,-1,1], [-1,1,1], [1,1,1], [1,1,-1], [1,-1,-1]]
      .map(sign => {
        const p = sign.map((s, i) => box[i] + s * box[i + 3] / 2 - target[i]);
        return [width / 2 + scale * dot(p, right), height / 2 - scale * dot(p, up)];
      });
  }

  // At a click intersect the line through the target plane with all three slabs.
  // Of the surviving intervals the largest coordinate towards the eye wins.
  function pick(px, py) {
    const sx = (px - width / 2) / scale;
    const sy = (height / 2 - py) / scale;
    const tx = target[0] + sx * right[0] + sy * up[0];
    const ty = target[1] + sx * right[1] + sy * up[1];
    const tz = target[2] + sy * up[2];
    const closest = [];
    let best = -Infinity;
    for (const part of parts) {
      const b = part[key];
      const hi = Math.min((b[0] + b[3]/2 - tx) / x, (b[1] - b[4]/2 - ty) / y, (b[2] + b[5]/2 - tz) / z);
      if (hi < best - 1e-10) continue;
      const lo = Math.max((b[0] - b[3]/2 - tx) / x, (b[1] + b[4]/2 - ty) / y, (b[2] - b[5]/2 - tz) / z);
      if (lo > hi) continue;
      if (hi > best + 1e-10) closest.length = 0;
      best = Math.max(best, hi);
      closest.push(part);
    }
    return closest;
  }

  return { width, height, outline, pick };
}

(() => {
  const figure = document.querySelector(".port-pair");
  const controls = figure.querySelector(".port-choice");
  const menu = controls.querySelector("select");
  const details = figure.querySelector(".port-measure");
  const { parts } = portCover;
  const tie = figure.querySelector("output");
  const panels = [...figure.querySelectorAll("[data-view]")].map(panel => {
    const view = coverProjection(panel.dataset.view);
    const svg = panel.querySelector("svg");
    svg.setAttribute("viewBox", [0, 0, view.width, view.height].join(" "));
    function visit(x, y) {
      const hits = view.pick(x, y);
      if (!hits.length) return;
      const i = hits.findIndex(part => part.name === menu.value);
      select(hits[(i + 1) % hits.length]);
      if (hits.length > 1) {
        tie.textContent = "На одной глубине " + hits.map(part => part.name).join(" и ") +
          ". Повторное нажатие выберет соседнюю деталь.";
      }
    }
    panel.addEventListener("click", event => {
      const bounds = panel.getBoundingClientRect();
      visit((event.clientX - bounds.left) * view.width / bounds.width,
            (event.clientY - bounds.top) * view.height / bounds.height);
    });
    if (details && panel.dataset.view === "port") {
      for (const button of details.querySelectorAll("button[data-ray]")) {
        button.addEventListener("click", () => visit(...button.dataset.ray.split(" ").map(Number)));
      }
    }
    return { view, svg };
  });

  function role(name) {
    if (name.startsWith("Post")) return "свая";
    if (name.startsWith("Deck")) return "доска настила";
    if (name.startsWith("Beacon")) {
      return ["основание маяка", "стена маяка", "полоса на башне", "стена маяка",
              "площадка фонаря", "огонь маяка", "крыша маяка", "шпиль"][Number(name.slice(6))];
    }
    if (name.startsWith("Ferry")) {
      return ["корпус", "палуба", "нос катера", "нос катера", "рубка", "окна рубки",
              "крыша рубки", "труба", "верх трубы", "мачта", "флаг", "тумба", "верх тумбы"][Number(name.slice(5))];
    }
    return { Pier: "основание причала", Crate: "ящик", Band: "обруч ящика" }[name];
  }

  const number = new Intl.NumberFormat("ru", { maximumFractionDigits: 4 });
  function triplet(v) {
    return v.map(n => number.format(n)).join(" · ");
  }

  function select(part) {
    menu.value = part.name;
    tie.textContent = "";
    controls.querySelector(".port-status").textContent = menu.selectedOptions[0].text;
    for (const { view, svg } of panels) {
      const line = view.outline(part).map(p => p.join(",")).join(" ");
      for (const item of svg.children) item.setAttribute("points", line);
    }
    if (details) {
      details.querySelector("[data-uuid]").textContent = part.uuid;
      for (const key of ["type", "port"]) {
        details.querySelector("[data-centre=" + key + "]").textContent = triplet(part[key].slice(0, 3));
        details.querySelector("[data-size=" + key + "]").textContent = triplet(part[key].slice(3));
      }
    }
  }

  for (const part of parts) {
    const title = part.name === "Beacon5" ? "точка над i" : "буква " + part.letter;
    menu.add(new Option(part.name + " · " + title + " → " + role(part.name), part.name));
  }
  menu.addEventListener("change", () => select(parts[menu.selectedIndex]));
  for (const button of controls.querySelectorAll("button")) {
    button.addEventListener("click", () => {
      select(parts[(menu.selectedIndex + Number(button.dataset.step) + parts.length) % parts.length]);
    });
  }
  select(parts.find(part => part.name === "Beacon5"));
  controls.hidden = false;
  if (details) details.hidden = false;
})();
