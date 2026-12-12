(() => {
  "use strict";

  // The recorded panel faces −Y. This family of parallel rays starts at (x, 0, z).
  function project(x, z) {
    const u = x / 1.35 + .5;
    const v = .5 - (z - 1.55) / .9;
    return {u, v, inside: u >= 0 && u <= 1 && v >= 0 && v <= 1};
  }

  const root = document.querySelector("#termin-plane");
  if (!root) return;
  const find = selector => root.querySelector(selector);
  const form = find("form");
  const {worldX, worldZ} = form.elements;
  const plane = find(".projection");
  const marker = find(".pointer");
  const image = find("img");
  const decimal = new Intl.NumberFormat("ru-RU", {maximumFractionDigits: 4});
  const pixel = new Intl.NumberFormat("ru-RU", {maximumFractionDigits: 1});

  function update() {
    const x = worldX.valueAsNumber, z = worldZ.valueAsNumber;
    const {u, v, inside} = project(x, z);
    find("#panel-x").value = decimal.format(x);
    find("#panel-z").value = decimal.format(z);
    find("#panel-uv").value = decimal.format(u) + " × " + decimal.format(v);
    find("#panel-xy").value = pixel.format(u * 768) + " × " + pixel.format(v * 512);
    find("#panel-inside").value = inside ? "Внутри" : "За краем";
    root.classList.toggle("outside", !inside);
    // The texture occupies the central 80% of the plotting area on both axes.
    marker.style.left = (10 + 80 * u) + "%";
    marker.style.top = (10 + 80 * v) + "%";
  }

  function place(u, v) {
    worldX.valueAsNumber = (u - .5) * 1.35;
    worldZ.valueAsNumber = 1.55 + (.5 - v) * .9;
    update();
  }

  function point(event) {
    const rect = image.getBoundingClientRect();
    if (rect.width && rect.height) {
      place((event.clientX - rect.left) / rect.width, (event.clientY - rect.top) / rect.height);
    }
  }

  form.addEventListener("input", update);
  for (const button of form.querySelectorAll("button[data-xy]")) {
    button.addEventListener("click", () => {
      const [x, y] = button.dataset.xy.split(",").map(Number);
      place(x / 768, y / 512);
    });
  }
  plane.addEventListener("pointerdown", event => {
    if (!event.isPrimary || event.button !== 0) return;
    plane.setPointerCapture(event.pointerId);
    point(event);
  });
  plane.addEventListener("pointermove", event => {
    if (plane.hasPointerCapture(event.pointerId)) point(event);
  });
  image.draggable = false;
  update();
  marker.hidden = false;
  form.hidden = false;
  root.classList.add("ready");
})();
