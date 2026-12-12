(() => {
  "use strict";

  // Times are in 1/24 s here, so both sides of a key are unambiguous.
  function sample(tick, method, repeat) {
    const local = repeat ? ((tick % 48) + 48) % 48 : tick;
    if (local <= 0) return 0;
    if (local >= 48) return 4;
    if (method === "step") return local < 24 ? 0 : 3;
    return local < 24 ? local / 8 : 3 + (local - 24) / 24;
  }

  const root = document.querySelector("#termin-clip-timeline");
  if (!root) return;

  const find = selector => root.querySelector(selector);
  const x = t => 193 + 137 * t / 24;
  const y = position => 244 - position * 52;
  const form = find("form");
  const {tick, repeat, methodName} = form.elements;
  const fmt = new Intl.NumberFormat("ru-RU", {maximumFractionDigits: 4});
  const controls = form.querySelectorAll("button");

  // Split the path at jumps so there is no invented motion across the wrap.
  function path(method, loop) {
    let curve = "";
    for (let a = -24; a < 72; a += 24) {
      const start = sample(a, method, loop);
      const end = sample(a + 24, method, loop);
      const limit = method === "step" ? start : loop && end === 0 ? 4 : end;
      curve += "M" + x(a) + " " + y(start) + "L" + x(a + 24) + " " + y(limit);
    }
    return curve;
  }

  function render() {
    const t = tick.valueAsNumber;
    const method = methodName.value;
    const loop = repeat.checked;
    const raw = sample(t, method, false);
    const played = sample(t, method, loop);
    find(".sample-raw").setAttribute("d", path(method, false));
    find(".sample-play").setAttribute("d", path(method, loop));
    find(".sample-period").setAttribute("opacity", loop ? 1 : 0);
    find(".sample-cursor").setAttribute("transform", "translate(" + x(t) + " 0)");
    for (const [label, value] of [["a", raw], ["b", played]]) {
      const marker = find(".sample-" + label);
      marker.setAttribute("cx", x(t));
      marker.setAttribute("cy", y(value));
    }
    find("#sample-track").value = "X = " + fmt.format(raw);
    find("#sample-node").value = "X = " + fmt.format(played);
    const seconds = fmt.format(t / 24) + " с";
    find("#sample-seconds").value = seconds;
    tick.setAttribute("aria-valuetext", seconds);
    for (const button of controls) {
      const next = t + Number(button.dataset.increment || 0);
      button.disabled = next < Number(tick.min) || next > Number(tick.max);
    }
  }

  for (const button of controls) {
    button.addEventListener("click", () => {
      tick.valueAsNumber = button.dataset.time !== undefined
        ? Number(button.dataset.time)
        : tick.valueAsNumber + Number(button.dataset.increment);
      render();
    });
  }
  form.addEventListener("input", render);
  render();
  root.hidden = false;
})();
