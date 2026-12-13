const data = JSON.parse(get("#graph-data").textContent);
const input = get("#module-input"), kinds = get("#kind"), graph = get("#graph");
const active = () => get(".node.selected text").textContent;
const view = () => graph.getAttribute("viewBox");
const start = view();
get("#in").click();
check(view() !== start, "Cannot zoom");
get("#fit").click();
check(view() === start, "Cannot reset zoom");
for (const event of [new MouseEvent("click"), new KeyboardEvent("keydown", {key: "Enter"})]) {
  const other = get(".node:not(.selected)");
  const target = get("text", other).textContent;
  other.dispatchEvent(event);
  check(active() === target && location.hash === "#" + target, "Cannot select " + target);
}

function checkNodes(expected, label) {
  for (const item of all(".node > text:first-of-type")) {
    check(expected.delete(item.textContent), label + ": unexpected node " + item.textContent);
    const rect = get("rect", item.parentElement);
    check(item.getComputedTextLength() < Number(rect.getAttribute("width")), "Clipped name " + item.textContent);
  }
  check(!expected.size, label + ": missing " + [...expected].join(", "));
}

let selections = 0, proofs = 0;
for (const option of kinds.options) {
  const kind = option.value;
  change(kinds, kind);
  for (const {id, group, path} of data.nodes) {
    change(input, id);
    check(active() === id && get("#owner b").textContent === group, "Wrong module: " + id);
    checkSource(get("#owner a"), path, true);
    const edges = data.edges.filter(e => (kind === "all" || kind in e.proof) && (e.source === id || e.target === id));
    for (const [list, key, neighbor] of [["dependency", "source", "target"], ["dependent", "target", "source"]]) {
      const expected = edges.filter(e => e[key] === id);
      const buttons = all("#" + list + "-list button");
      check(buttons.length === expected.length, id + " " + list + " count");
      for (const [i, edge] of expected.entries()) {
        check(buttons[i].textContent === edge[neighbor], id + ": wrong neighbor");
        const details = buttons[i].nextElementSibling;
        get("summary", details).click();
        check(details.open, "Cannot expand proof: " + id);
        const files = Object.entries(edge.proof).filter(([k]) => k !== "namespace" && (kind === "all" || k === kind));
        const links = all("a", details);
        check(links.length === files.length, id + ": source links");
        links.forEach((a, n) => checkSource(a, files[n][1]));
        proofs += files.length;
      }
    }
    const ids = new Set([id, ...edges.flatMap(e => [e.source, e.target])]);
    checkNodes(ids, id + " " + kind);
    check(all(".edge").length === edges.length, id + ": wrong number of arrows");
    check(get("aside").scrollWidth <= get("aside").clientWidth + 1, id + " overflow");
    selections++;
  }
}

// At depth > 1 dependencies and dependents grow independently.
change(kinds, "all");
for (const depth of ["2", "all"]) {
  change(get("#depth"), depth);
  for (const id of ["termin-scene", "termin-tween", "termin-app"]) {
    change(input, id);
    for (const [parents, children] of [[false, false], [true, false], [false, true], [true, true]]) {
      const expected = new Set([id]);
      for (const [enabled, option, a, b] of [[parents, "#dependencies", "source", "target"],
                                            [children, "#dependents", "target", "source"]]) {
        if (get(option).checked !== enabled) get(option).click();
        if (!enabled) continue;
        const seen = new Set([id]);
        for (let i = 0; i < (depth === "2" ? 2 : data.nodes.length); i++) {
          const next = data.edges.filter(e => seen.has(e[a]) && !seen.has(e[b]));
          if (!next.length) break;
          for (const edge of next) {
            seen.add(edge[b]);
            expected.add(edge[b]);
          }
        }
      }
      checkNodes(expected, id + " " + depth);
    }
  }
}
return [selections, proofs];
