(() => {
  "use strict";

  // The axes of the disk are parallel to camera X and Z. The viewport starts at (100, 50).
  function project(mode, distance, degrees) {
    const perspective = mode !== "ortho";
    const scale = perspective ? 1 / (2 * distance * Math.tan(degrees * Math.PI / 360)) : 0;
    const dx = perspective ? (mode === "vertical" ? 400 : 800) * scale : 40;
    const dz = perspective ? (mode === "horizontal" ? 800 : 400) * scale : 40;
    const depth = perspective ? 1.1 * (1 - 1 / distance) : (distance - 1) / 10;
    return { x: 500 + 2 * dx, y: 250 - dz, dx, dz, depth };
  }

  const root = document.querySelector("#termin-field-view");
  if (!root) return;

  const form = root.querySelector("form");
  const { projection, distance, angle } = form.elements;
  const grid = root.querySelector("#field-grid");
  const disc = root.querySelector(".field-disc");
  const point = root.querySelector(".field-point");
  const offset = root.querySelector(".field-offset");
  const reading = root.querySelector(".field-reading");
  const pretty = value => String(+value.toFixed(2));

  function render() {
    const mode = projection.value;
    const {x, y, dx, dz, depth} = project(mode, +distance.value, +angle.value);
    const u = x - 100, v = y - 50;
    grid.setAttribute("width", dx);
    grid.setAttribute("height", dz);
    grid.querySelector("path").setAttribute("d", "M0 " + dz + " V0 H" + dx);
    disc.setAttribute("transform", "translate(" + u + " " + v + ") scale(" + dx + " " + dz + ")");
    point.setAttribute("cx", u);
    point.setAttribute("cy", v);
    offset.setAttribute("d", "M400 200 H" + u + " V" + v);
    angle.disabled = mode === "ortho";
    root.querySelector("#field-y").value = distance.value;
    root.querySelector("#field-fov").value = angle.disabled ? "—" : angle.value + "°";
    const visible = u < 800 && v >= 0;
    reading.textContent = [
      "Центр (" + pretty(x) + ", " + pretty(y) + ")" + (visible ? "" : " за кадром"),
      "диск " + pretty(dx) + " × " + pretty(dz) + " пикс.",
      "глубина " + (+depth.toFixed(4)),
    ].join(" · ");
  }

  form.addEventListener("input", render);
  form.addEventListener("reset", () => requestAnimationFrame(render));
  render();
  root.hidden = false;
})();
