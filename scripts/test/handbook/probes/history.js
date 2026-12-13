const rows = all("a.history-note");
check(rows.length, "Empty history index");
return rows.map(link => {
  const article = get("td:last-child a", link.closest("tr"));
  for (const cell of [link, article]) {
    const box = cell.getBoundingClientRect();
    check(box.width > 0 && box.left >= -1 && box.right <= innerWidth + 1,
          "History link outside the viewport: " + cell.textContent);
  }
  return [link.id, article.href];
});
