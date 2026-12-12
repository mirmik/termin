// The linked table is both the record of the experiment and the print version.
for (const trace of document.querySelectorAll(".shot-trace")) {
  const img = trace.querySelector("img");
  const link = img?.closest("a");
  const table = trace.querySelector("table");
  if (!link || !table) continue;

  const steps = [...table.querySelectorAll("tbody tr")].map(row => {
    const anchor = row.cells[0].querySelector("a");
    return anchor && {
      url: anchor.href,
      name: anchor.textContent,
      values: [...row.cells].slice(1, -1).map(cell => cell.textContent),
      text: row.cells[row.cells.length - 1].textContent,
    };
  });
  const start = steps.findIndex(step => step?.url === link.href);
  if (start < 0 || !steps.every(Boolean)) continue;

  const make = (name, parent, className = "") => {
    const node = document.createElement(name);
    if (className) node.className = className;
    parent.append(node);
    return node;
  };
  const top = document.createElement("div");
  const controls = make("div", top, "shot-steps");
  controls.setAttribute("role", "group");
  controls.setAttribute("aria-label", trace.dataset.label || "Этап опыта");
  const status = make("div", top, "shot-values");
  status.setAttribute("aria-live", "polite");
  status.setAttribute("aria-atomic", "true");
  const fields = [...table.querySelectorAll("thead th")].slice(1, -1).map(th => {
    const field = make("span", status);
    field.textContent = th.textContent + (trace.dataset.suffix || "");
    return make("b", field);
  });
  const caption = make("div", status, "shot-caption");
  const buttons = steps.map((step, index) => {
    const button = make("button", controls);
    button.type = "button";
    button.textContent = step.name;
    button.addEventListener("click", () => select(index));
    return button;
  });
  function select(index) {
    const step = steps[index];
    img.src = link.href = step.url;
    img.alt = step.text;
    link.title = "Открыть снимок целиком";
    fields.forEach((value, i) => { value.textContent = step.values[i]; });
    caption.textContent = step.text;
    buttons.forEach((button, i) => {
      button.setAttribute("aria-pressed", String(i === index));
    });
  }
  controls.addEventListener("keydown", event => {
    const i = buttons.indexOf(event.target);
    if (i < 0) return;
    const target = {
      ArrowLeft: (i + steps.length - 1) % steps.length,
      ArrowRight: (i + 1) % steps.length,
      Home: 0,
      End: steps.length - 1,
    }[event.key];
    if (target === undefined) return;
    event.preventDefault();
    buttons[target].focus();
    select(target);
  });
  trace.prepend(top);
  select(start);
  top.className = "shot-toolbar";
  trace.classList.add("is-interactive");
  // MkDocs Material wraps tables on page load. Hide the table even before wrapping.
  table.classList.add("shot-log");
}
