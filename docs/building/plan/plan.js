(() => {
  const panel = document.getElementById("sdk-plan");
  if (!panel) return;
  const [customBuild, customSdk] = panel.querySelectorAll("input");
  const rows = panel.querySelectorAll(".sp-choice");
  const commands = panel.querySelectorAll("details code");
  const output = panel.querySelector("output");

  function plan(row, second) {
    const [stage, profile, config] = [...row.querySelectorAll("select")].map(s => s.value);
    const suffix = profile === "full" ? "" : "-" + profile;
    const changeBuild = second && customBuild.checked;
    const changeSdk = second && customSdk.checked;
    const cmake = changeBuild ? "build/other/cmake" : "build/" + config + suffix;
    const sdk = changeSdk ? "build/other/sdk" : "sdk" + suffix;
    const args = [];
    if (changeBuild) args.push('BUILD_DIR="$PWD/' + cmake + '"');
    if (changeSdk) args.push('SDK_PREFIX="$PWD/' + sdk + '"');
    const target = stage === "sdk" ? (profile === "full" ? "" : ":" + profile) : ":" + stage;
    args.push("task build" + target, "--");
    if (stage !== "sdk") args.push("--profile=" + profile);
    if (config === "Debug") args.push("--debug");
    args.push("--dry-run");
    return { cmake, sdk, command: args.join(" "), stage };
  }

  function render() {
    const a = plan(rows[0], false);
    const b = plan(rows[1], true);
    for (const card of panel.querySelectorAll("[data-location]")) {
      const field = card.dataset.location;
      const same = a[field] === b[field];
      const [first, second] = card.querySelectorAll("code");
      first.textContent = a[field];
      second.textContent = b[field];
      card.dataset.same = String(same);
      card.querySelector("em").textContent = same ? "Один каталог" : "Разные каталоги";
    }
    const build = a.cmake === b.cmake ? "Вторая команда снова настроит то же дерево CMake." :
      "У каждой сборки свой кэш CMake.";
    const install = a.sdk !== b.sdk ? "Для установок выбраны разные каталоги." :
      b.stage === "sdk" ? "Вторая сборка обновит первую установку." :
      "Отдельная стадия изменит файлы первой установки без проверки всего SDK.";
    output.textContent = build + " " + install;
    commands[0].textContent = a.command;
    commands[1].textContent = b.command;
  }

  panel.addEventListener("change", render);
  render();
  panel.hidden = false;
})();
