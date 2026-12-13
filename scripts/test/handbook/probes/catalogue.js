const root = get(".tcatalog[data-ready='1']");
const menu = get("select", root), input = get("input", root);
const rows = all("tbody tr", root);
const visible = row => !row.closest("[hidden]");
const query = term => change(input, term, "input");
const systems = {
  x64: ["Linux", "Linux x86-64", "Linux и Windows", "—"],
  linux: ["Linux", "Linux и Windows", "—"],
  windows: ["Windows", "Linux и Windows", "—"],
};
check(rows.length && menu.length > 1, "Empty catalogue " + root.id);
for (const option of menu.options) {
  change(menu, option.value);
  for (const row of rows) {
    const group = row.cells[1].textContent.trim();
    const included = option.value === "all" || (root.id === "termin-tasks"
      ? systems[option.value].includes(group)
      : group.split(", ").includes(option.value));
    check(visible(row) === included, option.value + ": " + row.cells[0].textContent);
  }
}
change(menu, "all");
let queries = 0;
for (const row of rows) {
  const name = get("code", row.cells[0]).textContent;
  const terms = [name];
  if (root.id === "termin-distributions") {
    terms.push(name.replaceAll("-", "_"), get("a", row.cells[0]).textContent,
               ...all("code", row.cells[2]).map(node => node.textContent));
  }
  for (const term of terms) {
    query(term);
    check(visible(row), name + " missing for " + term);
    queries++;
  }
}
query("zzzz-no-such-entry");
check(!rows.some(visible), "Unexpected matches in " + root.id);
query("");
check(rows.every(visible), "Reset did not restore all rows");
// The theme extends its scrollwrap into both gutters. Its rows must still fit.
for (const part of all("div, table, td", root)) {
  if (part.clientWidth) check(part.scrollWidth <= part.clientWidth + 1, root.id + ": " + part.textContent.slice(0, 60));
}
if (root.id === "termin-distributions") {
  query("termin.glb");
  const matches = rows.filter(visible).map(row => get("span", row).id);
  for (const name of ["termin-glb-native", "termin-glb", "termin-glb-adapters"])
    check(matches.includes(name), "Missing distribution " + name);
  location.hash = "termin-components-skeleton";
  await settle();
  check(!input.value && visible(get(":target").closest("tr")), "Anchor must reveal its filtered-out row");
  history.replaceState(null, "", location.pathname);
}
return [rows.length, queries];
