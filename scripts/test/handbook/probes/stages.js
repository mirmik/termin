const root = get("#stage-directory[data-ready='1']");
const input = get('input[type="search"]', root), menu = get("select", root);
const sidecar = get('input[type="checkbox"]', root);
const files = all(".stage-path", root);
const shown = () => files.filter(file => !file.closest("[hidden]"));
const query = value => change(input, value, "input");
let variants = 0;
check(files.length && menu.length, "Empty shader directory");
for (const file of files) {
  const paths = JSON.parse(file.dataset.paths);
  const proof = get("a", file.closest(".stage-item"));
  check(/^#L\d+$/.test(proof.hash), "Missing line reference: " + proof.href);
  for (const option of menu.options) {
    const path = paths[option.value];
    check(path, "Missing " + option.value + " artifact");
    for (const layout of [false, true]) {
      const expected = path + (layout ? ".layout.json" : "");
      query(layout ? ("C:/Work/sdk/share/termin/" + expected).replaceAll("/", "\\")
                   : "/sdk/share/termin/" + expected);
      const result = shown();
      check(result.length === 1 && result[0] === file && file.textContent === expected &&
            sidecar.checked === layout && menu.value === option.value, "Wrong stage for " + input.value);
      variants++;
    }
  }
}
get(".stage-options button", root).click();
check(shown().length === files.length && menu.value === "vulkan" && !sidecar.checked, "Cannot reset stages");
check(root.scrollWidth <= root.clientWidth + 1, "Shader directory overflow");
query("not-in-catalog");
check(!shown().length, "Unexpected matches");
query("vs_cap_main");
change(menu, "d3d11");
check(shown().length === 2 && shown().every(file => file.textContent.endsWith(".vs.cso")), "D3D vertex programs");
query("skybox vertex");
check(shown().length === 1, "Skybox lookup");
return [files.length, variants];
