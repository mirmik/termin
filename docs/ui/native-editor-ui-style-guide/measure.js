(() => {
  const root = document.getElementById("editor-measures");
  const {bands, widgets, point, size: [width, height]} = root.snapshot;
  const panel = root.querySelector(".em-panel");
  const stage = root.querySelector(".em-picture");
  const rect = stage.querySelector(".em-box");
  const dot = stage.querySelector(".em-point");
  const [xField,yField] = panel.querySelectorAll('input[type="number"]');
  const presets = panel.querySelectorAll(".em-presets button");
  const readout = panel.querySelector(".em-read");
  const toggle = panel.querySelector('input[type="checkbox"]');
  const frames = stage.querySelectorAll("img");
  const px = n => Number(n.toFixed(3)).toLocaleString("ru-RU");
  const pair = (w,h) => px(w) + " × " + px(h);
  const position = (x,y) => "(" + px(x) + ", " + px(y) + ")";

  function lookup(entries, value) {
    // Each run starts with its first pixel. The next run ends the previous one.
    for (let i = entries.length - 1; i >= 0; --i) {
      if (value >= entries[i][0]) return entries[i][1];
    }
    return null;
  }

  function show(x,y) {
    xField.value = x;
    yField.value = y;
    for (const preset of presets) {
      preset.setAttribute("aria-pressed", String(preset.value === x + " " + y));
    }
    const key = lookup(lookup(bands, y), x);
    const widget = widgets[key];
    rect.hidden = !widget;
    dot.hidden = false;
    dot.style.left = (x + .5) / width * 100 + "%";
    dot.style.top = (y + .5) / height * 100 + "%";
    readout.replaceChildren();
    function line(label, value) {
      const row = document.createElement("div");
      const title = document.createElement("span");
      title.textContent = label;
      const content = document.createElement("b");
      content.textContent = value;
      row.append(title, content);
      readout.append(row);
    }
    if (!widget) {
      line("Результат", "Вне диалога");
      return;
    }
    const [left,top,w,h] = widget.bounds;
    rect.style.left = left / width * 100 + "%";
    rect.style.top = top / height * 100 + "%";
    rect.style.width = w / width * 100 + "%";
    rect.style.height = h / height * 100 + "%";
    line("Элемент", widget.name);
    line("Начало", position(left,top));
    line("Размер", pair(w,h));
    line("preferred_size", pair(...widget.preferred));
    line("Роль в теме", widget.role);
    line("Родитель", widget.parent === null ? "Нет" : widgets[widget.parent].name);
  }

  for (const input of [xField, yField]) {
    input.addEventListener("input", () => {
      if (xField.validity.valid && yField.validity.valid) show(+xField.value, +yField.value);
    });
    input.addEventListener("change", () => {
      if (!input.validity.valid) show(...point);
    });
  }
  for (const preset of presets) {
    preset.addEventListener("click", () => show(...preset.value.split(" ").map(Number)));
  }
  stage.addEventListener("click", event => {
    const b = stage.getBoundingClientRect();
    const pixel = (v, span, n) => Math.min(n-1, Math.max(0, Math.floor(v / span * n)));
    show(pixel(event.clientX - b.left,b.width,width),pixel(event.clientY - b.top,b.height,height));
  });
  function compare() {
    frames[0].hidden = toggle.checked;
    frames[1].hidden = !toggle.checked;
  }
  toggle.addEventListener("change", compare);
  compare();
  show(...point);
  panel.hidden = false;
  stage.classList.add("em-active");
})();
