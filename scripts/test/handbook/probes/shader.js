const host = get("#shader-layout:not([hidden])"), q = key => get("#sl-" + key);
const {examples, shadow} = host.samples, words = [];
const choose = (id, index) => change(q(id), q(id).options[index].value);
const at = offset => change(q("byte"), offset, "input");
const block = examples[0].layout.resources.find(r => r.name === "shadow_block");
const camera = block.fields.find(f => f.name === "u_camera_view_depth");
check(q("byte").valueAsNumber === camera.offset && q("resource").value === block.name, "Missing shadow example");
check(block.size * 2 === shadow.length, "Shadow bytes do not match the reflected layout");
for (let offset = 0; offset < block.size; offset += 16) {
  at(offset);
  const bytes = all("#sl-words button");
  const actual = bytes.map(b => b.textContent).join("");
  check(bytes[0].getAttribute("aria-pressed") === "true" && actual === shadow.slice(2 * offset, 2 * offset + 32),
        "Shadow bytes at " + offset + ": " + actual);
  words.push(all("#sl-words span").map(span => Number(span.textContent.replace(",", "."))));
}
let resources = 0, fields = 0;
check(examples.length === 8 && q("example").length === 8, "Missing shader stages");
for (const [i, example] of examples.entries()) {
  choose("example", i);
  check(q("resource").length === example.layout.resources.length, "Resources in " + example.file);
  for (const [j, block] of example.layout.resources.entries()) {
    choose("resource", j);
    resources++;
    check(q("resource").value === block.name && q("block").hidden === !block.size, "Wrong resource " + block.name);
    for (const [k, field] of (block.fields || []).entries()) {
      const row = q("fields").children[k];
      row.click();
      check(q("byte").valueAsNumber === field.offset, "Wrong start of " + field.name);
      at(field.offset + field.size - 1);
      check(row.getAttribute("aria-current") === "true", "Wrong end of " + field.name);
      fields++;
    }
    if (block.size) {
      at(block.size - 1);
      check(q("next").disabled, "Overran " + block.name);
    }
    check(host.scrollWidth <= host.clientWidth + 1, "Overflow at " + block.name);
  }
}
check(resources === 24 && fields === 50, "Resources and fields: " + resources + "/" + fields);

async function load(contents) {
  const files = new DataTransfer(), input = q("input");
  files.items.add(new File([contents], "Проверка.layout.json", {type: "application/json"}));
  input.files = files.files;
  await input.onchange();
  return q("error").hidden;
}
for (const {file, layout} of examples.slice()) {
  check(await load(JSON.stringify(layout)), "Cannot reopen " + file);
  check(q("resource").length === layout.resources.length && q("example").length === 9, "Upload " + file);
}
const texture = {name: "color<0>", kind: "texture", set: 0, binding: 4,
                 d3d11: {register_class: "t", register_index: 4, sampler_register_index: 0}};
const sidecar = resources => JSON.stringify({version: 2, stage: "fragment", target: "d3d11", resources});
check(await load(sidecar([texture])) && q("resource").value === texture.name &&
      q("info").textContent.includes("t4 · s0"), "D3D11 texture and sampler");
const field = {name: "f", offset: 0, size: 8};
const invalid = ["{", "null", "x".repeat(2 * 1024 * 1024 + 1), '{"version":4,"target":"other","resources":[]}',
  ...[{size: 3, fields: [field]}, {size: 16, fields: [field, field]}, {fields: "oops"},
      {scope: {}}, {binding: -2}].map(m => sidecar([{...texture, ...m}]))];
for (const [i, contents] of invalid.entries()) {
  check(!await load(contents) && q("info").textContent.includes("t4 · s0"), "Invalid layout " + i + " replaced a good one");
}
check(await load(sidecar([])) && q("resource").disabled && q("block").hidden, "Empty layout");
return {words, shadow, cameraOffset: camera.offset};
