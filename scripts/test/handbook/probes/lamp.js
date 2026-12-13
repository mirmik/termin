const panel = get("#harbor-click.is-ready");
const [zoom, examples] = all(".aim-controls", panel);
const readings = [
  [540, 300, "Beacon5", "true"], [610, 313, "Crate", "false"], [605, 315, "Band", "false"],
  [674, 313, "Ferry10", "false"], [450, 325, "Промах", "false"], [180, 181, "Вне области", "null"]
];
const buttons = all("button", examples);
check(buttons.length === readings.length, "Missing lamp examples");
for (const [i, [x, y, name, handled]] of readings.entries()) {
  get("button:last-child", zoom).click();
  buttons[i].click();
  const inside = handled !== "null", output = get(".aim-result", panel);
  const expected = [[x, y], inside ? [x - 295, y - 160] : null, inside ? [x - 184, y - 94] : null];
  const values = all(".aim-values b", panel).map(v => v.textContent);
  check(values.join("|") === expected.map(p => p ? p.join(", ") : "—").join("|"), name + ": " + values);
  check(get("strong", output).textContent === name && output.dataset.handled === handled, name + ": " + output.textContent);
}
const runs = Object.values(harborPixelRuns).flat();
const hits = name => runs.reduce((n, [l, r, part]) => n + (!name || name === part ? r - l : 0), 0);
check(hits() === 26688 && hits("Beacon5") === 566, "Unexpected number of recorded hits");
