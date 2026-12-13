const lens = all(".pier-presets button"), rows = all(".pier-pixels button");
const photo = get(".pier-close img"), seen = new Set();
check(lens.length === 5 && rows.length === 21, "Missing magnifications or rows");
for (const [level, button] of lens.entries()) {
  button.click();
  for (let shift = 0; shift <= 8; shift++) {
    change(get("#pier-shift"), shift, "input");
    const file = photo.src.split("/").pop(), sample = params.samples[file];
    const label = "Zoom " + 2 ** level + ", shift " + shift + ", " + file;
    check(file === pierColumns.samples[level * 9 + shift][0] && sample, label);
    if (!seen.has(file)) await photo.decode();
    seen.add(file);
    check(get("#pier-png").href === photo.src && get(".pier-close").href === photo.src, label + ": PNG link");
    check(get("#pier-count").textContent === String(sample.count), label + ": sky count");
    for (const [i, row] of rows.entries()) {
      row.click();
      const rgb = sample.colors[i].join(" ");
      check(get("#pier-row").textContent === "y = " + (206 + i) + " · RGB " + rgb &&
            row.style.backgroundColor === "rgb(" + sample.colors[i].join(", ") + ")", label + ": row " + (206 + i));
    }
  }
}
check(seen.size === Object.keys(params.samples).length, "Unreachable gap frames");
