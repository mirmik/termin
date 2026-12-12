// The page reads recorded intersections. No editor or MCP session is needed.
(() => {
  const panel = document.getElementById("harbor-click");
  if (!panel || typeof harborPixelRuns === "undefined") return;
  const image = panel.querySelector("img");
  const field = image.parentElement;
  const crop = {
    full: [0, 0, 1440, 880],
    view: [295, 160, 669, 396],
    near: [449, 235, 330, 242]
  };
  const make = (name, parent, cls = "", text = "") => {
    const node = document.createElement(name);
    if (cls) node.className = cls;
    if (text) node.textContent = text;
    parent.append(node);
    return node;
  };
  const action = (parent, text, press) => {
    const button = make("button", parent, "", text);
    button.type = "button";
    button.addEventListener("click", press);
    return button;
  };
  const controls = label => {
    const bar = make("div", panel, "aim-controls");
    bar.setAttribute("role", "group");
    bar.setAttribute("aria-label", label);
    return bar;
  };

  let frame = "view", x = 540, y = 300;
  const zoom = controls("Увеличение снимка");
  panel.prepend(zoom);
  const frames = new Map();
  for (const [key, label] of [["full", "Окно"], ["view", "Вид игры"], ["near", "Крупнее"]]) {
    frames.set(key, action(zoom, label, () => {
      const [l, t, w, h] = crop[key];
      const inside = x >= l && x < l + w && y >= t && y < t + h;
      frame = key;
      select(inside ? x : 540, inside ? y : 300);
    }));
  }
  field.classList.add("aim-field");
  field.tabIndex = 0;
  field.setAttribute("role", "group");
  field.setAttribute("aria-label", "Точка на снимке. Перемещение стрелками, с Shift — шаг в десять пикселей.");
  image.draggable = false;
  make("span", field, "aim-bounds");
  const cursor = make("span", field, "aim-cursor");
  const values = make("div", panel, "aim-values");
  const outputs = ["На снимке", "В области", "На экране игры"].map(label => {
    const block = make("div", values);
    make("span", block, "", label);
    return make("b", block);
  });
  const result = make("div", panel, "aim-result");
  result.setAttribute("role", "status");
  const subject = make("strong", result);
  const delivery = make("span", result);
  const jumps = controls("Примеры нажатий");
  const examples = new Map();
  for (const [label, a, b] of [
    ["Огонь", 540, 300], ["Ящик", 610, 313], ["Обруч", 605, 315],
    ["Флажок", 674, 313], ["Фон", 450, 325], ["За краем", 180, 181]
  ]) {
    const button = action(jumps, label, () => {
      const [l, t, w, h] = crop[frame];
      if (a < l || b < t || a >= l + w || b >= t + h) frame = "full";
      select(a, b);
    });
    examples.set(a + ":" + b, button);
  }

  const pct = n => (n * 100) + "%";
  function select(a, b) {
    const [l, t, w, h] = crop[frame];
    x = Math.max(l, Math.min(l + w - 1, a));
    y = Math.max(t, Math.min(t + h - 1, b));
    field.style.aspectRatio = w + " / " + h;
    field.dataset.frame = frame;
    image.style.width = pct(1440 / w);
    image.style.left = pct(-l / w);
    image.style.top = pct(-t / h);
    cursor.style.left = pct((x - l + .5) / w);
    cursor.style.top = pct((y - t + .5) / h);
    for (const [name, button] of frames)
      button.setAttribute("aria-pressed", String(name === frame));
    for (const [key, button] of examples)
      button.setAttribute("aria-pressed", String(key === x + ":" + y));

    const u = x - 295, v = y - 160;
    const inside = u >= 0 && u < 669 && v >= 0 && v < 396;
    const hit = inside && harborPixelRuns[v]?.find(([start, end]) => u >= start && u < end);
    const handled = inside ? String(hit?.[2] === "Beacon5") : "null";
    outputs[0].textContent = x + ", " + y;
    outputs[1].textContent = inside ? u + ", " + v : "—";
    outputs[2].textContent = inside ? (u + 111) + ", " + (v + 66) : "—";
    subject.textContent = hit ? hit[2] : inside ? "Промах" : "Вне области";
    delivery.textContent = "dispatched = " + inside + " · handled = " + handled;
    result.dataset.handled = handled;
  }

  field.addEventListener("click", event => {
    const rect = field.getBoundingClientRect();
    const [l, t, w, h] = crop[frame];
    select(l + Math.floor((event.clientX - rect.left) * w / rect.width),
           t + Math.floor((event.clientY - rect.top) * h / rect.height));
  });
  const deltas = new Map([
    ["ArrowLeft", [-1, 0]], ["ArrowRight", [1, 0]], ["ArrowUp", [0, -1]], ["ArrowDown", [0, 1]]
  ]);
  field.addEventListener("keydown", event => {
    if (!deltas.has(event.key) || event.altKey || event.ctrlKey || event.metaKey) return;
    event.preventDefault();
    const [dx, dy] = deltas.get(event.key);
    const step = event.shiftKey ? 10 : 1;
    select(x + step * dx, y + step * dy);
  });
  panel.classList.add("is-ready");
  select(x, y);
})();
