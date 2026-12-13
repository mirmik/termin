const host = get(".harbor-compass.is-ready");
const photo = get(".harbor-photo img", host);
const poses = new Map(params.poses.map(p => [p.key, p]));
const active = () => get('.harbor-levels button[aria-pressed="true"]', host);
const first = active();
check(poses.size === 26 && all(".harbor-levels button", host).length === 26, "Expected 26 viewpoints");
for (let i = 0; i < 26; i++) {
  const button = active(), key = button.title, pose = poses.get(key);
  check(pose && get(".harbor-values strong", host).textContent === key, "Missing or repeated pose " + key);
  const [mode, eye] = all(".harbor-values span", host).map(el => el.textContent);
  const label = {orthographic: "Ортография", perspective: "Перспектива"}[pose.projection];
  check(mode === label && eye === "eye (" + pose.eye.map(n => Number(n.toFixed(3))).join(", ") + ")",
        key + ": " + mode + " " + eye);
  await photo.decode();
  check(photo.src.endsWith("/" + key.toLowerCase().replaceAll("_", "-") + ".png") &&
        photo.src === photo.closest("a").href, "Wrong photo for " + key);
  poses.delete(key);
  button.dispatchEvent(new KeyboardEvent("keydown", {key: "ArrowRight", bubbles: true}));
  check(active() === document.activeElement, "Lost focus after " + key);
}
check(active() === first, "Compass did not wrap");
