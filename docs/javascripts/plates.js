// The source article keeps all illustrations and captions for print and readers without JS.
for (const group of document.querySelectorAll(".termin-plates")) {
  const figures = [...group.querySelectorAll(":scope > figure[data-label]")];
  const images = figures.map(figure => figure.querySelector("img"));
  if (figures.length < 2 || !images.every(Boolean)) continue;
  const controls = document.createElement("div");
  controls.className = "termin-plates-controls";
  controls.setAttribute("role", "group");
  controls.setAttribute("aria-label", group.dataset.label || "Иллюстрации");

  const buttons = figures.map((figure, index) => {
    const button = document.createElement("button");
    button.type = "button";
    button.textContent = figure.dataset.label;
    button.addEventListener("click", () => select(index));
    controls.append(button);
    return button;
  });

  function select(index) {
    figures.forEach((figure, i) => {
      figure.hidden = index !== i;
      buttons[i].setAttribute("aria-pressed", String(index === i));
    });
  }

  group.prepend(controls);
  const initial = Number(group.dataset.start);
  select(figures[initial] ? initial : 0);
}
