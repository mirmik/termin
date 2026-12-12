(() => {
  const panel = document.getElementById("carriage");
  if (!panel) return;
  const get = name => panel.querySelector("#car-" + name);
  const number = new Intl.NumberFormat("ru", {minimumFractionDigits: 2, maximumFractionDigits: 2});
  const xy = pair => pair.map(value => number.format(value)).join(" · ");
  const shift = point => "translate(" + point.map(v => v + .5).join(" ") + ")";
  const set = (element, attrs) => {
    for (const [key, value] of Object.entries(attrs)) element.setAttribute(key, value);
  };
  const presets = [...panel.querySelectorAll(".car-stages button")];
  const lenses = [...panel.querySelectorAll(".car-lenses button")];
  let stage = "initial";
  let focus = "wide";
  let shade = get("shade").checked;

  function render() {
    const {size, selected, carriage, p1, center, ring, strips} = terminPositionerSamples[stage];
    const [width, height] = size;
    const source = "positioner-" + stage + ".png";
    const tip = focus === "p1";
    const point = (tip ? p1 : carriage).slice(-2);
    const measured = tip ? ring : center;
    const delta = Math.hypot(point[0] - measured[0], point[1] - measured[1]);
    const scale = focus === "wide" ? 4 : 1;
    const w = 24 * scale, h = 20 * scale;
    const x = Math.round(point[0] + .5 - w / 2);
    const y = Math.round(point[1] + .5 - h / 2);

    for (const btn of presets) btn.setAttribute("aria-pressed", String(btn.value === stage));
    for (const btn of lenses) btn.setAttribute("aria-pressed", String(btn.value === focus));
    set(get("full"), {viewBox: [0, 0, width, height].join(" ")});
    set(get("zoom"), {viewBox: [x, y, w, h].join(" ")});
    for (const image of panel.querySelectorAll("image")) set(image, {href: source, width, height});
    set(get("area"), {x, y, width: w, height: h});
    set(get("projected"), {transform: shift(point) + " scale(" + scale + ")"});
    set(get("observed"), {transform: shift(measured) + " scale(" + scale + ")"});
    get("grid").setAttribute("opacity", focus === "wide" ? 0 : .16);
    get("mask").setAttribute("d", "M0 0H" + width + "V" + height + "H0Z" + strips.map(
      ([x, y, length]) => "M" + x + " " + y + "h" + length + "v1h-" + length + "Z"
    ).join(""));
    get("shade").disabled = tip;
    get("shade").checked = !tip && shade;
    get("mask").setAttribute("opacity", !tip && get("shade").checked ? .89 : 0);

    get("name").textContent = tip ? "Точка P1" : "Начало Z lift";
    get("what").textContent = tip ? "Центр рамки кольца" : "Среднее по синему";
    get("point").textContent = xy(point);
    get("center").textContent = xy(measured);
    get("world").textContent = xy((tip ? p1 : carriage).slice(0, 3)) + " м";
    get("error").textContent = number.format(delta) + " пикс.";
    get("pixels").textContent = tip ? "По границам малинового кольца" : "Синих пикселей — " + selected.toLocaleString("ru");
    get("open").href = source;
    get("open").textContent = "PNG, " + width + " × " + height;
    get("caption").textContent = {
      initial: "В исходном ракурсе правая стойка закрывает часть каретки.",
      azimuth: "Платформа повернулась на 90°. Щуп теперь виден слева.",
      lift: "При подъёме на метр на снимке изменились обе координаты.",
      camera: "Камера обошла станок. Мировые координаты каретки и P1 прежние.",
      resize: "Изменился только размер окна. В кадре прибавилось 519 синих пикселей.",
    }[stage];
  }
  for (const btn of presets) btn.addEventListener("click", () => { stage = btn.value; render(); });
  for (const btn of lenses) btn.addEventListener("click", () => { focus = btn.value; render(); });
  get("shade").addEventListener("change", () => { shade = get("shade").checked; render(); });
  render();
  panel.hidden = false;
})();
