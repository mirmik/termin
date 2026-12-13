(() => {
  const root = document.querySelector("#stage-directory");
  if (!root || root.dataset.ready) return;
  const tools = root.querySelector(".tcatalog-tools");
  const field = tools.querySelector('[type="search"]');
  const menu = tools.querySelector("select");
  const sidecar = tools.querySelector('[type="checkbox"]');
  const status = tools.querySelector("output");
  const fold = value => value.toLowerCase().replaceAll("\\", "/").replaceAll("_", "-");
  const lookup = new Map();
  let selected = null;
  const programs = [...root.querySelectorAll(".stage-program")].map(program => {
    const label = program.querySelector("h2").textContent;
    const names = [".stage-name", ".stage-extra"].map(selector => program.querySelector(selector)?.textContent || "");
    const rows = [...program.querySelectorAll(".stage-item")].map(row => {
      const file = row.querySelector(".stage-path");
      const paths = JSON.parse(file.dataset.paths);
      const text = fold([label, ...names, row.dataset.kind, row.querySelector("p").textContent].join(" "));
      for (const [target, path] of Object.entries(paths)) {
        const name = fold(path.split("/").pop());
        if (!lookup.has(name)) lookup.set(name, []);
        lookup.get(name).push({target, path: fold(path), row});
      }
      return {row, file, paths, text};
    });
    return {program, rows};
  });

  function show() {
    const terms = fold(field.value).trim().split(/\s+/);
    let count = 0, stages = 0;
    for (const {program, rows} of programs) {
      let visible = false;
      for (const {row, file, paths, text} of rows) {
        const path = paths[menu.value] + (sidecar.checked ? ".layout.json" : "");
        file.textContent = path;
        const searchable = text + " " + fold(path);
        row.hidden = selected ? row !== selected.row : !terms.every(term => searchable.includes(term));
        if (!row.hidden) {
          visible = true;
          stages++;
        }
      }
      program.hidden = !visible;
      if (visible) count++;
    }
    status.textContent = stages ? "Программ — " + count + " · Стадий — " + stages
      : "Совпадений нет. Попробуйте часть имени программы или файла.";
  }

  // A full path in a diagnostic identifies the profile even for a shared .glsl extension.
  function inspectPath() {
    const input = fold(field.value.trim());
    const artifact = input.replace(/\.layout\.json$/, "");
    const name = artifact.split("/").pop();
    const matches = lookup.get(name);
    selected = null;
    if (matches) {
      selected = matches.find(item => ("/" + artifact).endsWith("/" + item.path)) ||
        matches.find(item => item.target === menu.value) || matches[0];
      menu.value = selected.target;
      sidecar.checked = input !== artifact;
    }
    show();
  }

  function revealAnchor() {
    const id = new URLSearchParams("id=" + location.hash.slice(1)).get("id");
    const header = document.getElementById(id);
    if (!header || !root.contains(header) || !field.value) return;
    if (!header.closest(".stage-program")?.querySelector("[hidden]") && !header.closest("[hidden]")) return;
    field.value = "";
    selected = null;
    show();
    header.scrollIntoView();
  }

  tools.querySelector("button").addEventListener("click", () => {
    field.value = "";
    selected = null;
    menu.value = "vulkan";
    sidecar.checked = false;
    show();
    field.focus();
  });
  field.addEventListener("input", inspectPath);
  menu.addEventListener("change", show);
  sidecar.addEventListener("change", show);
  window.addEventListener("hashchange", revealAnchor);
  field.value = new URLSearchParams(location.search).get("find") || "";
  tools.hidden = false;
  inspectPath();
  revealAnchor();
  root.dataset.ready = "1";
})();
