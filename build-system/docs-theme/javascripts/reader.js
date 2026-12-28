(() => {
  const fold = value => value.toLowerCase().replaceAll("ё", "е");
  const word = /[a-zа-я0-9_]/i;

  function terms(text) {
    const words = text.match(/[a-zа-я0-9_+#.:-]+/giu) || [];
    return [...new Set(words.map(q => q.replace(/^[.:]+|[.:]+$/g, "")).filter(q => /[a-zа-я0-9_]/i.test(q)))]
      .map(value => {
        // Keep identifiers literal. For a Russian word also try its oblique forms.
        const root = /^[а-я]{5,}$/.test(value)
          ? value.replace(/(?:иями|ами|ями|ому|ему|ого|его|ыми|ими|ой|ом|ем|ия|ий|ие|ию|ая|ые|ый|ей|ую|ых|им|ям|ах|ях|ов|ам|юю|ь|ы|а|у|е|и|о|я|ю)$/, "")
          : value;
        return { value, root: root.length >= 4 ? root : value };
      });
  }

  function whole(field, at, end) {
    return (!at || !word.test(field[at - 1])) && (end === field.length || !word.test(field[end]));
  }

  function strength(field, term) {
    let at = field.indexOf(term.value);
    if (at < 0) return term.root !== term.value && field.includes(term.root) ? 1 : 0;
    while (at >= 0) {
      const end = at + term.value.length;
      if (whole(field, at, end)) return 4;
      at = field.indexOf(term.value, end);
    }
    return 2;
  }

  function frequency(field, value) {
    let count = 0;
    let at = field.indexOf(value);
    for (let n = 0; at >= 0 && n < 8; n++) {
      count += whole(field, at, at + value.length) ? 1 : .25;
      at = field.indexOf(value, at + value.length);
    }
    return Math.min(4, count);
  }

  function prepare(catalogue, base) {
    return catalogue.pages.map(page => ({
      ...page, base, site: catalogue.site,
      label: fold(page.title), group: fold(page.section),
      entries: page.entries.map(([id, title, text, inline = ""]) => ({
        id, title, text, label: fold(title), body: fold(text), inline: fold(inline),
      })),
    }));
  }

  function included(page, scope) {
    return scope === "all" || page.archive === (scope === "archive");
  }

  // One hit per page. Its best section must contain all the words, allowing
  // matches in the section title or a parent heading.
  function find(pages, query, words, scope) {
    const entries = [];
    if (!words.length) return entries;
    for (const page of pages) {
      if (!included(page, scope)) continue;
      const titleHits = words.map(term => strength(page.label, term) * 7);
      const groupHits = words.map(term => strength(page.group, term));
      const titleScore = page.label === query ? 250 : page.label.includes(query) ? 70 : 0;
      let best = null;
      for (const part of page.entries) {
        if (page.label === query && part.id) continue;
        let rank = titleScore + (titleScore && !part.id ? 1 : 0);
        let matches = true;
        for (let i = 0; i < words.length; i++) {
          const term = words[i];
          const inText = strength(part.body, term);
          const hit = Math.max(titleHits[i], strength(part.label, term) * 5, inText * 2, groupHits[i]);
          if (!hit) {
            matches = false;
            break;
          }
          rank += hit;
          if (inText && term.value.length > 2) {
            // Inline names in descriptions and API tables outweigh repeated calls in samples.
            rank += frequency(part.body, term.value);
            if (strength(part.inline, term) === 4) rank += 4 + 2 * frequency(part.inline, term.value);
          }
        }
        if (!matches) continue;
        // A phrase repeated in the page and section titles is one clue.
        // Prefer a page about the term to a subsection using it in passing.
        if (!titleScore && part.label.includes(query)) rank += 42;
        if (titleScore && !part.id && words.length > 1) rank += 25;
        if (words.length > 1 && part.body.includes(query)) rank += 28;
        // A leading phrase outweighs a passing mention in a table of links.
        if (part.body.startsWith(query)) rank += words.length > 1 ? 20 : 3;
        if (page.label !== query) rank *= page.boost;
        if (!best || rank > best.rank) best = { page, part, rank };
      }
      if (best) entries.push(best);
    }
    return entries.sort((a, b) => Number(a.page.archive) - Number(b.page.archive) || b.rank - a.rank);
  }

  const source = document.currentScript;
  const root = new URL("../", source.src);
  const bases = JSON.parse(source.dataset.catalogues).map(dir => new URL(dir + "/", root));
  const openButton = document.querySelector("#reader-open");
  const dialog = document.querySelector("#reader");
  const input = dialog.querySelector("input");
  const scope = dialog.querySelector("select");
  const status = dialog.querySelector("output");
  const scroller = dialog.querySelector(".reader-scroll");
  const tips = dialog.querySelector(".reader-tips");
  const list = dialog.querySelector("ol");
  const more = dialog.querySelector(".reader-more");
  let pages, loading, words, query, hits, timer;

  function load(base) {
    return new Promise((resolve, reject) => {
      const file = document.createElement("script");
      file.src = new URL("search/reader.js", base);
      file.onerror = () => {
        file.remove();
        reject(new Error("Не удалось открыть " + file.src));
      };
      file.onload = () => {
        file.remove();
        resolve(file.catalogue);
      };
      document.head.append(file);
    }).then(data => prepare(data, base));
  }

  function node(tag, value) {
    const element = document.createElement(tag);
    if (value) element.textContent = value;
    return element;
  }

  function highlight(element, value) {
    const body = fold(value);
    let at = 0;
    while (at < value.length) {
      let next = value.length;
      let length = 0;
      for (const { value, root } of words) {
        const match = body.includes(value) ? value : root;
        const i = body.indexOf(match, at);
        if (i >= 0 && (i < next || i === next && length < match.length)) {
          next = i;
          length = match.length;
        }
      }
      element.append(value.slice(at, next));
      if (length) element.append(node("mark", value.slice(next, next + length)));
      at = next + length;
    }
  }

  function snippet({ text, body }) {
    const first = body.indexOf(query);
    const matches = words.map(w => body.indexOf(w.root)).filter(i => i >= 0);
    const at = first >= 0 ? first : Math.min(...matches, body.length);
    let start = at === body.length ? 0 : Math.max(0, at - 76);
    const gap = body.indexOf(" ", start);
    if (start && gap >= 0 && gap < at) start = gap + 1;
    let end = start + 210;
    if (end < text.length) {
      const stop = text.lastIndexOf(" ", end);
      if (stop > start + 168) end = stop;
    }
    return (start ? "… " : "") + text.slice(start, end).trim() + (end < text.length ? " …" : "");
  }

  function row({ page, part }) {
    const li = node("li");
    const a = node("a");
    const link = new URL(page.path + (page.base.protocol === "file:" ? "index.html" : ""), page.base);
    if (part.id) link.hash = part.id;
    a.href = link;
    const source = [page.archive && "История", page.site, page.section].filter(Boolean).join(" / ");
    const title = node("strong");
    highlight(title, page.title);
    if (part.title && page.label !== part.label) {
      const heading = node("span");
      highlight(heading, part.title);
      title.append(" › ", heading);
    }
    const excerpt = node("p");
    highlight(excerpt, snippet(part));
    a.append(node("small", source), title, excerpt);
    li.append(a);
    return li;
  }

  function appendRows() {
    const start = list.children.length;
    const batch = hits.slice(start, start + 10);
    list.append(...batch.map(row));
    more.hidden = list.children.length === hits.length;
    return list.children[start];
  }

  function suggest(label, run) {
    const button = node("button", label);
    button.type = "button";
    button.addEventListener("click", () => {
      run();
      refresh();
      input.focus();
    });
    tips.append(button);
  }

  function refresh() {
    clearTimeout(timer);
    if (!pages) return;
    query = fold(input.value).trim().replace(/\s+/g, " ");
    words = terms(query);
    list.replaceChildren();
    tips.replaceChildren();
    scroller.scrollTop = 0;
    hits = find(pages, query, words, scope.value);
    appendRows();
    if (query && hits.length) {
      status.textContent = "Найдено статей: " + hits.length;
    } else if (query) {
      status.textContent = "Ничего не найдено";
      tips.append(node("p", "Попробуйте часть названия или оставьте одно слово."));
      if (scope.value !== "all" && find(pages, query, words, "all").length) {
        suggest("Искать во всех статьях", () => { scope.value = "all"; });
      }
    } else {
      status.textContent = "Статей в поиске: " + pages.filter(p => included(p, scope.value)).length;
      tips.append(node("p", "Можно искать по имени в коде, команде или нескольким словам."));
      const examples = scope.value === "archive" ? ["рендеринг", "Python", "scene"]
        : ["global_position", "termin init", "MeshRenderer", "raycast_closest", "маяк"];
      for (const text of examples) suggest(text, () => { input.value = text; });
      tips.append(node("p", "В историю входят планы, разборы и решения, принятые по ходу разработки."));
    }
  }

  async function open() {
    dialog.showModal();
    input.focus();
    input.select();
    if (!pages) {
      status.textContent = "Открываю указатель…";
      tips.replaceChildren();
      try {
        loading ??= Promise.all(bases.map(load));
        pages = (await loading).flat();
      } catch (error) {
        loading = null;
        console.error(error);
        status.textContent = "Поиск недоступен";
        tips.append(node("p", "Не удалось открыть указатель. Закройте поиск и попробуйте ещё раз."));
        return;
      }
    }
    refresh();
  }

  document.body.append(dialog);
  openButton.hidden = false;
  openButton.addEventListener("click", open);
  dialog.querySelector(".reader-tools button").addEventListener("click", () => dialog.close());
  dialog.addEventListener("click", event => {
    if (event.target === dialog || event.target.closest("a")) dialog.close();
  });
  input.addEventListener("input", () => {
    clearTimeout(timer);
    timer = setTimeout(refresh, 90);
  });
  scope.addEventListener("change", refresh);
  more.addEventListener("click", () => appendRows().querySelector("a").focus());

  document.addEventListener("keydown", event => {
    if (event.isComposing || event.altKey || event.metaKey || event.ctrlKey) return;
    const target = event.target;
    if (!dialog.open) {
      if (event.key !== "/" || target.matches("input, textarea, select") || target.isContentEditable) return;
      event.preventDefault();
      open();
    } else if (event.key === "Escape" && target === input) {
      event.preventDefault();
      dialog.close();
    } else if (target === input && event.key === "Enter") {
      event.preventDefault();
      refresh();
      list.querySelector("a")?.click();
    } else if (event.key === "ArrowDown" || event.key === "ArrowUp") {
      if (target !== input && !list.contains(target)) return;
      event.preventDefault();
      if (target === input) {
        refresh();
        list.querySelector("a")?.focus();
      } else {
        const li = target.closest("li");
        if (event.key === "ArrowUp") (li.previousElementSibling?.querySelector("a") || input).focus();
        else if (li.nextElementSibling) li.nextElementSibling.querySelector("a").focus();
        else if (!more.hidden) appendRows().querySelector("a").focus();
      }
    }
  });
})();
