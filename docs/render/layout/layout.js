(() => {
  "use strict";
  const root = document.getElementById("shader-layout");
  const { examples, shadow } = root.samples;
  const byId = id => document.getElementById("sl-" + id);
  const el = (tag, text) => {
    const node = document.createElement(tag);
    node.textContent = text;
    return node;
  };
  const select = byId("example");
  const resource = byId("resource");
  const slider = byId("range");
  const index = byId("byte");
  const input = byId("input");
  const error = byId("error");
  const raw = new DataView(Uint8Array.from(shadow.match(/../g), h => parseInt(h, 16)).buffer);
  const integer = n => Number.isSafeInteger(n) && n >= 0 && n <= 0xffffffff;
  const object = v => v !== null && typeof v === "object" && !Array.isArray(v);
  const string = s => typeof s === "string" && s.length > 0;
  let current, block, fields, hasData, request = 0;
  function verify(layout) {
    if (!object(layout) || ![1, 2, 3].includes(layout.version) || !string(layout.target) ||
        (layout.stage != null && !string(layout.stage)) ||
        !Array.isArray(layout.resources)) throw Error("Нужно описание стадии Termin версии 1, 2 или 3.");
    for (const r of layout.resources) {
      if (!object(r) || !string(r.name) || !string(r.kind) ||
          (r.scope != null && typeof r.scope !== "string") ||
          !integer(r.set) || !integer(r.binding) || !integer(r.size ?? 0) ||
          !Array.isArray(r.fields ?? [])) throw Error("Не удалось прочитать описание ресурса.");
      if (r.webgpu && (!integer(r.webgpu.group) || !integer(r.webgpu.binding))) {
        throw Error("В описании WebGPU не указаны группа и привязка.");
      }
      if (r.d3d11 && (!string(r.d3d11.register_class) || !integer(r.d3d11.register_index) ||
                      (r.d3d11.sampler_register_index != null && !integer(r.d3d11.sampler_register_index)))) {
        throw Error("В описании D3D11 не указан регистр.");
      }
      for (const field of r.fields ?? []) {
        if (!object(field) || !string(field.name) || !integer(field.offset) ||
            (field.type != null && typeof field.type !== "string") ||
            !integer(field.size) || field.size === 0 || field.offset + field.size > (r.size ?? 0)) {
          throw Error("Проверьте имена полей и границы блока " + r.name + ".");
        }
      }
      if (r.fields) {
        r.fields.sort((a, b) => a.offset - b.offset);
        for (let i = 1; i < r.fields.length; ++i) {
          const prev = r.fields[i - 1];
          if (prev.offset + prev.size > r.fields[i].offset) throw Error("Поля " + r.name + " перекрываются.");
        }
      }
    }
  }

  function placement(r) {
    const w = r.webgpu, d = r.d3d11;
    if (w) {
      const pairs = ["group " + w.group, "binding " + w.binding];
      if (integer(w.sampler_binding)) pairs.push("sampler " + w.sampler_binding);
      return pairs.join(" · ");
    }
    if (d) {
      let slot = d.register_class + d.register_index;
      if (r.kind === "texture" && d.sampler_register_index !== null) {
        slot += " · s" + (d.sampler_register_index ?? d.register_index);
      }
      return slot;
    }
    return "set " + r.set + " · binding " + r.binding;
  }

  const fieldAt = byte => fields.findIndex(f => byte >= f.offset && byte < f.offset + f.size);
  const colorAt = i => i < 0 ? "" : "var(--c" + (i % 5) + ")";
  const dataType = byte => byte < 16 || fields[fieldAt(byte)]?.name === "u_shadow_first" ? "int" : "float";
  function showByte(byte, editing = false) {
    const line = byte - byte % 16;
    const pos = fieldAt(byte);
    slider.value = byte;
    if (!editing) index.value = byte;
    byId("prev").disabled = byte < 16;
    byId("next").disabled = byte + 16 >= block.size;
    const cursor = fields[pos];
    const label = cursor ? cursor.name + " + " + (byte - cursor.offset)
                         : fields.length ? "вне описанных полей" : "нет описания полей";
    byId("caption").textContent = "Байт " + byte + " · " + label;
    const list = byId("fields");
    for (const row of list.querySelectorAll("[aria-current]")) row.removeAttribute("aria-current");
    if (cursor) list.children[pos].setAttribute("aria-current", "true");
    const words = byId("words");
    words.replaceChildren();
    for (let start = line; start < line + 16; start += 4) {
      const word = el("div", "");
      word.className = "sl-word";
      const strip = el("div", "");
      for (let j = start; j < start + 4; ++j) {
        if (j >= block.size) continue;
        const b = el("button", hasData ? shadow.slice(j * 2, j * 2 + 2) : "+" + (j - line));
        b.type = "button";
        b.tabIndex = -1; // The adjacent number and range inputs give keyboard access to every byte.
        b.title = "Байт " + j;
        b.setAttribute("aria-label", b.title);
        const paint = colorAt(fieldAt(j));
        if (paint) b.style.background = paint;
        b.setAttribute("aria-pressed", j === byte);
        b.onclick = () => showByte(j);
        strip.append(b);
      }
      word.append(strip);
      if (hasData) {
        const value = dataType(start) === "int" ? raw.getInt32(start, true) : raw.getFloat32(start, true);
        word.append(el("span", value.toString().replace(".", ",")));
      }
      words.append(word);
    }
    const last = Math.min(line + 15, block.size - 1);
    byId("key").textContent = "Строка " + line + "–" + last + (hasData
      ? " · байты в шестнадцатеричной записи, ниже " + dataType(line) + "32"
      : " · смещения от начала строки");
  }
  function showResource(byte) {
    block = current.layout.resources[resource.selectedIndex];
    const info = byId("info");
    info.replaceChildren();
    byId("block").hidden = !block || !block.size;
    if (!block) {
      info.textContent = "У этой стадии нет ресурсов.";
      return;
    }
    const meta = [block.kind, block.scope || "без области", placement(block)];
    if (block.size) meta.push(block.size + " Б");
    info.textContent = meta.join(" · ");
    if (!block.size) return;
    hasData = current === examples[0] && block.name === "shadow_block";
    fields = block.fields || [];
    index.max = slider.max = block.size - 1;
    const chart = byId("chart");
    const rows = byId("fields");
    chart.replaceChildren();
    rows.replaceChildren();
    fields.forEach((f, i) => {
      const piece = el("span", "");
      piece.style.left = 100 * f.offset / block.size + "%";
      piece.style.width = 100 * f.size / block.size + "%";
      piece.style.backgroundColor = colorAt(i);
      chart.append(piece);
      const row = el("button", "");
      row.type = "button";
      row.style.setProperty("--chip", colorAt(i));
      row.append(el("span", f.offset + "–" + (f.offset + f.size - 1)), el("bdi", f.name),
                 el("span", (f.type ? f.type + " · " : "") + f.size + " Б"));
      row.onclick = () => showByte(f.offset);
      rows.append(row);
    });
    showByte(Math.min(byte, block.size - 1));
  }
  function showStage() {
    current = examples[select.selectedIndex];
    const layout = current.layout;
    const title = [layout.target, layout.stage, current.file].filter(Boolean).join(" · ");
    byId("title").textContent = title;
    resource.replaceChildren();
    for (const r of layout.resources) resource.add(new Option(r.name));
    resource.disabled = !layout.resources.length;
    const pos = layout.resources.findIndex(r => r.name === current.resource);
    if (pos >= 0) resource.selectedIndex = pos;
    showResource(current.byte);
  }

  const count = examples.length;
  for (const item of examples) select.add(new Option(item.label + " · " + item.layout.target));
  input.onchange = async () => {
    const file = input.files[0];
    if (!file) return;
    input.value = "";
    const id = ++request;
    try {
      if (file.size > 2 * 1024 * 1024) throw Error("Файл больше 2 МиБ.");
      const text = await file.text();
      if (id !== request) return;
      const layout = JSON.parse(text);
      verify(layout);
      examples[count] = {file: file.name, layout, byte: 0};
      if (select.length === count) select.add(new Option("Свой файл"));
      select.selectedIndex = count;
      showStage();
      error.hidden = true;
    } catch (e) {
      if (id !== request) return;
      error.hidden = false;
      error.textContent = file.name + " — " + (e instanceof SyntaxError ? "ошибка в JSON." : e.message);
    }
  };
  select.onchange = () => { ++request; error.hidden = true; showStage(); };
  resource.onchange = () => showResource(0);
  slider.oninput = () => showByte(slider.valueAsNumber);
  index.oninput = () => { if (index.validity.valid) showByte(index.valueAsNumber, true); };
  index.onblur = index.onchange = () => { index.value = slider.value; };
  byId("prev").onclick = () => showByte(slider.valueAsNumber - 16);
  byId("next").onclick = () => showByte(slider.valueAsNumber + 16);
  showStage();
  root.hidden = false;
})();
