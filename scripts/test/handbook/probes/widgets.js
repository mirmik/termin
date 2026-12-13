const root = get("#editor-measures");
const [X, Y] = all('input[type="number"]', root), box = get(".em-box", root);
const {bands, widgets, size: [w, h]} = root.snapshot;
let points = 0;
function inspect(x, y, key) {
  Y.value = y;
  change(X, x, "input");
  points++;
  const [name, , , , role] = all(".em-read b", root).map(node => node.textContent);
  const label = "Widget at (" + x + ", " + y + "): " + name;
  if (key === null) {
    check(box.hidden && name === "Вне диалога", label);
    return;
  }
  const widget = widgets[key];
  const bounds = [box.style.left, box.style.top, box.style.width, box.style.height]
    .map((v, i) => parseFloat(v) * (i % 2 ? h : w) / 100);
  check(!box.hidden && name === widget.name && role === widget.role &&
        bounds.every((v, i) => Math.abs(v - widget.bounds[i]) < .001), label + " " + bounds);
}
// Runs are half-open. Exercise both sides of each vertical and horizontal boundary.
for (const [i, [top, row]] of bands.entries()) {
  const bottom = (bands[i + 1]?.[0] ?? h) - 1;
  for (const [j, [left, key]] of row.entries()) {
    const right = (row[j + 1]?.[0] ?? w) - 1;
    for (const x of [left, right]) for (const y of [top, bottom]) inspect(x, y, key);
    check(root.scrollWidth <= root.clientWidth + 1, "Overflow at " + left + ", " + top);
  }
}
const names = all(".em-presets button", root).map(button => {
  button.click();
  return get(".em-read b", root).textContent;
});
check(names.join() === "Invert X (Left/Right),spacemouse-invert-x-(left/right),Checkbox,Checkbox,Button", "Presets: " + names);
const toggle = get("input[type=checkbox]", root);
for (const file of ["after.png", "before.png"]) {
  toggle.click();
  const picture = get(".em-picture img:not([hidden])", root);
  await picture.decode();
  check(picture.src.endsWith("/" + file), "Missing dialog state " + file);
}
check(points > 0, "Empty widget map");
return points;
