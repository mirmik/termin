// Compare the picker with the published Port.scene and the ray counts in the article.
const {parts} = portCover;
const menu = get(".port-choice select");
check(parts.length === 43 && menu.options.length === parts.length, "Incomplete port");
check(new Set(parts.map(p => p.name)).size === parts.length, "Duplicate port labels");
for (const part of parts) {
  const box = params.boxes[part.name];
  check(box && box.uuid === part.uuid && box.bounds.join() === part.port.join(), "Wrong box for " + part.name);
  check((part.port.join() === part.type.join()) === (part.name === "Beacon5"), "Fixed point: " + part.name);
  change(menu, part.name);
  check(get("[data-uuid]").textContent === part.uuid, "Wrong UUID for " + part.name);
  check(!menu.selectedOptions[0].text.includes("undefined"), "Missing role for " + part.name);
  for (const key of ["type", "port"]) {
    const panel = get(".port-pair [data-view=" + key + "]");
    const view = coverProjection(key), points = view.outline(part);
    check(get("polygon", panel).getAttribute("points") === points.map(p => p.join(",")).join(" "),
          "Wrong outline for " + part.name + " in " + key);
    if (key === "type") {
      // The letters have no occlusions. Select a different part before clicking the centre.
      const [x, y] = points.reduce(([x, y], [u, v]) => [x + u / 6, y + v / 6], [0, 0]);
      const rect = panel.getBoundingClientRect();
      get('.port-choice [data-step="1"]').click();
      panel.dispatchEvent(new MouseEvent("click", {
        clientX: rect.left + rect.width * x / view.width, clientY: rect.top + rect.height * y / view.height
      }));
      check(menu.value === part.name, "Click on " + part.name + " selected " + menu.value);
    }
  }
}
change(menu, parts[0].name);
get('.port-choice [data-step="-1"]').click();
check(menu.selectedIndex === 42, "Previous part did not wrap");
get('.port-choice [data-step="1"]').click();
check(menu.selectedIndex === 0, "Next part did not wrap");
const selected = [];
for (const ray of all("button[data-ray]")) {
  for (let i = 0; i < 2; i++) {
    ray.click();
    selected.push(menu.value);
  }
}
check(selected.join() === "Ferry7,Ferry8,Ferry2,Ferry3", "Tie cycle: " + selected);

if (params.scan) {
  for (const key of ["type", "port"]) {
    const {pick, width, height} = coverProjection(key);
    const seen = new Set(), ties = new Map();
    let hits = 0;
    for (let y = .5; y < height; y++) {
      for (let x = .5; x < width; x++) {
        const picked = pick(x, y);
        if (!picked.length) continue;
        hits++;
        for (const part of picked) seen.add(part.name);
        if (picked.length > 1) {
          const pair = picked.map(p => p.name).sort().join();
          ties.set(pair, (ties.get(pair) || 0) + 1);
        }
      }
    }
    const hidden = parts.filter(p => !seen.has(p.name)).map(p => p.name).sort().join();
    const counts = [width * height, hits, hidden, ...[...ties].sort()].join(" / ");
    const expected = key === "type" ? [1024000, 274919, ""]
      : [491520, 143447, "Ferry11,Post-1_1,Post-1_2", "Ferry2,Ferry3,14", "Ferry7,Ferry8,134"];
    check(counts === expected.join(" / "), key + " rays / hits / hidden / ties: " + counts);
  }
}
