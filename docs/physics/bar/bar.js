(() => {
  "use strict";

  // Unit section, length 4, mass 12, Izz = 17. One world-space impulse (0, 17, 0).
  function state(x, t) {
    const spin = x - 2;
    const angle = spin * t;
    const u = Math.cos(angle), v = Math.sin(angle);
    const cy = 17 / 12 * t;
    return {
      angle, spin, cx: 2, cy, ox: 2 - 2 * u, oy: cy - 2 * v,
      vx: 2 * spin * v, vy: 17 / 12 - 2 * spin * u
    };
  }

  const root = document.querySelector("#termin-bar");
  if (!root) return;
  const field = name => root.querySelector("#bar-" + name);
  const position = field("x"), time = field("time"), play = field("play");
  const controls = [...root.querySelectorAll(".bar-buttons button")];
  const format = new Intl.NumberFormat("ru-RU", {maximumFractionDigits: 3});
  const number = x => format.format(Math.abs(x) < 0.0005 ? 0 : x).replace("-", "−");
  const coordX = x => 95 + 60 * x;
  const coordY = y => 313 - 60 * y;
  const point = (x, y) => coordX(x) + "," + coordY(y);
  const move = (element, x, y, angle = 0) => {
    element.setAttribute("transform", "translate(" + point(x, y) + ") rotate(" + (-angle * 180 / Math.PI) + ")");
  };
  let path = [];
  let frame = null;
  let startTime = 0;

  function redraw() {
    const x = Number(position.value), tick = Number(time.value), t = tick / 60;
    const {cx, cy, ox, oy, spin, angle, vx, vy} = state(x, t);
    move(field("body"), cx, cy, angle);
    move(field("center"), cx, cy);
    move(field("origin"), ox, oy);
    field("origin-path").setAttribute("d", "M" + path.slice(0, tick + 1).join("L"));
    field("center-path").setAttribute("d", "M215 313L" + point(cx, cy));
    field("t-n").textContent = number(t);
    time.setAttribute("aria-valuetext", number(t) + " с");
    field("coords-c").textContent = "X " + number(cx) + " · Y " + number(cy);
    field("coords-o").textContent = "X " + number(ox) + " · Y " + number(oy);
    field("speed").textContent = "Vx " + number(vx) + " · Vy " + number(vy);
    field("spin").textContent = number(spin) + " рад/с";
  }

  function updateImpulse() {
    const x = Number(position.value);
    path = Array.from({length: 121}, (_, tick) => {
      const {ox, oy} = state(x, tick / 60);
      return point(ox, oy);
    });
    controls.forEach(button => button.setAttribute("aria-pressed", String(x === Number(button.value))));
    field("x-n").textContent = number(x);
    move(field("push"), x, 0);
    field("trail").setAttribute("d", "M" + path.join("L"));
    redraw();
  }

  function stop() {
    if (frame !== null) cancelAnimationFrame(frame);
    frame = null;
    play.textContent = "Показать движение";
  }

  function animate(now) {
    const tick = Math.max(0, Math.min(120, Math.floor((now - startTime) * .06)));
    time.value = String(tick);
    redraw();
    if (tick >= 120) stop();
    else frame = requestAnimationFrame(animate);
  }

  play.addEventListener("click", () => {
    if (frame !== null) return stop();
    if (Number(time.value) >= 120) time.value = "0";
    startTime = performance.now() - Number(time.value) * 1000 / 60;
    play.textContent = "Остановить";
    frame = requestAnimationFrame(animate);
  });
  time.addEventListener("input", () => { stop(); redraw(); });
  position.addEventListener("input", updateImpulse);
  controls.forEach(button => button.addEventListener("click", () => {
    position.value = button.value;
    updateImpulse();
  }));
  document.addEventListener("visibilitychange", () => { if (document.hidden) stop(); });
  updateImpulse();
  root.hidden = false;
})();
