(() => {
  const root = document.querySelector("#termin-tasks, #termin-packages, #termin-distributions");
  if (!root || root.dataset.ready) return;
  const packages = root.id === "termin-packages";
  const distributions = root.id === "termin-distributions";
  const tools = root.querySelector(".tcatalog-tools");
  const field = tools.querySelector("input");
  const menu = tools.querySelector("select");
  const headings = [...root.querySelectorAll("h2")];
  const tables = [...root.querySelectorAll("table")];
  if (distributions && tables.length === 1 && !headings.length) headings.push(null);
  if (!tables.length || tables.length !== headings.length) return;

  function normalize(value) {
    return value.toLowerCase().replaceAll("ё", "е").replaceAll("_", "-");
  }
  function choices(label) {
    if (packages) return [label];
    if (distributions) return label.split(", ");
    if (label === "—" || label === "Linux и Windows") return ["x64", "linux", "windows"];
    if (label === "Linux") return ["x64", "linux"];
    if (label === "Linux x86-64") return ["x64"];
    return ["windows"];
  }
  const groups = tables.map((table, i) => ({
    table, heading: headings[i],
    rows: [...table.tBodies[0].rows].map(row => {
      const fields = [...row.cells].map(cell => {
        if (!distributions) return cell.textContent.trim();
        return [...cell.childNodes].map(node => node.textContent).join(" ").trim();
      });
      if (packages) fields[0] = row.cells[0].querySelector("code").textContent;
      return {row, options: choices(fields[1]), text: normalize([...fields, headings[i]?.textContent || ""].join(" "))};
    }),
  }));
  function filter() {
    const words = normalize(field.value).trim().split(/\s+/);
    let count = 0;
    for (const {table, heading, rows} of groups) {
      let visible = false;
      for (const {row, options, text} of rows) {
        row.hidden = !(menu.value === "all" || options.includes(menu.value))
          || !words.every(term => text.includes(term));
        if (!row.hidden) {
          visible = true;
          count++;
        }
      }
      (table.closest(".md-typeset__scrollwrap") || table).hidden = !visible;
      if (heading) heading.hidden = !visible;
    }
    const label = distributions ? "Подходящих дистрибутивов"
      : packages ? "Подходящих модулей" : "Подходящих команд";
    tools.querySelector("output").textContent = count
      ? label + " — " + count : "Совпадений нет. Попробуйте убрать одно из слов или изменить фильтр.";
  }
  function revealAnchor() {
    const id = new URLSearchParams("id=" + location.hash.slice(1)).get("id");
    const anchor = document.getElementById(id);
    if (!anchor || !root.contains(anchor) || !anchor.closest("[hidden]")) return;
    field.value = "";
    menu.value = "all";
    filter();
    anchor.scrollIntoView();
  }
  field.addEventListener("input", filter);
  menu.addEventListener("change", filter);
  window.addEventListener("hashchange", revealAnchor);
  const preset = new URLSearchParams(location.search).get("find");
  if (preset) field.value = preset;
  root.dataset.ready = "1";
  tools.hidden = false;
  filter();
  revealAnchor();
})();
