(() => {
  const box = document.querySelector(".cutters");
  if (!box) return;
  const get = selector => box.querySelector(selector);
  const number = x => String(x).replace(".", ",");
  const mode = get("#cut-mode");
  const tickButtons = Array.from(box.querySelectorAll("[data-dt]"));
  const state = hz => ({hz, x: 0, pending: 0, count: 0, dt: null});
  let north, south, time, frame;

  // All intervals and scales in this diagram are exact binary fractions.
  function advance(boat, seconds, branch) {
    boat.count = 0;
    boat.dt = null;
    if (branch === "inactive") return;
    boat.dt = branch === "paused" ? 0 : seconds;
    boat.pending += boat.dt;
    if (branch === "paused") return;
    boat.count = Math.min(1024, Math.floor(boat.pending * boat.hz));
    const spent = boat.count / boat.hz;
    boat.pending -= spent;
    boat.x += 4 * spent;
  }

  const x = meters => 120 + 38 * meters;
  function paint() {
    function show(boat, name, y) {
      get("#launch-" + name).setAttribute("transform", "translate(" + x(boat.x) + " " + y + ")");
      const cells = box.querySelectorAll(".cut-" + name);
      cells[1].textContent = boat.count;
      cells[2].textContent = boat.dt === null ? "—" : number(boat.dt);
      cells[3].textContent = number(boat.x);
      cells[4].textContent = number(boat.pending);
    }
    show(north, "north", 182);
    show(south, "south", 314);
    const rest = get("#launch-rest");
    const goal = x(south.x + 4 * south.pending);
    rest.setAttribute("visibility", south.pending ? "visible" : "hidden");
    rest.children[0].setAttribute("d", "M" + x(south.x) + " 265H" + goal);
    rest.children[1].setAttribute("d", "M" + goal + " 260v10");
    get("#launch-label").textContent = "Путь от носа судна. Север прошёл " + number(north.x) +
      " м, Юг прошёл " + number(south.x) + " м. Отложено " + number(4 * south.pending) + " м.";
    get("#cut-status").textContent = "Кадр " + frame + " · " + number(time) + " с";
    for (const button of tickButtons) button.disabled = time + Number(button.dataset.dt) > 4;
  }

  function tick(seconds) {
    advance(north, seconds, "play");
    advance(south, seconds, mode.value);
    time += seconds;
    ++frame;
    paint();
  }
  function reset() {
    mode.value = "play";
    north = state(64);
    south = state(2048);
    frame = time = 0;
    paint();
  }
  for (const button of tickButtons)
    button.addEventListener("click", () => tick(Number(button.dataset.dt)));
  get("#cut-reset").addEventListener("click", reset);
  get(".cut-buttons").hidden = false;
  reset();
  tick(1);
})();
