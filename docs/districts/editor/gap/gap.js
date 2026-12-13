(() => {
  const meter = document.querySelector(".pier-meter");
  const find = selector => meter.querySelector(selector);
  const lens = [...meter.querySelectorAll(".pier-presets button")];
  const lift = find("#pier-shift");
  const pixels = find(".pier-pixels");
  const image = find(".pier-close img");
  const sampleBox = find(".pier-samples");
  const pretty = value => value.toLocaleString("ru-RU", {maximumFractionDigits: 6});
  const rgb = color => "rgb(" + color.join(",") + ")";
  const sky = [154, 168, 191];
  const names = ["плита", "фон", "доска"];
  const colors = [[1, 3, 9], sky, [145, 122, 75]];
  let level = 2;
  let row = 216;
  let column;

  // Vertical sample locations for the explanatory model, in sixteenths.
  // The colored cells themselves are measured RGB, independent of this model.
  function samples(y) {
    const center = 216 * 16 + 2 * Number(lift.value);
    const radius = 6 * 2 ** level;
    return [2, 6, 10, 14].map(offset => {
      const t = y * 16 + offset - center;
      return t < -radius ? 0 : t < radius ? 1 : 2;
    });
  }

  function select(index, focus) {
    row = index + 206;
    const readings = samples(row);
    const shades = readings.map(k => names[k]);
    [...pixels.children].forEach((el, i) => {
      el.tabIndex = i === index ? 0 : -1;
      el.setAttribute("aria-pressed", i === index ? "true" : "false");
    });
    if (focus) pixels.children[index].focus({preventScroll: true});
    find("#pier-row").textContent = "y = " + row + " · RGB " + column[index].join(" ");
    sampleBox.replaceChildren(...readings.map(k => {
      const dot = document.createElement("span");
      dot.style.backgroundColor = rgb(colors[k]);
      dot.title = names[k];
      return dot;
    }));
    sampleBox.setAttribute("aria-label", "Сверху вниз — " + shades.join(", "));
    sampleBox.title = shades.join(", ");
    meter.style.setProperty("--pier-y", ((row + 0.5) / 432 * 100) + "%");
  }

  function update() {
    const step = Number(lift.value);
    const zoom = 2 ** level;
    const [file, indexes] = pierColumns.samples[level * 9 + step];
    column = indexes.map(k => pierColumns.palette[k]);
    const count = column.filter(c => c.every((v, i) => v === sky[i])).length;
    lens.forEach((button, i) => button.setAttribute("aria-pressed", String(i === level)));
    image.src = file;
    image.alt = "Зазор между плитой и настилом. Чистых строк фона в столбце 420 — " + count;
    find(".pier-close").href = file;
    find("#pier-png").href = file;
    find("#pier-scale").textContent = "h = " + pretty(720 / zoom) + " мм";
    const offset = pretty(step / 8) + " пикс.";
    lift.setAttribute("aria-valuetext", offset);
    find("#pier-offset").textContent = offset;
    find("#pier-mm").textContent = "Подъём на " + pretty(step / 8 * 1440 / (zoom * 432)) + " мм";
    find("#pier-height").textContent = pretty(0.75 * zoom) + " пикс.";
    find("#pier-count").textContent = String(count);
    column.forEach((color, i) => {
      const button = pixels.children[i];
      const label = "Строка " + (206 + i) + ", RGB " + color.join(" ");
      button.style.backgroundColor = rgb(color);
      button.title = label;
      button.setAttribute("aria-label", label);
    });
    select(row - 206, false);
  }

  for (let i = 0; i < 21; i++) {
    const button = document.createElement("button");
    button.type = "button";
    button.addEventListener("click", () => select(i, true));
    button.addEventListener("keydown", event => {
      const dest = {ArrowLeft: i - 1, ArrowRight: i + 1, Home: 0, End: 20}[event.key];
      if (dest !== undefined) {
        event.preventDefault();
        select(Math.max(0, Math.min(20, dest)), true);
      }
    });
    pixels.append(button);
  }
  lens.forEach((button, i) => button.addEventListener("click", () => {
    level = i;
    update();
  }));
  lift.addEventListener("input", update);
  update();
  find(".pier-panel").hidden = false;
})();
