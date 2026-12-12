// The linked table remains usable without scripts, including in printed copies.
for (const host of document.querySelectorAll(".harbor-compass")) {
  const table = host.querySelector("table");
  const img = host.querySelector("img");
  const still = img?.closest("a");
  if (!table || !still) continue;
  const center = host.dataset.center.split(" ").map(Number);
  const radius = Number(host.dataset.radius);
  const rows = [...table.tBodies[0].rows];
  const axes = [["WEST", "EAST"], ["SOUTH", "NORTH"], ["BOTTOM", "TOP"]];
  const unit = vector => vector.map(n => n / Math.hypot(...vector));
  const dot = (a, b) => a.reduce((sum, n, i) => sum + n * b[i], 0);
  const cross = ([x, y, z], [a, b, c]) => [y * c - z * b, z * a - x * c, x * b - y * a];
  const make = (name, parent, cls = "") => {
    const node = document.createElement(name);
    if (cls) node.className = cls;
    parent.append(node);
    return node;
  };
  const nav = document.createElement("div");
  nav.className = "harbor-levels";
  const buttons = [];
  let start;
  [...table.tHead.rows[0].cells].slice(1).forEach((heading, level) => {
    const panel = make("div", nav, "harbor-level");
    make("div", panel).textContent = heading.textContent;
    const pad = make("div", panel, "harbor-pad");
    pad.setAttribute("role", "group");
    pad.setAttribute("aria-label", heading.textContent);
    rows.forEach((row, i) => {
      const anchor = row.cells[level + 1].querySelector("a");
      const index = Math.floor(i / 3) * 9 + level * 3 + i % 3;
      if (!anchor) {
        const origin = make("span", pad);
        origin.textContent = "·";
        origin.setAttribute("aria-hidden", "true");
        return;
      }
      const button = make("button", pad);
      const key = anchor.textContent;
      const label = i === 4 ? (level === 0 ? "TOP" : "BOT") : row.cells[0].textContent;
      button.type = "button";
      button.title = key;
      button.textContent = label;
      button.setAttribute("aria-label", key.replaceAll("_", " "));
      button.addEventListener("click", () => show(index));
      buttons[index] = { key, button, url: anchor.href };
      if (anchor.href === still.href) start = index;
    });
  });
  if (start === undefined) continue;
  const picture = still.parentElement;
  picture.classList.add("harbor-photo");
  const svg = document.createElementNS("http://www.w3.org/2000/svg", "svg");
  svg.setAttribute("viewBox", "-2 -2 4 4");
  svg.setAttribute("aria-hidden", "true");
  picture.append(svg);
  const details = document.createElement("div");
  details.className = "harbor-values";
  details.setAttribute("aria-live", "polite");
  details.setAttribute("aria-atomic", "true");
  const name = make("strong", details);
  const projection = make("span", details);
  const position = make("span", details);

  // The compass follows the camera rotation. At the two poles right is +X.
  function cube(side) {
    const view = side.map(n => -n);
    const right = side[0] || side[1] ? unit(cross(view, [0, 0, 1])) : [1, 0, 0];
    const up = cross(right, view);
    const project = p => [dot(p, right), -dot(p, up)];
    svg.replaceChildren();
    side.forEach((n, axis) => {
      if (!n) return;
      const normal = [0, 0, 0];
      normal[axis] = Math.sign(n);
      const corners = [[1, 1], [-1, 1], [-1, -1], [1, -1]].map(([a, b]) => {
        const p = normal.slice();
        p[(axis + 1) % 3] = a;
        p[(axis + 2) % 3] = b;
        return project(p).join(",");
      });
      const face = document.createElementNS(svg.namespaceURI, "polygon");
      face.setAttribute("points", corners.join(" "));
      face.setAttribute("fill", ["#af3934", "#297146", "#315eae"][axis]);
      face.setAttribute("stroke-linejoin", "round");
      face.setAttribute("stroke", "#f7faff");
      face.setAttribute("stroke-width", ".04");
      const label = document.createElementNS(svg.namespaceURI, "text");
      const [x, y] = project(normal);
      label.setAttribute("x", x);
      label.setAttribute("y", y);
      label.setAttribute("text-anchor", "middle");
      label.setAttribute("dy", ".35em");
      label.setAttribute("font-size", axis === 2 ? ".37" : ".54");
      label.setAttribute("font-weight", "700");
      label.setAttribute("fill", "white");
      label.textContent = axes[axis][Number(n > 0)].slice(0, axis === 2 ? 3 : 1);
      svg.append(face, label);
    });
  }
  function show(index) {
    const current = buttons[index];
    const parts = current.key.split("_");
    const direction = unit(axes.map(([lo, hi]) => Number(parts.includes(hi)) - Number(parts.includes(lo))));
    const eye = direction.map((v, i) => Number((v * radius + center[i]).toFixed(3)));
    img.src = still.href = current.url;
    img.alt = "Вид на катер и причал из точки " + eye.join(", ");
    still.title = "Открыть кадр целиком";
    name.textContent = current.key;
    projection.textContent = parts.length === 1 ? "Ортография" : "Перспектива";
    position.textContent = "eye (" + eye.join(", ") + ")";
    buttons.forEach(({ button }, i) => {
      button.setAttribute("aria-pressed", String(i === index));
      button.tabIndex = i === index ? 0 : -1;
    });
    cube(direction);
  }
  nav.addEventListener("keydown", event => {
    const i = buttons.findIndex(item => item?.button === event.target);
    if (i < 0) return;
    const delta = { ArrowRight: 1, ArrowLeft: -1, ArrowUp: -9, ArrowDown: 9 }[event.key];
    let next;
    if (event.key === "Home") next = 0;
    else if (event.key === "End") next = 26;
    else if (delta) {
      next = (i + delta + 27) % 27;
      if (!buttons[next]) next = (next + delta + 27) % 27;
    } else return;
    event.preventDefault();
    show(next);
    buttons[next].button.focus({ preventScroll: true });
  });
  show(start);
  picture.after(details, nav);
  host.classList.add("is-ready");
}
