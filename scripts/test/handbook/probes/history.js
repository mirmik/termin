const rows = all("a.history-note");
check(rows.length, "Empty history index");
return rows.map(link => {
  const article = get("td:last-child a", link.closest("tr"));
  for (const cell of [link, article]) {
    const box = cell.getBoundingClientRect();
    check(box.width > 0 && box.left >= -1 && box.right <= innerWidth + 1,
          "History link outside the viewport: " + cell.textContent);
  }
  check(link.id && all("#" + CSS.escape(link.id)).length === 1, "Missing or repeated bookmark " + link.id);
  return {bookmark: link.id, note: link.href, current: article.href, title: article.textContent};
});
