(() => {
  "use strict";
  const root = document.getElementById("tplt");
  const part = id => document.getElementById("tp-" + id);
  const source = part("source"), file = part("file"), offset = part("offset");
  const record = part("record"), field = part("field"), error = part("error");
  const types = {
    U: "uint32", I: "int32", F: "float32", T: "UTF-8", M: "ASCII"
  };
  // Match the exact field order in tc_pipeline_template_serialize, including
  // optional color and depth values that occupy space when their flags are off.
  const sections = [
    ["Заголовок", "Mmagic Ubinary_version Udescriptor_version Uexecution_model Tname " +
      "Upass_count Uresource_count Udependency_count Utarget_count Uresource_view_count Ufbo_composition_count"],
    ["Проход", "Ttype_name Tname Tparameters Tviewport_name"],
    ["Ресурс", "Tname Tresource_type Tformat Tviewport_name Iwidth Iheight Fscale Usamples Uarray_layers Uflags " +
      "Fclear_color[0] Fclear_color[1] Fclear_color[2] Fclear_color[3] Fclear_depth Uinitialization_flags"],
    ["Связь", "Upass_index Tresource Uaccess"],
    ["Выход", "Tviewport_name Texport_name Ucolor_content Iwidth Iheight"],
    ["Вложение", "Tname Tparent Uattachment"],
    ["Составной FBO", "Tname Tcolor Tdepth"]
  ].map(([label, schema]) => ({label, schema: schema.split(" ")}));
  const names = [0, 1, 0, 1, 1, 0, 0];
  const hex = byte => byte.toString(16).padStart(2, "0").toUpperCase();
  const raw = sample => Uint8Array.from(atob(sample.data), ch => ch.charCodeAt(0));
  const initial = raw(root.samples[0]);
  let bytes, records, builtIn, revision = 0;

  function parse(data) {
    const view = new DataView(data.buffer, data.byteOffset, data.byteLength);
    const decoder = new TextDecoder("utf-8", {fatal: true, ignoreBOM: true});
    let next = 0;
    function consume(n) {
      if (next + n > data.length) throw Error("Данные обрываются в поле со смещением " + next + ".");
      next += n;
    }
    function read(token) {
      const code = token[0], key = token.slice(1), start = next;
      consume(4);
      let value;
      if (code === "M") value = String.fromCharCode(...data.slice(start, next));
      if (code === "I") value = view.getInt32(start, true);
      if (code === "F") value = view.getFloat32(start, true);
      if (code === "U") value = view.getUint32(start, true);
      if (code === "T") {
        const size = view.getUint32(start, true);
        consume(size);
        try {
          value = decoder.decode(data.subarray(start + 4, next));
        } catch {
          throw Error("Не удалось прочитать UTF-8 по смещению " + (start + 4) + ".");
        }
      }
      return {key, value, code, start, end: next};
    }
    if (data.length < 16 || view.getUint32(0, false) !== 0x54504c54) {
      throw Error("Нужен скомпилированный файл с сигнатурой TPLT.");
    }
    if (view.getUint32(4, true) !== 5 || view.getUint32(8, true) !== 5) {
      throw Error("Здесь показана версия 5 конверта и описания.");
    }
    const header = sections[0].schema.map(read);
    const rows = [{fields: header, label: sections[0].label}];
    const counts = header.slice(5).map(f => f.value);
    if (counts.reduce((a, b) => a + b) > 5000) {
      throw Error("В этом просмотрщике можно открыть до 5 000 записей за раз.");
    }
    for (let section = 1; section < sections.length; ++section) {
      for (let i = 0; i < counts[section - 1]; ++i) {
        const fields = sections[section].schema.map(read);
        const title = fields[names[section]].value;
        const label = sections[section].label + " " + i + " · " + (title.slice(0, 64) || "∅");
        rows.push({fields, label});
      }
    }
    if (next !== data.length) throw Error("После последней записи осталось байтов " + (data.length - next) + ".");
    return rows;
  }

  function options(select, choices) {
    select.replaceChildren(...choices.map((name, i) => new Option(name, String(i))));
  }

  function render(row, index, at) {
    const fields = records[row].fields;
    if (field.dataset.row !== String(row)) {
      options(field, fields.map(f => f.key));
      field.dataset.row = String(row);
    }
    const f = fields[index];
    record.value = String(row);
    field.value = String(index);
    offset.value = at ?? f.start;
    const pos = Number(offset.value);
    const label = types[f.code] + " · " + f.start + "–" + (f.end - 1);
    part("span").textContent = label + (f.code === "T" ? " · байтов текста " + (f.end - f.start - 4) : "");
    const value = String(f.value);
    part("value").textContent = value.length > 2000 ? value.slice(0, 2000) + "…" : value || "пустая строка";
    const start = pos - pos % 8;
    part("line").textContent = "Смещение " + pos + " · 0x" + hex(bytes[pos]);
    const reference = part("origin");
    reference.textContent = builtIn && pos < initial.length && initial[pos] !== bytes[pos]
      ? "В первом образце на этом месте 0x" + hex(initial[pos]) : "";
    const cells = [];
    for (let n = Math.max(start - 8, 0); n < Math.min(bytes.length, start + 16); ++n) {
      const cell = document.createElement("button");
      cell.type = "button";
      cell.textContent = hex(bytes[n]);
      cell.title = "Байт " + n;
      cell.setAttribute("aria-label", cell.title + " · " + cell.textContent);
      cell.setAttribute("aria-pressed", String(n === pos));
      cell.classList.toggle("tp-inside", n >= f.start && n < f.end);
      cell.addEventListener("click", () => {
        seek(n);
        part("bytes").querySelector('[aria-pressed="true"]').focus({preventScroll: true});
      });
      cells.push(cell);
    }
    part("bytes").replaceChildren(...cells);
    part("previous").disabled = f.start === 0;
    part("next").disabled = f.end === bytes.length;
  }

  function seek(pos) {
    const row = records.findIndex(r => r.fields.at(-1).end > pos);
    render(row, records[row].fields.findIndex(f => f.end > pos), pos);
  }

  function show(data, name, sample) {
    const rows = parse(data);
    bytes = data;
    records = rows;
    builtIn = Boolean(sample);
    const desc = part("info");
    let diff = "";
    if (sample) {
      let i = 0;
      while (i < data.length && i < initial.length && initial[i] === data[i]) ++i;
      diff = i === initial.length && i === data.length ? "Совпадает с первым образцом" : "Первое отличие на " + i;
    }
    desc.textContent = [name, data.length + " байт", diff].filter(Boolean).join(" · ");
    part("uuid").textContent = sample ? "UUID ресурса   " + sample.uuid : "UUID в файле не хранится";
    field.dataset.row = "";
    options(record, rows.map(r => r.label));
    offset.max = data.length - 1;
    error.hidden = true;
    if (sample === root.samples[3]) {
      const beam = rows.find(row => row.fields[0].value === "beam");
      const depth = beam?.fields.find(f => f.key === "clear_depth");
      seek(depth ? depth.start + 2 : 0);
    } else {
      seek(rows[0].fields[4].start);
    }
  }

  function choose() {
    ++revision;
    const sample = root.samples[Number(source.value)];
    if (!sample) return;
    if (source.options.length > root.samples.length) source.remove(root.samples.length);
    show(raw(sample), "", sample);
    file.value = "";
  }
  file.addEventListener("change", async () => {
    const request = ++revision;
    const selected = file.files[0];
    if (!selected) return;
    try {
      if (selected.size > 8 * 1024 * 1024) throw Error("Размер файла превышает 8 МиБ.");
      const data = new Uint8Array(await selected.arrayBuffer());
      if (request !== revision) return;
      show(data, selected.name, null);
      const i = root.samples.length;
      source.options[i] = new Option("Открытый файл", "file");
      source.options[i].disabled = true;
      source.selectedIndex = i;
    } catch (problem) {
      if (request !== revision) return;
      error.hidden = false;
      error.textContent = "Файл не открыт. " + problem.message + " Показаны прежние данные.";
    } finally {
      if (request === revision) file.value = "";
    }
  });
  const selectedField = () => records[record.selectedIndex].fields[field.selectedIndex];
  source.addEventListener("change", choose);
  offset.addEventListener("input", () => {
    if (offset.validity.valid && offset.value !== "") seek(offset.valueAsNumber);
  });
  offset.addEventListener("change", () => {
    if (!offset.validity.valid || offset.value === "") seek(selectedField().start);
  });
  record.addEventListener("change", () => render(record.selectedIndex, 0));
  field.addEventListener("change", () => render(record.selectedIndex, field.selectedIndex));
  part("previous").addEventListener("click", () => {
    const at = selectedField().start;
    if (at > 0) seek(records.find(r => r.fields.at(-1).end >= at).fields.find(f => f.end === at).start);
  });
  part("next").addEventListener("click", () => {
    const at = selectedField().end;
    if (at < bytes.length) seek(at);
  });
  choose();
  root.hidden = false;
})();
