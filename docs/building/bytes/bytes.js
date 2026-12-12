(() => {
  const panel = document.getElementById("elf-bytes");
  if (!panel || typeof terminBinaries === "undefined") return;
  const builds = panel.querySelectorAll("button[data-build]");
  const sources = {first: firstBinaries, second: terminBinaries};
  let files;
  const select = panel.querySelector("select");
  const parts = [...panel.querySelectorAll("button[data-piece]")];
  const range = panel.querySelector("input");
  const scale = panel.querySelector("#elf-scale");
  const grid = panel.querySelector(".elf-rows");
  const prev = panel.querySelector("#elf-prev");
  const next = panel.querySelector("#elf-next");
  const number = n => n.toLocaleString("ru-RU");
  const count = runs => runs.reduce((n, [, size]) => n + size, 0);
  const bytes = 16, lines = 8;
  let file;
  let active;
  let positions;
  function switchBuild(key) {
    const target = file?.target ?? "_robotics_native";
    const section = active ?? ".dynstr";
    for (const button of builds) {
      button.setAttribute("aria-pressed", String(button.dataset.build === key));
    }
    files = sources[key].files;
    select.replaceChildren();
    for (const changed of [true, false]) {
      const group = document.createElement("optgroup");
      group.label = changed ? "Копии различаются" : "Копии совпадают";
      files.forEach((f, index) => {
        if ((f.before !== f.after) === changed) group.append(new Option(f.name, index));
      });
      if (group.children.length) select.append(group);
    }
    select.value = files.findIndex(row => row.target === target);
    selectFile(section);
  }

  function locate(left, width, name) {
    const bar = document.createElement("i");
    bar.className = name;
    bar.style.left = (100 * left / file.size) + "%";
    bar.style.width = (100 * width / file.size) + "%";
    scale.append(bar);
  }

  function show() {
    const first = Number(range.value) * bytes;
    const end = Math.min(file.size, first + lines * bytes);
    range.setAttribute("aria-valuetext", "С байта " + first);
    prev.disabled = first === 0;
    next.disabled = end === file.size;
    scale.replaceChildren();
    for (const [part, [offset, size]] of Object.entries(file.sections)) {
      locate(offset, size, part === active ? "chosen" : "section");
    }
    for (const runs of Object.values(file.changes)) {
      for (const [offset, size] of runs) locate(offset, size, "mark");
    }
    locate(first, end - first, "view");
    let changes = 0;
    grid.replaceChildren();
    for (let start = first; start < end; start += bytes) {
      const row = document.createElement("div");
      const address = document.createElement("span");
      address.textContent = number(start);
      row.append(address);
      for (let j = start; j < Math.min(end, start + bytes); j++) {
        const cell = document.createElement("i");
        const changed = positions.has(j);
        if (changed) {
          changes++;
          cell.className = "elf-changed";
        }
        cell.title = "Байт " + number(j) + (changed ? " различается" : " совпадает");
        row.append(cell);
      }
      grid.append(row);
    }
    const message = "Байты " + number(first) + "…" + number(end - 1) + " · различий в окне — " + changes;
    panel.querySelector("#elf-area").textContent = message;
  }

  function move(value) {
    range.value = value;
    show();
  }

  function jump(key) {
    active = key;
    for (const part of parts) {
      const name = part.dataset.piece;
      part.setAttribute("aria-pressed", String(name === key));
      const total = count(file.changes[name] || []);
      part.querySelector("span").textContent = number(total) + " из " + number(file.sections[name][1]);
    }
    const offset = file.changes[key]?.[0][0] ?? file.sections[key][0];
    move(Math.floor(offset / bytes) - 1);
  }

  function selectFile(section = ".dynstr") {
    file = files[Number(select.value)];
    range.max = Math.max(0, Math.ceil(file.size / bytes) - lines);
    positions = new Set();
    for (const runs of Object.values(file.changes)) {
      for (const [offset, size] of runs) {
        for (let i = 0; i < size; i++) positions.add(offset + i);
      }
    }
    panel.querySelector("#elf-size").textContent = "Размер обоих файлов — " + number(file.size) + " Б";
    panel.querySelector("#elf-difference").textContent = "Различий — " + number(positions.size);
    const list = panel.querySelector("dl");
    list.replaceChildren();
    const filename = file.path.split("/").pop();
    for (const [key, val] of [
      ["После компоновки", "build/Release/bin/" + filename], ["SHA-256", file.before],
      ["После установки CMake", "build/Release/" + file.stage],
      ["Поставка", file.wheel ? "sdk/wheels/" + file.wheel : "termin-desktop · файлы приложения"],
      ["При импорте", "sdk/" + file.path], ["SHA-256 после установки", file.after],
    ]) {
      const term = document.createElement("dt"), value = document.createElement("dd");
      term.textContent = key;
      value.textContent = val;
      list.append(term, value);
    }
    jump(section);
  }
  select.addEventListener("change", () => selectFile());
  for (const button of builds) {
    button.addEventListener("click", () => switchBuild(button.dataset.build));
  }
  for (const part of parts) part.addEventListener("click", () => jump(part.dataset.piece));
  range.addEventListener("input", show);
  prev.addEventListener("click", () => move(Number(range.value) - lines));
  next.addEventListener("click", () => move(Number(range.value) + lines));
  switchBuild("first");
  panel.hidden = false;
})();
