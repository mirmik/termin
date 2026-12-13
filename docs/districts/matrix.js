(() => {
  const box = document.getElementById("district-map");
  if (!box || box.dataset.ready || typeof terminModuleMap === "undefined") return;
  const {nodes, edges} = terminModuleMap;
  const district = new Map(nodes.map(node => [node.id, node.group]));
  const names = ["Core", "Graphics", "Physics", "Engine", "Editor", "Platform"];
  const proofNames = {cmake: "CMake", requires: "Установка", import: "Импорт"};
  const grid = box.querySelector("table");
  const controls = [...box.querySelectorAll("button[data-source]")];
  const output = box.querySelector("output");
  const list = box.querySelector("ul");
  const cells = [];
  const countRule = new Intl.PluralRules("ru");
  function pairCount(n) {
    const forms = {one: "пара", few: "пары", many: "пар", other: "пары"};
    return n + " " + forms[countRule.select(n)];
  }
  let source = "all";
  let active;
  function element(tag, label) {
    const node = document.createElement(tag);
    node.textContent = label;
    return node;
  }
  function moduleLink(id) {
    const a = element("a", id);
    a.href = box.dataset.graph + "?" + new URLSearchParams({module: id, kind: source});
    return a;
  }
  function inspect(cell) {
    if (active) active.button.setAttribute("aria-pressed", "false");
    active = cell;
    active.button.setAttribute("aria-pressed", "true");
    const {from, to, matches} = cell;
    output.textContent = from + " → " + to + " · " + pairCount(matches.length);
    list.replaceChildren();
    list.scrollTop = 0;
    for (const {source: consumer, target, proof} of matches) {
      const row = document.createElement("li");
      const pair = document.createElement("span");
      pair.append(moduleLink(consumer), " → ", moduleLink(target));
      const evidence = document.createElement("span");
      for (const [type, path] of Object.entries(proof)) {
        if (source !== "all" && source !== type) continue;
        const a = element("a", proofNames[type]);
        const local = document.documentElement.dataset.terminSources;
        const [file, fragment] = path.split("#");
        const relative = file.split("/").map(encodeURIComponent).join("/");
        a.href = local ? local + relative + ".html" : "https://github.com/mirmik/termin/blob/master/" + relative;
        if (fragment) a.hash = fragment;
        a.title = path;
        a.setAttribute("aria-label", [consumer, "→", target, proofNames[type], path].join(" "));
        evidence.append(a);
      }
      row.append(pair, evidence);
      list.append(row);
    }
    if (!matches.length) list.append(element("li", "В выбранных источниках прямых связей не найдено."));
  }
  function select(kind) {
    source = kind;
    for (const button of controls) button.setAttribute("aria-pressed", String(button.dataset.source === source));
    for (const cell of cells) {
      const {from, to, button} = cell;
      cell.matches = cell.pairs.filter(edge => source === "all" || source in edge.proof);
      const n = cell.matches.length;
      button.textContent = String(n);
      button.style.setProperty("--density", n ? 8 + Math.log2(n + 1) * 4 + "%" : "0%");
      button.setAttribute("aria-label", from + " → " + to + ", " + pairCount(n));
      button.classList.toggle("no-edges", !n);
    }
    inspect(active);
  }

  function header(row, name, scope) {
    const th = element("th", name);
    th.scope = scope;
    row.append(th);
  }
  const top = grid.createTHead().insertRow();
  header(top, "Из ↓ в →", "col");
  for (const name of names) header(top, name, "col");
  const body = grid.createTBody();
  for (const from of names) {
    const row = body.insertRow();
    header(row, from, "row");
    for (const to of names) {
      const button = document.createElement("button");
      button.type = "button";
      button.setAttribute("aria-pressed", "false");
      const pairs = edges.filter(e => district.get(e.source) === from && district.get(e.target) === to);
      const cell = {from, to, button, pairs};
      button.addEventListener("click", () => inspect(cell));
      row.insertCell().append(button);
      cells.push(cell);
      if (from === "Core" && to === "Engine") active = cell;
    }
  }
  for (const control of controls) control.addEventListener("click", () => select(control.dataset.source));
  select(source);
  box.dataset.ready = "1";
  box.hidden = false;
})();
