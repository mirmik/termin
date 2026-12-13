const host = get("#native-theme:not([hidden])");
const role = get("select", host), {roles, parent, local} = host.snapshot;
const states = ["Hovered", "Pressed", "Focused", "Checked", "Disabled", "parent", "local"];
const flags = states.map(name => get("input[value=" + name + "]", host));
const frames = all(".nt-frames img");
await Promise.all(frames.map(img => img.decode()));
check(frames.length === 6 && frames.every(img => img.naturalWidth === 184 && img.naturalHeight === 44),
      "Missing native button sample");
check(role.options.length === 11 && Object.keys(roles).length === 11, "Expected eleven widget roles");
let cases = 0;
for (const [name, layers] of Object.entries(roles)) {
  const sources = {...layers, parent, local};
  for (let mask = 0; mask < 128; mask++) {
    flags.forEach((flag, i) => { flag.checked = Boolean(mask & (1 << i)); });
    change(role, name);
    // Walk the documented precedence from the last override down to the base role.
    const active = ["base", ...states.filter((s, i) => flags[i].checked)].reverse();
    const fields = all("[data-field]", host);
    check(new Set(fields.map(f => f.dataset.field)).size === 15, "Incomplete style for " + name);
    for (const field of fields) {
      const key = field.dataset.field, source = active.find(s => Object.hasOwn(sources[s], key));
      const actual = get("b", field).textContent.trim().split(/\s+/).join(" ");
      const expected = [sources[source][key]].flat().join(" ");
      check(field.dataset.source === source && actual === expected,
            name + "/" + mask + "/" + key + ": expected " + source + " " + expected + ", got " + field.dataset.source + " " + actual);
    }
    if ([0, 7, 16, 39, 127].includes(mask)) {
      for (const node of [host, ...all(".nt-field, .nt-source, .nt-field b", host)])
        check(node.scrollWidth <= node.clientWidth + 1, "Clipped style " + name + "/" + mask + ": " + node.textContent.slice(0, 60));
    }
    cases++;
  }
}
get("button", host).click();
check(role.value === "Button" && get("[data-field=Background]", host).dataset.source === "Pressed", "Theme reset");
return cases;
