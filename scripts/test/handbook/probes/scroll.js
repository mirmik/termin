let count = 0;
for (const area of all("table, .matrix-scroll, .directions, .formula, .flow, pre, pre code")) {
  if (!["auto", "scroll"].includes(getComputedStyle(area).overflowX)) continue;
  const distance = area.scrollWidth - area.clientWidth;
  if (distance <= 1) continue;
  area.scrollLeft = area.scrollWidth;
  check(Math.abs(distance - area.scrollLeft) < 2, "Unreachable last column: " + area.className);
  area.scrollLeft = 0;
  count++;
}
check(count > 0 && !document.scrollingElement.scrollLeft, "Expected independently scrollable reference material");
