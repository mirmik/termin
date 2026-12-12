(() => {
  const panel = document.getElementById("elf-chain");
  if (!panel || typeof terminBinaries === "undefined") return;
  const {files, graph} = terminBinaries;
  const start = panel.querySelector("#elf-start");
  const finish = panel.querySelector("#elf-finish");
  const presets = panel.querySelector(".elf-presets");
  const example = "libvulkan.so.1";
  const list = panel.querySelector("ol");
  const counts = panel.querySelector(".elf-counts");
  const callers = panel.querySelector(".elf-callers");
  const output = panel.querySelector("output");
  const inside = name => Object.hasOwn(graph, name);
  const routes = files.map(file => {
    const paths = new Map();
    const queue = file.direct.map(name => [name]);
    for (const route of queue) {
      const current = route.at(-1);
      if (paths.has(current)) continue;
      paths.set(current, route);
      for (const child of graph[current] ?? []) queue.push([...route, child]);
    }
    return paths;
  });
  const libraries = [...new Set(routes.flatMap(paths => [...paths.keys()]))].sort();
  files.forEach((f, index) => start.add(new Option(f.name, index)));

  function targets(name) {
    const paths = routes[Number(start.value)];
    finish.replaceChildren();
    for (const match of [true, false]) {
      const group = document.createElement("optgroup");
      group.label = match ? "Есть путь из этого расширения" : "Нет пути по записям SDK";
      for (const lib of libraries) {
        if (match === paths.has(lib)) group.append(new Option(lib, lib));
      }
      finish.append(group);
    }
    finish.value = name;
  }

  function show() {
    const index = Number(start.value);
    const file = files[index];
    const library = finish.value;
    const paths = routes[index], route = paths.get(library);
    const local = [...paths.keys()].filter(inside).length;
    for (const button of presets.children) {
      button.setAttribute("aria-pressed", String(file.target === button.value && library === example));
    }
    counts.textContent = "У расширения " + file.direct.length + " прямых зависимостей. По всем путям — "
      + local + " из SDK и " + (paths.size - local) + " извне.";
    list.replaceChildren();
    list.hidden = !route;
    output.textContent = route
      ? (route.length === 1 ? "Прямая зависимость" : "Переходов по NEEDED — " + route.length)
      : "В этой сборке из расширения нет пути к библиотеке по записям SDK.";
    for (const [i, name] of [file.target, ...(route ?? [])].entries()) {
      if (!route) break;
      const item = document.createElement("li"), code = document.createElement("code");
      code.textContent = name;
      const label = document.createElement("span");
      label.textContent = !i ? "расширение" : inside(name) ? "в SDK" : "внешняя";
      item.append(code, label);
      list.append(item);
    }
    if (callers.dataset.library !== library) {
      callers.replaceChildren();
      routes.forEach((paths, i) => {
        if (!paths.has(library)) return;
        const button = document.createElement("button");
        button.type = "button";
        button.value = i;
        button.textContent = files[i].target;
        callers.append(button);
      });
      callers.dataset.library = library;
      panel.querySelector("summary").textContent = "Какие расширения зависят от " + library
        + " (" + callers.children.length + " из " + files.length + ")";
    }
    for (const button of callers.children) {
      button.setAttribute("aria-pressed", String(Number(button.value) === index));
    }
  }

  function choose(index, library) {
    start.value = index;
    targets(library);
    show();
  }
  start.addEventListener("change", () => choose(start.value, finish.value));
  finish.addEventListener("change", show);
  callers.addEventListener("click", event => {
    if (event.target.tagName !== "BUTTON") return;
    choose(event.target.value, finish.value);
    start.focus();
  });
  presets.addEventListener("click", event => {
    if (event.target.tagName === "BUTTON") {
      choose(files.findIndex(file => file.target === event.target.value), example);
    }
  });
  choose(files.findIndex(file => file.target === "_components_physics_native"), example);
  panel.hidden = false;
})();
