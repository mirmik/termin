(() => {
  const panel = document.getElementById("port-glint");
  if (!panel) return;
  const get = name => panel.querySelector("#glint-" + name);
  const height = get("height");
  const buttons = panel.querySelectorAll("button");
  const toggle = panel.querySelector('input[type="checkbox"]');
  const level = -0.60, lamp = [1.05, 0.95, 1.45], eye = [-3.46, 6.50];
  const dx = lamp[0] - eye[0], dy = lamp[1] - eye[1];
  const width = Math.hypot(dx, dy);
  const scale = 49, origin = 56, line = 363;
  const fx = origin + width * scale, fy = (lamp[2] - level) * scale;
  const fmt = (v, n = 2) => v.toFixed(n).replace(".", ",").replace("-", "−");
  function paint() {
    const z = height.valueAsNumber / 100;
    const a = z - level, b = lamp[2] - level;
    const t = a / (a + b);
    const x = origin + width * scale * t, y = line - scale * a;
    const angle = Math.atan2(width, a + b);
    const ax = 23 * Math.sin(angle), ay = 23 * Math.cos(angle);
    const result = [eye[0] + dx * t, eye[1] + dy * t, level];
    get("ray").setAttribute("d", "M" + origin + " " + y + " L" + x + " " + line + " L" + fx + " " + (line - fy));
    get("mirror").setAttribute("d", "M" + x + " " + line + " L" + fx + " " + (line + fy));
    get("normal").setAttribute("d", "M" + x + " " + (line - 65) + " v82");
    get("angles").setAttribute("d", "M" + (x-ax) + " " + (line-ay) + " A23 23 0 0 1 " + (x+ax) + " " + (line-ay));
    get("dot").setAttribute("transform", "translate(" + x + " " + line + ")");
    get("observer").setAttribute("transform", "translate(" + origin + " " + y + ")");
    get("z").textContent = fmt(z);
    height.setAttribute("aria-valuetext", fmt(z) + " по оси Z");
    get("point").textContent = result.map(v => fmt(v, 3)).join("   ");
    get("length").textContent = fmt(t * width) + " из " + fmt(width);
    get("angle").textContent = fmt(angle * 180 / Math.PI, 1) + "°";
    for (const button of buttons) button.setAttribute("aria-pressed", String(button.value === height.value));
    get("virtual").setAttribute("visibility", toggle.checked ? "visible" : "hidden");
  }
  height.addEventListener("input", paint);
  for (const button of buttons) button.addEventListener("click", () => {
    height.value = button.value;
    paint();
  });
  toggle.addEventListener("change", paint);
  paint();
  panel.hidden = false;
})();
