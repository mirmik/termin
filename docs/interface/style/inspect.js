(() => {
  "use strict";
  const root = document.getElementById("native-theme");
  const {roles, parent, local} = root.snapshot;
  const select = root.querySelector("select");
  const flags = [...root.querySelectorAll("input")];
  const result = root.querySelector(".nt-result");
  const names = {base: "Роль", parent: "Родитель", local: "Виджет"};
  const colors = {
    Background: "Фон", Foreground: "Текст", Border: "Рамка", Accent: "Акцент"
  };
  const labels = {
    BorderWidth: "Толщина рамки", CornerRadius: "Радиус",
    FontSize: "Размер шрифта", FontRole: "Шрифт",
    MinWidth: "Мин. ширина", MinHeight: "Мин. высота", Spacing: "Интервал",
    PaddingLeft: "Отступ слева", PaddingTop: "Сверху",
    PaddingRight: "Справа", PaddingBottom: "Снизу"
  };
  function el(tag, text, cls) {
    const node = document.createElement(tag);
    if (text != null) node.textContent = text;
    if (cls) node.className = cls;
    return node;
  }
  for (const role of Object.keys(roles)) select.add(new Option(role, role));

  function render() {
    const layers = roles[select.value];
    const fields = {};
    function add(source, layer) {
      for (const [key, value] of Object.entries(layer)) fields[key] = {value, source};
    }
    add("base", layers.base);
    // State order is significant. The checkboxes follow tc_ui_document_resolve_style.
    for (const input of flags) {
      if (!input.checked) continue;
      const name = input.value;
      add(name, name === "parent" ? parent : name === "local" ? local : layers[name]);
    }

    const grid = el("div", null, "nt-colors");
    const sizes = el("div", null, "nt-sizes");
    for (const [key, label] of Object.entries({...colors, ...labels})) {
      const {value, source} = fields[key];
      const field = el("div", null, "nt-field");
      field.dataset.field = key;
      field.dataset.source = source;
      field.title = key;
      const output = el("b", null);
      const note = el("span", names[source] || source, "nt-source");
      if (key in colors) {
        const sample = el("span", null, "nt-paint");
        const [r, g, b, a] = value;
        const ink = el("i");
        ink.style.backgroundColor = "rgba(" + [r * 255, g * 255, b * 255, a].join(",") + ")";
        sample.append(ink);
        output.textContent = value.join("  ");
        field.append(sample, el("span", label), note, output);
        grid.append(field);
      } else {
        output.textContent = value;
        field.append(el("span", label), output, note);
        sizes.append(field);
      }
    }
    result.replaceChildren(grid, sizes);
  }

  function reset() {
    select.value = "Button";
    for (const input of flags) input.checked = input.defaultChecked;
    render();
  }
  root.addEventListener("change", render);
  root.querySelector("button").addEventListener("click", reset);
  reset();
  root.hidden = false;
})();
