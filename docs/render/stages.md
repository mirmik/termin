---
hide:
  - toc
---

# Указатель встроенных шейдеров

Файл [`termin-engine-screen-line.slang`](stages.md?find=termin-engine-screen-line.slang)
содержит несколько вершинных программ. Отрезок начинается с `vs_main`,
его окончание — с `vs_cap_main`, стык — с `vs_join_main`. В указателе
ссылка на файл ведёт к точке входа выбранной стадии.

Для каждой стадии из [каталога](../builtin-shader-catalog.md) показан
путь после [компиляции](artifacts.md). В конкретном SDK может быть
установлена только часть программ и профилей.

<link rel="stylesheet" href="../../stylesheets/lookup.css">
<link rel="stylesheet" href="stages.css">
<div class="tcatalog" id="stage-directory" markdown="1">
<div class="tcatalog-tools" hidden>
<label>Имя, UUID, точка входа или путь<input type="search" placeholder="Например, vs_cap_main" autocomplete="off"></label>
<label>Цель компиляции<select>
<option value="vulkan">Vulkan</option>
<option value="opengl">OpenGL 4.5</option>
<option value="opengl330">OpenGL 3.3</option>
<option value="webgpu">WebGPU</option>
<option value="webgl2">WebGL 2</option>
<option value="d3d11">Direct3D 11</option>
</select></label>
<div class="stage-options"><label><input type="checkbox"> Описания ресурсов <code>.layout.json</code></label><button type="button">Сбросить</button></div>
<output aria-live="polite"></output>
</div>

<!-- builtin shader stages -->

</div>
<script src="stages.js" defer></script>
