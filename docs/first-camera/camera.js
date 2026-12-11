(() => {
  const figure = document.getElementById("harbor");
  const frame = figure.querySelector("img");
  const caption = figure.querySelector("figcaption");
  const descriptions = [
    "Дом целиком закрывает маяк.",
    "Над правым скатом крыши показался край фонаря.",
    "Фонарь уже виден целиком, но часть башни ещё за домом.",
    "Угол крыши всё ещё перекрывает край красной полосы.",
    "Между крышей и башней видна полоска неба.",
  ];
  const parallelDescriptions = [
    descriptions[0],
    "Камера смотрит прямо. Край фонаря показался над крышей.",
    "Причал почти касается левого края кадра.",
    "Слева уже обрезан скат крыши, а башня ещё частично скрыта.",
    "Маяк виден целиком, но половина дома осталась за кадром.",
  ];

  // В плане одна единица сцены равна 13 делениям. Начало координат в (74, 122).
  const stage = document.createElement("div");
  stage.className = "harbor-stage";
  stage.innerHTML = `
    <svg viewBox="0 0 160 270" aria-hidden="true" fill="currentColor" font-size="14">
      <title>Линия показывает направление взгляда от eye к target</title>
      <text x="80" y="21" font-size="11" letter-spacing="1.5" text-anchor="middle">ВИД СВЕРХУ</text>
      <text x="45" y="62" text-anchor="end">Маяк</text>
      <circle cx="74" cy="57" r="22" fill="#778589" opacity=".35"/>
      <circle cx="74" cy="57" r="10" fill="#fff3d4" stroke="#293940" stroke-width="2"/>
      <circle cx="74" cy="57" r="6" fill="#ce4025"/>
      <path d="M56 226H140 M74 222v8 M87 222v8 M100 222v8 M113 222v8 M126 222v8
               M56 122H140" stroke="currentColor" opacity=".4"/>
      <rect x="52" y="135" width="44" height="37" fill="#b77c4a" opacity=".55"/>
      <text x="45" y="158" text-anchor="end">Дом</text>
      <rect x="56" y="139" width="36" height="28" fill="#db472b"/>
      <rect x="56" y="139" width="18" height="28" fill="#a93119"/>
      <rect x="61" y="146" width="6" height="6" fill="#293940"/>
      <g class="harbor-pose" font-family="monospace" text-anchor="end">
        <text x="48" y="230">eye</text>
        <text x="54" y="126">target</text>
        <defs><line id="harbor-look" y1="226" y2="122"/></defs>
        <use href="#harbor-look" stroke="var(--md-code-bg-color)" stroke-width="4"/>
        <use href="#harbor-look" stroke="currentColor" stroke-width="2"/>
        <circle class="harbor-eye" cy="226" r="6" fill="currentColor"
                stroke="var(--md-code-bg-color)" stroke-width="2"/>
        <circle class="harbor-target" cy="122" r="5" fill="var(--md-code-bg-color)"
                stroke="currentColor" stroke-width="2"/>
      </g>
    </svg>`;

  const controls = document.createElement("div");
  controls.className = "harbor-controls";
  controls.innerHTML = `
    <div role="radiogroup" aria-label="Положение камеры по оси X">
      <b>X</b>
      ${descriptions.map((_, x) => `
        <label><input type="radio" name="harbor-x" value="${x}"><span>${x}</span></label>
      `).join("")}
    </div>
    <code class="harbor-position"></code>
    <label class="harbor-shift"><input type="checkbox">Сдвигать target вместе с eye</label>
    <code class="harbor-aim"></code>`;

  function show() {
    const x = Number(controls.querySelector("input[type=radio]:checked").value);
    const targetX = controls.querySelector("input[type=checkbox]").checked ? x : 0;
    const cx = 74 + 13 * x;
    const tx = 74 + 13 * targetX;
    stage.querySelector(".harbor-eye").setAttribute("cx", cx);
    stage.querySelector(".harbor-target").setAttribute("cx", tx);
    const look = stage.querySelector("#harbor-look");
    look.setAttribute("x1", cx);
    look.setAttribute("x2", tx);
    frame.src = `${targetX ? "shift" : "view"}-${x}.png`;
    frame.alt = `Вид на причал при eye = (${x}, -8, 2) и target = (${targetX}, 0, 2)`;
    controls.querySelector(".harbor-position").textContent = `eye = (${x}, -8, 2)`;
    controls.querySelector(".harbor-aim").textContent = `target = (${targetX}, 0, 2)`;
    caption.textContent = targetX ? parallelDescriptions[x] : descriptions[x];
  }

  controls.addEventListener("change", show);
  controls.querySelector("input").checked = true;
  caption.setAttribute("aria-live", "polite");
  stage.prepend(frame);
  figure.replaceChildren(stage, controls, caption);
  show();
})();
