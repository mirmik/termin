(() => {
  const panel = document.getElementById("pier-rail");
  if (!panel) return;
  const get = name => panel.querySelector("#rail-" + name);
  const target = get("step");
  const places = [...panel.querySelectorAll(".rail-place button")];
  const fmt = new Intl.NumberFormat("ru", {maximumFractionDigits: 6});
  const x = mm => 48 + mm * 1.6;
  const y = mm => 303 - mm * .64;
  let readings;

  function choose(origin) {
    readings = Array.from({length: 251}, (_, mm) => {
      const local = Math.fround(mm / 1000);
      const native = origin + local;
      return {
        mm,
        world: (Math.fround(native) - origin) * 1000,
        relative: (native - origin) * 1000,
      };
    });
    places.forEach(b => b.setAttribute("aria-pressed", String(+b.value === origin)));
    const count = new Set(readings.map(row => row.world)).size;
    get("count").textContent = count + " из 251";
    get("curve").setAttribute("d", readings.map(({mm, world}, i) =>
      (i === 0 ? "M" : "L") + x(mm) + " " + y(world)).join(""));
    update();
  }

  function update() {
    const {mm, relative, world} = readings[target.valueAsNumber];
    get("back").disabled = mm === 0;
    get("next").disabled = mm === 250;
    get("mm").value = mm + " мм";
    target.setAttribute("aria-valuetext", mm + " мм");
    get("head").setAttribute("transform", "translate(" + x(relative) + " 0)");
    get("read").setAttribute("transform", "translate(" + x(world) + " 0)");
    get("guide").setAttribute("d", "M" + x(mm) + " 141v162");
    for (const [id, value] of [["local", relative], ["sample", world]]) {
      get(id).setAttribute("cx", x(mm));
      get(id).setAttribute("cy", y(value));
    }
    get("world").textContent = fmt.format(world) + " мм";
    get("relative").textContent = fmt.format(relative) + " мм";
  }

  for (const button of places) button.addEventListener("click", () => choose(+button.value));
  target.addEventListener("input", update);
  get("back").addEventListener("click", () => { target.stepDown(); update(); });
  get("next").addEventListener("click", () => { target.stepUp(); update(); });

  const overlay = get("touch");
  function move(event) {
    const p = new DOMPoint(event.clientX, event.clientY).matrixTransform(overlay.getScreenCTM().inverse());
    target.valueAsNumber = Math.max(0, Math.min(250, Math.round((p.x - 48) / 1.6)));
    update();
  }
  overlay.addEventListener("pointerdown", event => {
    if (!event.isPrimary || event.button !== 0) return;
    overlay.setPointerCapture(event.pointerId);
    move(event);
  });
  overlay.addEventListener("pointermove", event => {
    if (overlay.hasPointerCapture(event.pointerId)) move(event);
  });
  choose(1000000);
  panel.hidden = false;
})();
