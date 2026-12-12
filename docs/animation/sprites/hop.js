(() => {
  const root = document.querySelector("#termin-hop");
  if (!root) return;

  const find = selector => root.querySelector(selector);
  const slider = find('[type="range"]');
  const run = find(".hop-run");
  const slow = find(".hop-slow");
  const sdk = find(".hop-sdk");
  const sprite = find(".hop-sprite");
  const fmt = new Intl.NumberFormat("ru", {minimumFractionDigits: 2, maximumFractionDigits: 2});
  const frames = Array.from(root.querySelectorAll(".hop-track button"));
  let period = 0;
  let request = null;

  for (const [index, frame] of frames.entries()) {
    const start = period;
    const duration = Number(frame.dataset.ms);
    const title = "Кадр " + index + ", " + frame.dataset.name + ", " + duration + " мс";
    frame.style.flexGrow = String(duration);
    frame.setAttribute("aria-label", title);
    frame.title = title;
    frame.addEventListener("click", () => {
      stop();
      render(start + duration / 2);
    });
    period += duration;
  }

  function sample(ms, floatStep) {
    // The scene passes one float dt. The asset stores cumulative double boundaries.
    let remaining = floatStep ? Math.fround(ms / 1000) : ms;
    let jump = 1;
    const events = [];
    while (true) {
      let at = 0;
      for (const [index, frame] of frames.entries()) {
        const {marker, ms: duration} = frame.dataset;
        if (marker) events.push(marker);
        const end = at + Number(duration) / (floatStep ? 1000 : 1);
        const step = end - at;
        if (remaining < step) return {index, events, jump};
        remaining -= step;
        at = end;
      }
      jump += 1;
    }
  }

  function render(ms) {
    const {index, events, jump} = sample(ms, sdk.checked);
    const current = frames[index].dataset;
    const time = fmt.format(ms / 1000) + " с";
    const caption = "Кадр " + index + " · " + current.name;
    slider.valueAsNumber = ms;
    slider.setAttribute("aria-valuetext", time + ". " + caption);
    for (const frame of frames) frame.setAttribute("aria-pressed", String(frame === frames[index]));
    sprite.style.backgroundPositionX = (Number(current.cell) * 25) + "%";
    find(".hop-frame").textContent = caption;
    find(".hop-time").textContent = time + " · прыжок " + jump;
    find(".hop-events").textContent = events.length ? events.join(" → ") : "Событий ещё нет";
  }

  function stop() {
    cancelAnimationFrame(request);
    request = null;
    run.textContent = "Показать два прыжка";
  }

  run.addEventListener("click", () => {
    if (request !== null) {
      stop();
      return;
    }
    run.textContent = "Остановить";
    let last = performance.now();
    let elapsed = 0;
    const end = Number(slider.max);
    render(0);
    function tick(now) {
      elapsed += Math.max(0, now - last) / (slow.checked ? 4 : 1);
      last = now;
      render(Math.min(end, Math.floor(elapsed / 10) * 10));
      if (elapsed < end) request = requestAnimationFrame(tick);
      else stop();
    }
    request = requestAnimationFrame(tick);
  });

  sdk.addEventListener("change", () => render(slider.valueAsNumber));
  slider.addEventListener("input", () => {
    stop();
    render(slider.valueAsNumber);
  });
  document.addEventListener("visibilitychange", () => {
    if (document.hidden) stop();
  });
  render(slider.valueAsNumber);
  root.hidden = false;
})();
