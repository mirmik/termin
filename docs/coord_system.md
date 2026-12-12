# Системы координат Termin

Для пересчёта между пикселями и сценой см. [проекцию и луч](render/projection.md).
О расположении области на экране см. [цели и области вывода](render/viewports.md).

Единая схема осей и единиц в движке. Все слои (C++ и Python) следуют
ей; любой backend (OpenGL / Vulkan / Direct3D 11) **обязан** выдать этому API такое же
поведение. Никаких «за исключением GL» или «на Vulkan по-другому» в
API слое быть не должно — только внутри backend-адаптеров.

## 1. Pixel / window space (Y+ down, origin top-left)

Используется везде, где речь идёт о пикселях на экране или о пикселях
текстуры:

- `Widget.x / y / width / height`
- `UIRenderer.draw_rect / draw_text / begin_clip`
- `ctx.set_viewport(x, y, w, h)`
- `ctx.set_scissor(x, y, w, h)`
- SDL mouse events
- Framebuffer memory address space, как его видит прикладной код

Ориентация:

- `(0, 0)` — **верхний левый** угол.
- `x` растёт **вправо**.
- `y` растёт **вниз**.

Никаких «y+ up» не бывает. Любое место, где pixel Y идёт вверх, —
баг.

## 2. Clip space (Y+ down, Z ∈ [0, 1])

Это то, что вершинный шейдер выдаёт в `gl_Position.xy / gl_Position.w`.
Используется единая Vulkan-native конвенция:

- `x = -1` — левый край viewport,
- `x = +1` — правый.
- `y = -1` — **верхний** край viewport,
- `y = +1` — **нижний**.
- `z = 0`  — near plane,
- `z = 1`  — far plane.

Любая проекционная матрица (`Mat44::perspective`, `Mat44::orthographic`,
`build_shadow_projection_matrix`, `build_ortho_pixel_to_ndc` в UI / Text2D
/ tcplot) **обязана** давать clip с этими свойствами. `(0, 0)`
пиксель ↔ `(-1, -1)` в clip.

Как backend это обеспечивает:

- **Vulkan** — нативное поведение: viewport `(y, height)` без
  отрицательной высоты, Z нормирован в `[0, 1]`. Никаких `VK_EXT_depth_clip_control`.
- **Modern OpenGL** — вызывает `glClipControl(GL_UPPER_LEFT, GL_ZERO_TO_ONE)`
  при создании устройства и в начале render pass. После этого vertex output
  интерпретируется точно как в Vulkan.
- **OpenGL 3.3 / WebGL2** — не имеют обязательного `glClipControl`.
  `termin_to_native_clip(...)` на единой shader-boundary делает
  `y = -y` и `z = 2z - w`, переводя Termin clip в native GL
  `Y+ up, Z ∈ [-1, 1]`. Матрицы, материалы и scene code не меняются.
- **Direct3D 11** — native viewport mapping противоположен Vulkan по Y
  (`clip_y = +1` попадает в верх viewport). Поэтому engine/camera matrices
  и CPU-side frame uniforms остаются в TerminClip, а vertex shaders выполняют
  `TerminClip -> NativeClip` через `termin_to_native_clip(...)` ровно перед
  записью final `SV_Position`.

Текущая политика для scene, 2D pixel and fullscreen/postprocess render paths
описана в [Clip space policy](architecture/2026-06-26-clip-space-policy.md):
матрицы и shader intermediate math остаются в Termin clip convention, а
conversion в native backend clip выполняется один раз на границе final vertex
output. Backend-internal copy/blit shaders могут быть native-only исключениями,
если они не используют public renderer helpers.

## 3. Window-coordinate parameters (viewport / scissor)

Оба API (`set_viewport`, `set_scissor`) принимают **top-left origin**
пиксели (см. §1). Т.е. `y = 0` — верхний ряд.

Backend-адаптеры:

- **Vulkan** — `VkViewport.y = y, height = +h`; `VkRect2D.offset = (x, y)`.
  Без трюков.
- **OpenGL** — `glClipControl(GL_UPPER_LEFT)` меняет clip→window mapping
  (см. §2), но **не** трогает origin `glViewport` / `glScissor`. Эти
  функции продолжают ожидать bottom-left origin в window coordinates.
  Поэтому OpenGL backend вручную пересчитывает:
  ```
  gl_y = fb_height - (y + height)
  ```
  где `fb_height` — высота текущего render target (читается в
  `begin_render_pass` и кешируется в command list-е).
- **Direct3D 11** — native `D3D11_VIEWPORT.TopLeftY` уже top-left, поэтому
  `set_viewport` передаётся напрямую. Y-согласование для 3D/scene paths
  делается не viewport-ом, а shader-boundary conversion из §2.

Как следствие: вызовы `set_viewport` / `set_scissor` в API слое
всегда передают один и тот же `(x, y, w, h)` на оба backend-а. Никаких
if-branch по backend-у в пользовательском коде.

## 3a. Scissor isolation between render passes

Vulkan хранит scissor/viewport как часть command buffer — `begin_pass`
поднимает чистый набор, закрытие pass очищает. В OpenGL это **глобальное
состояние**, переживающее pass'ы и кадры. Если один pass (например
`Canvas.begin_clip` в UI compose) оставил scissor включённым на
виджет-прямоугольнике, следующий pass (например GPU compositor) откроет
FBO и сделает `glClear` + draw, обрезанные тем же старым rect'ом.

Поэтому `OpenGLCommandList::begin_render_pass` перед `glClear`
вызывает `glDisable(GL_SCISSOR_TEST)` — гарантирует, что каждый pass
стартует с чистым scissor'ом. Вызов `set_scissor` внутри pass-а
включает scissor заново, если нужно.

Бага-признак: «на OpenGL canvas обрезан сверху/снизу, на Vulkan всё
ок» — почти наверняка scissor leaked с предыдущего pass-а.

## 4. Texture memory / sampling

Контракт API: **`v = 0` — визуальный верх содержимого на обоих
backends**. Никакого `flip_v` снаружи бэкенда. Пользовательские
шейдеры и Python API (`UIRenderer.draw_texture`, `Viewport3D`,
`framegraph_debugger`, tcplot и т.д.) пишут Vulkan-style sampling и
получают одинаковую картинку.

Вулкан: memory row 0 — это натурально «визуальный верх» (как для
rendered, так и для uploaded текстур), и `texture(sam, vec2(u, 0))`
сэмплирует именно его. Никаких трюков в бэкенде не нужно.

OpenGL: нативный memory layout — bottom-up (row 0 = визуальный низ,
legacy OpenGL-invariant, не управляется `glClipControl`). Чтобы
API-контракт выглядел одинаково с Vulkan, `OpenGLRenderDevice`
применяет **два симметричных преобразования**, которые гасят друг
друга при парном upload+sample:

1. **Upload** (`upload_texture`, `upload_texture_region`) — CPU Y-flip
   строк перед `glTexSubImage2D`. Пользователь подаёт row 0 = top,
   в GL-памяти строка-верх оказывается на row `h-1`. Для region upload
   вдобавок пересчитывается `y` top-left → bottom-left.
2. **Sampling** — `OpenGLRenderDevice::create_shader` непосредственно
   инжектит backend GLSL overlay: перегрузки `_tgfx_gl_tex(...)` для
   sampler2D / sampler2DShadow и `#define texture _tgfx_gl_tex` /
   `#define texelFetch _tgfx_gl_texel`. В итоге любой `texture(s, uv)`
   превращается в `texture(s, vec2(uv.x, 1.0 - uv.y))`. Для прочих
   семплеров (sampler3D, samplerCube) — pass-through.

Для rendered RT на OpenGL «визуальный верх» оказывается в memory row `h-1`:
на modern tier это задаёт `GL_UPPER_LEFT`, а constrained tier получает тот же
результат shader-side Y-flip-ом. Sampling-шейдерная инверсия попадает прямиком
туда. Симметрия с uploaded путём полная.

Как следствие: никакой `backend == "opengl"` проверки в юзер-коде. Если
где-то появляется такой branch — это регрессия, её место — внутри
`OpenGLRenderDevice` (или расширение backend overlay).

## 4a. Triangle winding / front-face

Стандартное mesh-авторинг — **CCW в view-space** (glTF, FBX, Blender
default). Наша Y-down проекция (§2) visually переворачивает знак Y
и winding в clip-space: mesh, CCW-авторенный в view, приходит CW в
clip/window.

`tgfx::RasterState` использует default `front_face = FrontFace::CCW`.
Это логическая authoring-конвенция: mesh generators и importers передают
стандартный CCW winding без поправок на graphics backend. Y-flip проекции,
viewport orientation и native rasterizer semantics учитываются только в
backend mapping. Поэтому совпадение или несовпадение default-а конкретного
native API с `FrontFace::CCW` не является частью публичного контракта.

Fullscreen/postprocess и действительно двусторонняя геометрия должны явно
задавать `CullMode::None`, а не полагаться на случайную ориентацию вершин.

### Backend-specific mapping для FrontFace

`FrontFace` в API — это **view-space** winding, до Y-flip проекции.
Backends мапят эту энум в нативные константы **не одинаково**:

- **Vulkan** — винуровый rule работает в framebuffer-space (y-down,
  native). Канонический projection/viewport path в итоге требует прямой
  mapping: `FrontFace::CCW → VK_FRONT_FACE_COUNTER_CLOCKWISE`,
  `FrontFace::CW → VK_FRONT_FACE_CLOCKWISE`.
- **Modern OpenGL** с `glClipControl(GL_UPPER_LEFT)` — Khronos спец говорит,
  что эта опция «reverses the interpretation of clockwise and counter-
  clockwise polygons», т.е. `glFrontFace(GL_CW)` ведёт себя как
  `glFrontFace(GL_CCW)` без UPPER_LEFT и наоборот. В итоге прямой
  mapping должен компенсировать эту инверсию:
  `FrontFace::CCW → GL_CW`, `FrontFace::CW → GL_CCW`.
- **OpenGL 3.3 / WebGL2** — shader-boundary Y-flip возвращает native clip
  к `Y+ up`, а lower-left rasterization не инвертирует front-face rule.
  Mapping прямой: `FrontFace::CCW → GL_CCW`, `FrontFace::CW → GL_CW`.
- **Direct3D 11** — получает final vertex position уже адаптированным под
  native D3D11 viewport mapping через `termin_to_native_clip`. Этот conversion
  переворачивает Y на границе shader output, поэтому native winding, который
  видит rasterizer, получается обратным относительно API-level `FrontFace`.
  Поэтому `FrontFace::CCW` мапится в `FrontCounterClockwise = TRUE`, а
  `FrontFace::CW` — в `FrontCounterClockwise = FALSE`.

Net effect: Vulkan, Direct3D 11 и constrained GL используют прямое логическое
значение, а modern OpenGL инвертирует native enum из-за `GL_UPPER_LEFT`.
Эти различия не выходят за backend boundary.

## 5. Projection matrices (scene cameras)

Матрицы [камеры](render/camera.md) определены в
[`mat44.hpp`](https://github.com/mirmik/termin/blob/master/core/termin-base/include/termin/geom/mat44.hpp).

- Конвенция координат наблюдателя (view-space): camera-up = `+Z`,
  camera-forward = `+Y`, camera-right = `+X`. **Это не меняется.**
- Projection кодирует: view-up `+Z` → clip `-Y` (потому что clip Y+
  идёт вниз, см. §2); forward `+Y` → clip `+Z` в `[0, 1]`.
- D3D11 не должен менять camera/view math. D3D11-specific flip применяется
  только в shader helper-е `termin_to_native_clip(...)` на границе final
  vertex output. CPU-side projection/view-projection adapters для 3D/scene
  paths считаются legacy и не должны возвращаться.

Это соглашение обязательно для всех камер, включая `OrbitCamera` графиков,
CAD и shadow-камеры: отдельных view-space конвенций нет. View-матрицы и
перспективная/ортографическая проекции используют общую математику `Mat44`/`Mat44f`.
Направление вверх в view-матрице находится в строке 2, вперёд — в строке 1.

`OrbitCamera` поддерживает общий `CameraProjection` и `ortho_size` — половину
высоты ортографического кадра. В ортографии zoom меняет `ortho_size`, а не
расстояние до цели. `fit_bounds(bounds, aspect)` учитывает обе стороны кадра.
Канонический изометрический вид задаётся ортографией, азимутом `π/4` и углом
возвышения `asin(1/√3)` (≈35,2643897°); равные масштабы осей дают равную длину
их экранных проекций. NDC и преобразования на границе backend не меняются.

## 6. Пан / zoom в pixel space (tcplot, viewports)

Pan «cursor-follows-data»: drag мышью → точка под курсором остаётся
на месте. Math:

```
pixel_x = pa_x + (data_x - x_min) / span_x * pa_w        # growing x_data → growing pixel_x
pixel_y = pa_y + (y_max - data_y) / span_y * pa_h        # growing y_data → shrinking pixel_y
```

Соответственно:

```
dx_data = -dx_pixel / pa_w * span_x       # mouse right = data x increases from left edge
dy_data = +dy_pixel / pa_h * span_y       # mouse down  = data y increases (y goes down visually)
```

## 7. Что считать багом

- Проекция, кодирующая view-up в clip `+Y`, — баг.
- `glClipControl(GL_LOWER_LEFT)` или `GL_NEGATIVE_ONE_TO_ONE` где-то в
  коде — баг.
- `VkViewport.height < 0` — баг (GL-style Y-flip trick удалён).
- `(y + h) - framebuffer_h` в пользовательском коде (ручной Y-flip в API слое) — баг. Backend должен сам разобраться.
- Любой `if ctx.backend == "opengl"` / `if backend == "vulkan"` вне
  самого OpenGLRenderDevice / VulkanRenderDevice — баг. API
  одинаковый, backend сам разбирается.
- `flip_v=True` где-либо снаружи backend'а — баг.
- `uv.y = 1 - v` в пользовательских шейдерах как подхват OpenGL — баг.
  Это делает backend overlay внутри `OpenGLRenderDevice::create_shader`.
- OpenGL `begin_render_pass` без `glDisable(GL_SCISSOR_TEST)` —
  утечка scissor state между pass'ами.
- NDC cube corner с `z = -1` (см. `compute_frustum_corners`) — баг;
  near plane теперь `z = 0`, `z = 1` остаётся far.
