const all = (selector, root = document) => [...root.querySelectorAll(selector)];
function check(test, why) {
  if (!test) throw new Error(why);
}
function get(selector, root = document) {
  const item = root.querySelector(selector);
  check(item, "Missing " + selector);
  return item;
}
function change(input, value, event = "change") {
  input.value = value;
  input.dispatchEvent(new Event(event, {bubbles: true}));
}
const settle = () => new Promise(resolve => requestAnimationFrame(() => requestAnimationFrame(resolve)));

function checkSource(link, path, tree = false) {
  const [file, fragment] = path.split("#");
  const target = params.portable ? params.base + "sources/" + file + ".html"
    : "https://github.com/mirmik/termin/" + (tree ? "tree" : "blob") + "/master/" + file;
  const expected = target + (fragment ? "#" + fragment : "");
  check(link.href === new URL(expected).href, "Expected " + path + ", got " + link.href);
}
