(() => {
  "use strict";
  const root = document.getElementById("ct-reports");
  const panes = [...root.querySelectorAll(".cr-probes > div")];
  const query = root.querySelector("input[type=search]");
  const mode = root.querySelector("select");
  const table = root.querySelector(".cr-table");
  const output = root.querySelector("output");
  const error = root.querySelector("[role=alert]");
  const titles = {executed:"Пройдена",skip:"Пропуск",outside:"Вне плана",missing:"Нет",failed:"Ошибка"};
  const letters = ["А","Б"];
  const reports = [];
  let generation = 0;
  const require = (ok, why = "Нарушена структура отчёта CTest.") => {
    if (!ok) throw new Error(why);
  };
  function parse(data, source) {
    require(data?.schema === 2 && data.kind === "termin-test-execution" && data.executor === "ctest",
      "Нужен ctest-execution-manifest.json (схема 2).");
    const text = v => typeof v === "string" && v.length > 0;
    const valid = row => text(row?.name) && text(row.module) && text(row.suite_id)
      && Array.isArray(row.capabilities) && row.capabilities.every(text);
    const raw = data.details?.registrations;
    require(raw && [data.profile, data.sdk_profile, data.platform].every(text));
    const selected = new Set();
    require(Array.isArray(raw.selected));
    for (const row of raw.selected) {
      require(valid(row) && !selected.has(row.name));
      selected.add(row.name);
    }
    const rows = new Map();
    for (const group of ["executed","skipped","failed"]) {
      require(Array.isArray(raw[group]));
      for (const row of raw[group]) {
        require(valid(row) && !rows.has(row.name));
        const planned = selected.delete(row.name);
        require(planned || group === "skipped");
        const state = group === "skipped" ? (planned ? "skip" : "outside") : group;
        rows.set(row.name, {
          state, suite: row.suite_id, module: row.module,
          needs: row.capabilities.join(", "), reason: text(row.reason) ? row.reason : ""
        });
      }
    }
    require(!selected.size, "Не у всех выбранных проверок есть результат.");
    return {
      rows, label: [data.platform, data.sdk_profile, data.profile, source].join(" · "),
      info: ["Пройдено " + raw.executed.length, "пропущено " + raw.skipped.length,
             "ошибок " + raw.failed.length].join(" · ")
    };
  }
  function line(parent, tag, content) {
    const node = document.createElement(tag);
    node.textContent = content;
    parent.append(node);
    return node;
  }
  function render() {
    const tokens = query.value.toLowerCase().trim().split(/[\s,]+/).filter(Boolean);
    const keys = new Set(reports.flatMap(({rows}) => [...rows.keys()]));
    const out = document.createDocumentFragment();
    let count = 0;
    for (const name of [...keys].sort()) {
      const pair = reports.map(({rows}) => rows.get(name));
      const states = pair.map(item => item ? item.state : "missing");
      if (mode.value === "diff" && states[0] === states[1]) continue;
      if (mode.value === "failed" && !states.includes("failed")) continue;
      if (mode.value === "skip" && !states.some(s => s === "outside" || s === "skip")) continue;
      const tags = pair.map(v => v && [v.suite, v.needs].filter(Boolean).join(" · "));
      const search = [name, ...tags, ...pair.map(v => v?.module)].join(" ").toLowerCase();
      if (!tokens.every(t => search.includes(t))) continue;
      const entry = document.createElement("div");
      entry.className = "cr-entry";
      entry.setAttribute("role","listitem");
      line(entry, "code", name);
      states.forEach((state,i) => {
        const node = line(entry, "span", titles[state]);
        node.dataset.caption = letters[i];
        node.dataset.state = state;
        node.setAttribute("aria-label", letters[i] + " — " + titles[state]);
      });
      if (tags.every(Boolean) && tags[0] !== tags[1]) {
        tags.forEach((s,i) => line(entry, "small", letters[i] + " · " + s));
      } else {
        line(entry, "small", tags[0] || tags[1]);
      }
      pair.forEach((v,i) => {
        if (v?.reason) line(entry, "small", letters[i] + " · " + v.reason);
      });
      count++;
      out.append(entry);
    }
    if (!count) line(out, "div", "Подходящих строк нет.").className = "cr-empty";
    table.replaceChildren(out);
    table.scrollTop = 0;
    output.textContent = "Показано " + count + " из " + keys.size;
  }
  function show(i, report) {
    reports[i] = report;
    panes[i].querySelector("b").textContent = report.label;
    panes[i].querySelector("small").textContent = report.info;
  }
  function reset() {
    generation++;
    error.hidden = true;
    mode.value = "diff";
    query.value = "";
    terminCTestExample.forEach((data,i) => show(i,parse(data, "пример")));
    render();
  }
  panes.forEach((pane,i) => {
    const field = pane.querySelector("input");
    pane.querySelector("button").addEventListener("click", () => field.click());
    let last = 0;
    field.addEventListener("change", async () => {
      const file = field.files[0];
      if (!file) return;
      const current = generation, request = ++last;
      field.value = "";
      try {
        require(file.size <= 8 * 1024 * 1024, "Размер файла превышает 8 МБ.");
        const contents = await file.text();
        if (current !== generation || request !== last) return;
        const report = parse(JSON.parse(contents), file.name);
        show(i, report);
        error.hidden = true;
        render();
      } catch (e) {
        if (current !== generation || request !== last) return;
        error.textContent = letters[i] + " · " + (e instanceof SyntaxError ?
          "Не удалось прочитать JSON." : e.message) + " Прежний отчёт оставлен на месте.";
        error.hidden = false;
      }
    });
  });
  query.addEventListener("input", render);
  mode.addEventListener("change", render);
  root.querySelector(".cr-head button").addEventListener("click",reset);
  reset();
  root.hidden = false;
})();
