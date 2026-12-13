const root = get("#district-map[data-ready='1']");
const names = all("thead th", root).slice(1).map(item => item.textContent);
const groups = new Map(terminModuleMap.nodes.map(node => [node.id, node.group]));
const buttons = all("button[data-source]", root);
check(names.length === 6 && buttons.length === 4 && all("td button", root).length === names.length ** 2,
      "Missing district or source type");
let selections = 0, proofs = 0;
for (const source of buttons) {
  source.click();
  const kind = source.dataset.source;
  for (const [i, row] of all("tbody tr", root).entries()) {
    for (const [j, cell] of all("td button", row).entries()) {
      const pair = names[i] + " → " + names[j];
      const edges = terminModuleMap.edges.filter(edge => (kind === "all" || kind in edge.proof) &&
                    groups.get(edge.source) === names[i] && groups.get(edge.target) === names[j]);
      cell.click();
      check(all("td [aria-pressed=true]", root).length === 1 && cell.getAttribute("aria-pressed") === "true",
            "Wrong matrix selection for " + pair);
      check(+cell.textContent === edges.length && get("output", root).textContent.includes(pair), pair + " " + kind);
      const rows = all("li", root);
      check(rows.length === Math.max(1, edges.length), "Missing details for " + pair);
      for (const [index, edge] of edges.entries()) {
        const [from, to, ...evidence] = all("a", rows[index]);
        for (const [link, id] of [[from, edge.source], [to, edge.target]]) {
          const url = new URL(link.href);
          check(link.textContent === id && url.searchParams.get("module") === id &&
            url.searchParams.get("kind") === kind && url.pathname.endsWith("/library-dependencies.html"), link.href);
        }
        const paths = Object.keys(edge.proof).filter(key => kind === "all" || key === kind);
        check(paths.length === evidence.length, "Missing proof for " + pair);
        evidence.forEach((link, i) => checkSource(link, edge.proof[paths[i]]));
        proofs += evidence.length;
      }
      check(root.scrollWidth <= root.clientWidth + 1, pair + " overflow");
      selections++;
    }
  }
}
return [selections, proofs];
