const root = get("#tplt:not([hidden])"), q = id => get("#tp-" + id);
const at = offset => change(q("offset"), offset, "input");
const current = () => [q("record").value, q("field").value, q("value").textContent].join("/");
for (const [i, sample] of root.samples.entries()) {
  change(q("source"), i);
  const data = atob(sample.data);
  const label = "TPLT " + (i + 1);
  check(q("offset").valueAsNumber === (i === 3 ? 439 : 16), label + ": initial offset");
  check(q("value").textContent === ["Маяк", "Маяк", "Port", "0.5"][i], label + ": initial field");
  const starts = [];
  let previous, end = -1;
  for (let offset = 0; offset < data.length; offset++) {
    at(offset);
    const byte = get("#tp-bytes [aria-pressed=true]");
    check(byte.title === "Байт " + offset && parseInt(byte.textContent, 16) === data.charCodeAt(offset),
          label + ": byte " + offset);
    if (offset > end) {
      const span = q("span").textContent.match(/(\d+)–(\d+)/);
      check(span && +span[1] === offset && +span[2] >= offset && +span[2] < data.length,
            label + ": broken field at " + offset);
      end = +span[2];
      previous = current();
      starts.push([offset, previous]);
      check(root.scrollWidth <= root.clientWidth + 1, label + ": clipped " + previous);
    }
    check(current() === previous, label + ": field changed at " + offset);
  }
  // Forward and backward traversal must visit exactly the fields found by seeking bytes.
  at(0);
  check(q("previous").disabled, label + ": previous at start");
  for (const [offset, field] of starts) {
    check(q("offset").valueAsNumber === offset && current() === field, label + ": next at " + offset);
    q("next").click();
  }
  check(q("next").disabled, label + ": next at end");
  for (const [offset, field] of starts.reverse()) {
    check(q("offset").valueAsNumber === offset && current() === field, label + ": previous at " + offset);
    q("previous").click();
  }
}
