(() => {
  "use strict";
  const atlas = document.getElementById("package-atlas");
  const {start, length, entries} = terminPortIndex;
  const byId = id => atlas.querySelector("#pkg-" + id);
  const number = n => n.toLocaleString("ru-RU");
  const files = [
    {path: "Заголовок и индекс", begin: 0, size: start},
    ...entries.map(f => ({...f, begin: start + f.offset})),
  ];
  const map = byId("map");
  const select = byId("file");
  const address = byId("address");
  const slider = byId("slider");
  const strip = 32768, left = 51, width = 392, step = 18;
  const x = fraction => left + width * fraction / strip;
  const y = line => 4 + line * step;
  const color = {
    builtin_shaders: "#90a8eb", "manifest.json": "#fab17b", scenes: "#80e3c2",
    shaders: "#3d8ba1", materials: "#c496de", modules: "#c496de", meshes: "#c496de",
  };
  const rects = [];
  function svg(name, attrs) {
    const element = document.createElementNS("http://www.w3.org/2000/svg", name);
    for (const [k,v] of Object.entries(attrs)) element.setAttribute(k, v);
    map.append(element);
    return element;
  }
  for (let line = 0; line * strip < length; ++line) {
    svg("text", {x: 40, y: y(line) + 11, "text-anchor": "end",
      fill: "#dce4ef", "font-size": 13}).textContent = line * 32;
    svg("rect", {x: left, y: y(line), width, height: 14, fill: "#25394e"});
  }
  files.forEach((f, index) => {
    select.add(new Option(f.path, index));
    const pieces = [];
    let pos = f.begin;
    while (pos < f.begin + f.size) {
      const row = Math.floor(pos / strip);
      const end = Math.min(f.begin + f.size, (row + 1) * strip);
      pieces.push(svg("rect", {
        x: x(pos % strip), y: y(row), width: (end - pos) / strip * width, height: 14,
        fill: color[f.path.split("/")[0]] || "#e9c769",
        stroke: "#172737", "stroke-width": 0.6,
      }));
      pos = end;
    }
    rects.push(pieces);
  });
  const point = svg("line", {stroke: "#101922", "stroke-width": 3});
  const tip = svg("line", {stroke: "#fff", "stroke-width": 1.3});
  let last = -1;
  function show(offset) {
    const index = files.findIndex(f => offset < f.begin + f.size);
    const file = files[index];
    if (last !== index) {
      for (const r of rects[last] || []) r.setAttribute("stroke", "#172737");
      for (const r of rects[index]) r.setAttribute("stroke", "#fff");
      last = index;
      select.value = String(index);
      byId("path").textContent = file.path;
      byId("bounds").textContent = number(file.begin) + " … " + number(file.begin + file.size - 1);
      byId("begin").textContent = index ? number(file.offset) : "до данных";
      byId("size").textContent = number(file.size);
      byId("hash").textContent = file.sha256 || "В индексе нет хеша для самого индекса.";
    }
    const row = Math.floor(offset / strip);
    for (const line of [point, tip]) {
      line.setAttribute("x1", x(offset % strip));
      line.setAttribute("x2", x(offset % strip));
      line.setAttribute("y1", y(row) - 2);
      line.setAttribute("y2", y(row) + 16);
    }
    slider.value = address.value = String(offset);
    slider.setAttribute("aria-valuetext", number(offset) + ", " + file.path);
    byId("within").textContent = number(offset - file.begin);
  }
  address.max = slider.max = String(length - 1);
  select.addEventListener("change", () => show(files[select.selectedIndex].begin));
  slider.addEventListener("input", () => show(Number(slider.value)));
  address.addEventListener("input", () => {
    if (address.value && address.validity.valid) show(address.valueAsNumber);
  });
  address.addEventListener("change", () => show(Number(slider.value)));
  for (const button of atlas.querySelectorAll("button[data-jump]")) {
    button.addEventListener("click", () => {
      const prefix = button.dataset.jump;
      show(prefix === "end" ? length - 1 : files.find(f => f.path.startsWith(prefix)).begin);
    });
  }
  map.addEventListener("click", event => {
    const p = new DOMPoint(event.clientX, event.clientY).matrixTransform(map.getScreenCTM().inverse());
    const row = Math.floor((p.y - y(0)) / step);
    if (row < 0 || p.x < left || p.x >= left + width) return;
    const value = row * strip + Math.floor((p.x - left) / width * strip);
    if (value < length) show(value);
  });
  atlas.hidden = false;
  show(files.find(f => f.path.startsWith("scenes/")).begin);
})();
