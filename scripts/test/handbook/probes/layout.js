const root = document.documentElement;
const article = document.querySelector("article.md-content__inner, main:not(:has(article))") || document.body;
const images = all("img[src]", article);
for (const image of images) image.loading = "eager";
await Promise.all(images.map(image => image.decode().catch(() => {
  throw new Error("Cannot decode " + image.getAttribute("src"));
})));
await document.fonts.ready;
await settle();

const headings = all("h1");
check(headings.length === 1 && headings[0].textContent.trim(), "Expected one heading, found " + headings.length);
const viewport = root.clientWidth;
check(viewport <= params.width && viewport > params.width - 30, "Unexpected viewport " + viewport);
const excess = Math.max(root.scrollWidth, document.body.scrollWidth) - viewport;
check(excess <= 1, "Page extends " + excess + " px beyond the viewport");

// Material lets local scroll containers use the 0.8rem article gutter.
const gutter = Math.ceil(parseFloat(getComputedStyle(root).fontSize) * .8) + 2;
const right = article.getBoundingClientRect().right;
for (const child of article.children) {
  const box = child.getBoundingClientRect();
  if (box.width && getComputedStyle(child).position !== "fixed")
    check(box.right <= right + gutter, "Clipped " + child.outerHTML.slice(0, 120));
}
check(article.scrollWidth <= article.clientWidth + gutter, "Article overflow " + (article.scrollWidth - article.clientWidth));

const notices = all("aside.termin-history");
check(notices.length === (params.route ? 1 : 0), "History notice disagrees with search");
if (params.route) {
  const links = all("a", notices[0]);
  const {current, back, title} = params.route;
  check(links.length === 2 && links[0].href === current && links[0].textContent === title,
        "Expected a link to " + title + " (" + current + ")");
  check(links[1].href === back, "Expected to return to " + back + ", got " + links[1].href);
}

for (const [old, id] of Object.entries(params.aliases)) {
  const alias = document.getElementById(old), heading = document.getElementById(id);
  check(heading && heading.contains(alias) && all("#" + CSS.escape(old)).length === 1,
        "Missing, misplaced or repeated bookmark #" + old + " for #" + id);
  check(decodeURIComponent(get("a.headerlink", heading).hash.slice(1)) === id, "Wrong permalink for #" + id);
  check(Math.abs(heading.getBoundingClientRect().top - alias.getBoundingClientRect().top) < 24,
        "Bookmark displaced from #" + id);
}
return {title: headings[0].textContent, images: images.length};
