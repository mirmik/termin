(() => {
  const panel = document.querySelector(".graphics-tour");
  if (!panel) return;
  const choices = [...panel.querySelectorAll(".tour-menu a")];
  const modes = [...panel.querySelectorAll(".tour-bar button")];
  const link = panel.querySelector(".tour-link");
  const frame = link.querySelector("img");
  const note = panel.querySelector(".tour-note");
  const label = panel.querySelector(".tour-label");
  const fraction = panel.querySelector(".tour-coverage");
  const percent = new Intl.NumberFormat("ru", {
    style: "percent", maximumFractionDigits: 2, minimumFractionDigits: 2
  });
  let active = choices.length - 1;
  let raw = false;

  function select(index, focus = false) {
    active = (index + choices.length) % choices.length;
    const item = choices[active];
    for (const choice of choices) {
      choice.setAttribute("aria-current", String(choice === item));
      choice.tabIndex = choice === item ? 0 : -1;
    }
    for (const button of modes) {
      button.setAttribute("aria-pressed", String(button.dataset.mode === (raw ? "raw" : "srgb")));
    }
    const name = item.dataset.name;
    const caption = item.dataset.caption;
    const pixels = Number(item.dataset.count);
    const path = raw ? name + ".png" : item.getAttribute("href");
    label.textContent = name;
    note.textContent = caption;
    frame.alt = caption;
    link.href = path;
    frame.src = path;
    fraction.textContent = "От цвета очистки отличаются " + percent.format(pixels / (1280 * 820)) + " пикселей";
    if (focus) item.focus();
  }

  choices.forEach((choice, index) => {
    choice.addEventListener("click", event => {
      if (event.ctrlKey || event.metaKey || event.altKey || event.shiftKey) return;
      event.preventDefault();
      select(index);
    });
    choice.addEventListener("keydown", event => {
      if (event.ctrlKey || event.metaKey || event.altKey) return;
      const keys = {ArrowLeft: index - 1, ArrowRight: index + 1, Home: 0, End: choices.length - 1};
      if (!Object.hasOwn(keys, event.key)) return;
      event.preventDefault();
      select(keys[event.key], true);
    });
  });
  for (const button of modes) {
    button.addEventListener("click", () => {
      raw = button.dataset.mode === "raw";
      select(active);
    });
  }
  select(active);
  panel.querySelector(".tour-bar").hidden = false;
})();
