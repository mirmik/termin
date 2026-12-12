(() => {
  const root = document.getElementById("termin-tasks");
  if (!root || root.dataset.ready) return;
  const tools = root.querySelector(".tcatalog-tools");
  const field = tools.querySelector("input");
  const host = tools.querySelector("select");
  const headings = [...root.querySelectorAll("h2")];
  const tables = [...root.querySelectorAll("table")];
  if (!tables.length || tables.length !== headings.length) return;
  const normalize = value => value.toLowerCase().replaceAll("ё", "е");
  const groups = tables.map((table, i) => ({
    table, heading: headings[i],
    rows: [...table.tBodies[0].rows].map(row => {
      const platform = row.cells[1].textContent.trim();
      const hosts = platform === "—" || platform === "Linux и Windows"
        ? ["x64", "linux", "windows"]
        : platform === "Linux" ? ["x64", "linux"]
        : platform === "Linux x86-64" ? ["x64"] : ["windows"];
      const text = [...row.cells].map(cell => cell.textContent).join(" ");
      return {row, hosts, text: normalize(text + " " + headings[i].textContent)};
    }),
  }));
  function filter() {
    const words = normalize(field.value).trim().split(/\s+/);
    let count = 0;
    for (const {table, heading, rows} of groups) {
      let visible = false;
      for (const {row, hosts, text} of rows) {
        row.hidden = !(host.value === "all" || hosts.includes(host.value))
          || !words.every(term => text.includes(term));
        if (!row.hidden) {
          visible = true;
          count++;
        }
      }
      (table.closest(".md-typeset__scrollwrap") || table).hidden = !visible;
      heading.hidden = !visible;
    }
    tools.querySelector("output").textContent = count
      ? "Подходящих команд — " + count : "Таких команд нет. Попробуйте убрать одно из слов или сменить хост.";
  }
  field.addEventListener("input", filter);
  host.addEventListener("change", filter);
  window.addEventListener("hashchange", () => {
    const heading = document.getElementById(decodeURIComponent(location.hash.slice(1)));
    if (!heading || !headings.includes(heading) || !heading.hidden) return;
    field.value = "";
    host.value = "all";
    filter();
    heading.scrollIntoView();
  });
  root.dataset.ready = "1";
  tools.hidden = false;
  filter();
})();
