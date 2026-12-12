(() => {
  const root = document.getElementById("termin-catalog");
  if (!root || root.dataset.ready) return;
  const tools = root.querySelector(".tcatalog-tools");
  const field = tools.querySelector("input");
  const profile = tools.querySelector("select");
  const headings = [...root.querySelectorAll("h2")];
  const tables = [...root.querySelectorAll("table")];
  if (tables.length !== 3 || headings.length !== 3) return;
  root.dataset.ready = "1";

  let expanded;
  function collapse() {
    if (!expanded) return;
    expanded.button.setAttribute("aria-expanded", "false");
    expanded.row.remove();
    expanded = null;
  }

  function expand(row, button, pkg, target, component) {
    const reopen = expanded?.button !== button;
    collapse();
    if (!reopen) return;
    const snippet = document.createElement("tr");
    snippet.className = "tcatalog-code";
    const cell = snippet.insertCell();
    cell.colSpan = 4;
    const pre = document.createElement("pre");
    const code = document.createElement("code");
    const extra = component === "—" ? "" : " COMPONENTS " + component;
    code.textContent = pkg === "nanobind" ?
      "find_package(Python 3.14 EXACT REQUIRED COMPONENTS Interpreter Development.Module)\n" +
      "find_package(nanobind CONFIG REQUIRED)\n" +
      "nanobind_add_module(harbor NB_SHARED module.cpp)" :
      "find_package(" + pkg + " CONFIG REQUIRED" + extra + ")\n" +
      "target_link_libraries(app PRIVATE " + target + ")";
    pre.append(code);
    cell.append(pre);
    row.after(snippet);
    button.setAttribute("aria-expanded", "true");
    expanded = { row: snippet, button };
  }

  function normalize(s) {
    return s.toLowerCase().replaceAll("ё", "е").replaceAll("-", "_");
  }
  const sets = tables.map((table, i) => {
    const rows = [...table.tBodies[0].rows].map(row => {
      const [subject, pkg, target, component] = [...row.cells].map(c => c.textContent.trim());
      const button = document.createElement("button");
      button.type = "button";
      button.setAttribute("aria-expanded", "false");
      button.setAttribute("aria-label", "Запись CMake для " + target);
      button.append(...row.cells[2].childNodes);
      row.cells[2].append(button);
      button.addEventListener("click", () => expand(row, button, pkg, target, component));
      return { row, value: normalize([subject, pkg, target, component].join(" ")) };
    });
    return { table, rows, title: headings[i] };
  });

  function apply() {
    collapse();
    const words = normalize(field.value).trim().split(/\s+/);
    let count = 0;
    sets.forEach(({ table, rows, title }, i) => {
      let some = false;
      for (const { row, value } of rows) {
        row.hidden = i > Number(profile.value) || !words.every(word => value.includes(word));
        if (!row.hidden) {
          some = true;
          count++;
        }
      }
      const wrapper = table.closest(".md-typeset__scrollwrap") || table;
      wrapper.hidden = !some;
      title.hidden = !some;
      if (title.nextElementSibling?.tagName === "P") title.nextElementSibling.hidden = !some;
    });
    tools.querySelector("output").textContent = count ? "Найдено целей — " + count : "Целей с таким именем нет";
  }
  field.addEventListener("input", apply);
  profile.addEventListener("change", apply);
  root.addEventListener("keydown", event => {
    if (event.key === "Escape" && expanded) {
      expanded.button.focus();
      collapse();
    }
  });
  window.addEventListener("hashchange", () => {
    const title = headings.find(h => "#" + h.id === location.hash);
    if (!title || !title.hidden) return;
    field.value = "";
    profile.value = "2";
    apply();
    title.scrollIntoView();
  });
  tools.hidden = false;
  apply();
})();
