const pair = get("#pend-pair"), slider = get("#pend-frame"), distance = get("#pend-distance");
const a = get("#pend-a-end"), b = get("#pend-b-end");
// Replaying angles rounded to microradians can change the last decimal of a reading.
const readings = {"100-200": ["4,72 мм", "5,036 м", "7,537 м"], "200-400": ["1,18 мм", "1,979 м", "5,440 м"]};
check(slider.max === "3000" && pair.options.length === 3, "Incomplete recordings");
for (const value of ["100-200", "200-400", "100-400"]) {
  change(pair, value);
  check(pair.value === value, "Missing pair " + value);
  for (const [i, second] of [20, 50, 120].entries()) {
    get("button[data-second='" + second + "']").click();
    check(slider.valueAsNumber === 25 * second, "Preset " + second);
    if (readings[value]) check(distance.textContent === readings[value][i], value + " at " + second + "s: " + distance.textContent);
  }
  // Recover the distance from the two drawn weights (34 SVG units per metre).
  for (let frame = 0; frame <= 3000; frame++) {
    change(slider, frame, "input");
    const left = a.transform.baseVal.getItem(0).matrix, right = b.transform.baseVal.getItem(0).matrix;
    const metres = Math.hypot(left.e - right.e, left.f - right.f) / 34;
    const [digits, unit] = distance.textContent.split(" ");
    const mm = metres < .1;
    const error = Math.abs(Number(digits.replace(",", ".")) - metres * (mm ? 1000 : 1));
    check(unit === (mm ? "мм" : "м") && error < (mm ? .007 : .000502),
          value + " at frame " + frame + ": " + distance.textContent + " vs " + metres + " m");
  }
}
