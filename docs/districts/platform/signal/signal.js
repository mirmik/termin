(() => {
  const box = document.getElementById("port-signal");
  const find = selector => box.querySelector(selector);
  const height = find("#light-height");
  const zoom = find("#light-zoom");
  const cutoff = find("#light-cutoff");
  const modes = [...box.querySelectorAll("[data-mode]")];
  const presets = [...box.querySelectorAll("[data-h]")];
  const views = [...box.querySelectorAll(".light-optics > div")];
  const fmt = value => value.toLocaleString("ru-RU");
  const area = 123 * 65 * 3;
  const corner = 205.7884018218;
  let mode = 0;
  let data;

  function show() {
    const n = portSignals.frames.length - 1 - Number(height.value);
    const [h, hits, counts] = portSignals.frames[n];
    const crop = (540 - h) / 2;
    const top = Math.max(0, Math.floor(h / 2) - 124);
    const x = zoom.checked ? 51 : 0;
    const y = zoom.checked ? Math.max(0, Math.floor(corner - crop) - top - 4) : 0;
    const w = zoom.checked ? 21 : 123;
    const rows = zoom.checked ? 9 : 65;
    const limit = Number(cutoff.checked);
    const mark = find(".light-detail");
    mark.style.left = (300 + x) / 960 * 100 + "%";
    mark.style.top = (top + crop + y) / 540 * 100 + "%";
    mark.style.width = w / 960 * 100 + "%";
    mark.style.height = rows / 540 * 100 + "%";
    box.style.setProperty("--blind", crop / 540 * 100 + "%");
    find("#light-size").textContent = "960 × " + h;
    height.setAttribute("aria-valuetext", h + " пикселей");
    find("#light-down").disabled = height.value === height.min;
    find("#light-up").disabled = height.value === height.max;
    find("#light-hits").textContent = fmt(hits);
    for (const b of presets) b.setAttribute("aria-pressed", String(+b.dataset.h === h));
    for (const b of modes) b.setAttribute("aria-pressed", String(+b.dataset.mode === mode));

    for (const [i, view] of views.entries()) {
      const canvas = view.querySelector("canvas");
      canvas.width = w;
      canvas.height = rows;
      const image = new ImageData(w, rows);
      const base = (n * 3 + i) * 2 * area;
      for (let j = 0; j < rows; j++) {
        for (let k = 0; k < w; k++) {
          const pos = base + ((y + j) * 123 + x + k) * 3;
          const target = 4 * (j * w + k);
          let delta = 0;
          for (let c = 0; c < 3; c++) {
            const on = data[pos + c], off = data[pos + area + c];
            delta = Math.max(delta, Math.abs(on - off));
            image.data[target + c] = mode === 1 ? off : on;
          }
          if (mode === 2) image.data.set(delta > limit ? [255, 222, 90] : [21, 44, 58], target);
          image.data[target + 3] = 255;
        }
      }
      canvas.getContext("2d").putImageData(image, 0, 0);
      const label = view.querySelector("strong").textContent;
      const count = counts[i][limit];
      view.querySelector("output").textContent = fmt(count);
      canvas.setAttribute("aria-label", label + ", " + modes[mode].textContent +
        ". Изменившихся пикселей во всём кадре — " + fmt(count));
    }
  }

  async function load() {
    const packed = Uint8Array.from(atob(portSignals.rgb), ch => ch.charCodeAt(0));
    const stream = new Blob([packed]).stream().pipeThrough(new DecompressionStream("gzip"));
    data = new Uint8Array(await new Response(stream).arrayBuffer());
    if (data.length !== portSignals.frames.length * 3 * 2 * area) throw Error("Incomplete RGB table");
    height.max = String(portSignals.frames.length - 1);
    height.addEventListener("input", show);
    find("#light-down").onclick = () => { height.stepDown(); show(); };
    find("#light-up").onclick = () => { height.stepUp(); show(); };
    for (const b of modes) b.onclick = () => { mode = Number(b.dataset.mode); show(); };
    for (const b of presets) b.onclick = () => {
      const n = portSignals.frames.findIndex(row => row[0] === Number(b.dataset.h));
      height.value = height.max - n;
      show();
    };
    zoom.onchange = show;
    cutoff.onchange = show;
    show();
    find(".light-state").hidden = true;
    find(".light-lab").hidden = false;
    box.classList.add("ready");
  }

  load().catch(error => {
    find(".light-state").textContent = "Не удалось распаковать замеры. Основные результаты есть в таблице ниже.";
    console.error("Port resize study", error);
  });

  // Coordinates from the projected bottom edges of Beacon5 at the top face of Beacon4.
  const panel = document.getElementById("port-density");
  const buttons = [...panel.querySelectorAll("button")];
  const grid = panel.querySelector("#light-grid");
  const left = .4067336776, right = 1.7843348413;
  const x = 1.3905625197, y = corner - 205.5;
  panel.querySelector("#light-pane").setAttribute("d",
    "M" + left*320 + " 0 L" + x*320 + " " + y*320 + " L" + right*320 + " 0Z");
  function paint(d) {
    grid.replaceChildren();
    const step = 320 / d;
    let hits = 0;
    function put(tag, attrs) {
      const el = document.createElementNS("http://www.w3.org/2000/svg", tag);
      for (const [name, value] of Object.entries(attrs)) el.setAttribute(name, value);
      grid.append(el);
    }
    for (let i = 0; i < 2*d; ++i) {
      for (let j = 0; j < d; ++j) {
        const a = (i + .5)/d, b = (j + .5)/d;
        const lamp = b < y && a > left + (x-left)*b/y && a < right + (x-right)*b/y;
        if (lamp) ++hits;
        put("rect", {x:i*step, y:j*step, width:step, height:step, fill:"none", stroke:"#502318", "stroke-opacity":.38});
        put("circle", {cx:a*320, cy:b*320, r:8, fill:lamp ? "#164652" : "#fffbf6", stroke:"#221011", "stroke-width":2});
      }
    }
    buttons.forEach((b, i) => b.setAttribute("aria-pressed", String(i+1 === d)));
    panel.querySelector(".light-reading").textContent =
      "Буфер " + (960*d) + " × " + (129*d) + " · В фонарь попало " + hits + " из " + 2*d*d;
  }
  buttons.forEach((b, i) => b.onclick = () => paint(i + 1));
  paint(2);
  panel.hidden = false;
})();
