const link = get(params.selector);
link.scrollIntoView({block: "center", behavior: "instant"});
await settle();
for (const rect of [...link.getClientRects()].sort((a, b) => b.width - a.width)) {
  const x = rect.x + rect.width / 2, y = rect.y + rect.height / 2;
  if (link.contains(document.elementFromPoint(x, y))) return [x, y];
}
throw new Error("Cannot click " + params.selector + " at " + JSON.stringify(link.getBoundingClientRect()));
