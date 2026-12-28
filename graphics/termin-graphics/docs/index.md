# termin-graphics

[Текстуры, буферы и команды](../../../docs/render/devices.md) доступны через
общий интерфейс `tgfx`. Они позволяют использовать Vulkan, OpenGL и другие
[графические API](../../../docs/render/artifacts.md) без участия мира Termin.

* [Кадр из одного пикселя на C++](../../../docs/render/one-pixel.md)
* [Холст, наложение фигур и альфа-канал](../../../docs/districts/graphics/getting-started.md)
* [Системы координат](../../../docs/coord_system.md)
* [Окно и показ изображения](../../../docs/render/windows.md)
* [Устройство библиотеки](architecture/index.md)
* [Отрисовка облаков точек](point-cloud-rendering.md)
* [Загрузка программ шейдеров](shader-artifact-runtime.md)
* [Аудит графики от 6 сентября 2026](../../../docs/analysis/2026-09-06-termin-graphics-production-audit.md)
* [Линии и подписи в сцене](../../../docs/render/annotations.md)

## Примеры

[Демонстрация Graphics SDK](../../../examples/graphics-showcase/README.md)
проверяет совместную работу GUI, визуальной сцены, узлового графа
и графиков. Её можно запустить без окна.

Два примера линий используют `termin-window` из Graphics или полного SDK
со включённой SDL. В [demo_lines_gpu.py](../examples/demo_lines_gpu.py)
`ScreenSpaceLineRenderer` задаёт толщину в экранных единицах.
В [demo_lines_billboard.py](../examples/demo_lines_billboard.py)
`WorldSpaceLineRenderer` задаёт её в единицах мира. Положительное
значение `TERMIN_GRAPHICS_EXAMPLE_SECONDS` ограничивает время показа
в секундах.

Для объёмной линии есть [WorldTubeLineRenderer](../include/tgfx2/world_tube_line_renderer.hpp).
Он строит трубку с заданной шириной и числом сторон. Геометрия
не зависит от положения глаза. Именно этот вариант использует
[компонент сцены](../../../docs/render/annotations.md#где-у-линии-появляется-толщина).

## Экранный текст

`Text2DRenderer` и `Canvas2DRenderer` принимают типографский размер через
`tgfx::FontSizeUnit::Em`. Для совпадения с надписью в оконном интерфейсе
умножьте размер в DIP на число пикселей буфера на DIP. Например, для текста
12 DIP при масштабе 150% передайте 18 em-пикселей. У вызовов без явных единиц
размер по-прежнему задаёт высоту строки. Измерять ширину для выравнивания
можно до первого кадра тем же шрифтом и в тех же единицах.

```cpp
const auto unit = tgfx::FontSizeUnit::Em;
const float size = 12.0f * framebuffer_pixels_per_dip;
const auto bounds = font.measure_screen_text(label, size, unit);
renderer.draw(label, {.x = left, .y = top, .size = size}, unit);
```

В командах `DrawList2D` размер хранится в единицах высоты строки. Если
приложение задаёт кегль в em, передайте `font.line_height_from_em(em)`
в `DrawList2DBuilder::text`, используя шрифт записываемой команды.

В режиме bitmap HarfBuzz размещает глифы, а FreeType растеризует их с
хинтингом. При выводе один к одному атлас выбирает маску с ближайшим
горизонтальным сдвигом в четверть пикселя. Маски создаются по требованию.
Для мелкого текста тон полупокрытых пикселей зависит от цвета надписи.
Параметр `coverage_gamma` при отрисовке задаёт показатель степени явно.

## Границы

[Исполнитель графа](../../termin-render-core/docs/index.md) работает
поверх устройства. Дерево виджетов, раскладка и события принадлежат
[интерфейсу](../../termin-gui-native/README.md).

## Application Graphics Host

`tgfx::GraphicsHost` владеет `IRenderDevice`, `PipelineCache`
и `RenderContext2`, отвечает за поиск шейдерных артефактов и регистрацию
устройства в общем интерфейсе C. Получить эти объекты можно по ссылке
из хоста. Конструктора с заимствованным устройством у него нет.

Оконная система, WPF, Android и OpenXR могут по-разному готовить
устройство. Владение переходит хосту. См. также
[описание оконного сеанса](../../termin-window/docs/index.md).

## Версии текстур и передача на GPU

[Правила владения](../../../docs/canonical-c-layer-resource-storage.md#texture-versions)
действуют в C, C++ и Python. Материал удерживает запись, кадр удерживает
выбранные данные. Для первого чтения с загрузкой используйте
`tc_texture_read_loaded(handle)`. После работы вызовите
`tc_texture_read_release`. В C++ указатель доступен через именованный
`TcTextureRead`. Храните его до последнего обращения к полям.

Для восьмибитных пикселей `tc_texture_pixel_data` содержит адрес,
длину в байтах, ширину, высоту и число каналов. В C++ это
`TexturePixelDataView`. Длина непрерывного массива должна равняться
произведению размеров и числа каналов от 1 до 4. Формат хранения
соответственно R8, RG8, RGB8 или RGBA8. Для произвольного поддерживаемого
формата `tc_texture_set_formatted_data` проверяет длину по
`tc_texture_byte_size`. Пиксели и размеры всегда заменяются вместе.
Для импорта с настройками используйте `tc_texture_publish` с ожидаемой
ревизией. В `tc_texture_desc` инициализируйте sampler через
`tc_sampler_desc_default()`.

При подготовке изображения RGB8 расширяется до RGBA8, RGB16F до RGBA16F.
Кодировка sRGB допустима для RGB8 и RGBA8. Уровни mip строятся до
публикации. RGB в sRGB декодируется перед фильтрацией и кодируется снова
после неё. Альфа и линейные каналы усредняются напрямую.
`tc_texture_set_mipmap` меняет версию изображения, когда меняется цепочка
уровней. Фильтры и адресация принадлежат sampler. Их замена через
`tc_texture_set_sampler` меняет ревизию текстуры и сохраняет изображение.
Для изменения части настроек на основе прочитанного описания используйте
`tc_texture_set_sampler_if_current` с его ревизией.

`tc_texture_get_upload(read)` возвращает заимствованную таблицу уровней
на время чтения CPU-изображения. Уровень ноль использует исходные байты,
кроме случаев расширения RGB. В `tc_texture_info.memory_bytes` учитываются
исходные байты, расширенный уровень и уменьшенные копии. У целей GPU
такой таблицы нет. Последнее освобождение версии изображения освобождает
и её уровни, даже если на устройство они так и не попали.

`IRenderDevice::ensure_tc_texture` принимает уже удерживаемую версию.
`TcTextureCache` разделяет изображения по индексу, поколению и версии
в пределах устройства. Эта операция не вызывает загрузчик ассетов.
`IRenderDevice::ensure_sampler` кеширует полное описание выборки.
Устройству принадлежат оба графических дескриптора. У D3D11 и WebGPU
степень анизотропии должна быть целой, в WebGPU анизотропия требует
линейных фильтров. Последнее освобождение изображения только ставит
ключ в очередь. Устройство обрабатывает очередь при отправке команд.

Для целей рисования с `TC_TEXTURE_STORAGE_GPU_FIRST` используйте
`tc_texture_create_transient` и `tc_texture_configure_targets`.
Изменяемые пиксели находятся в графической памяти. Для их получения
требуется явное чтение с устройства. `tc_texture_sync_to_cpu`
в этом случае возвращает ошибку, а для CPU-first проверяет наличие
данных. Подробности подготовки массивов и Python API приведены
в [описании импорта текстур](../../../docs/assets/textures.md).

### Порционная загрузка текстур

Код устройства может заполнить тот же `TcTextureCache` по частям. Интерфейс
из `<tgfx2/tc_texture_transfer.hpp>` рассчитан на несжатые двумерные цветовые
изображения с готовыми уровнями в памяти CPU. Все операции выполняются
последовательно с остальными операциями устройства.

1. Вызовите `cache.begin_upload(device, read.get())`. Полученный
   `TcTextureTransfer` удерживает версию. Если изображение есть в кеше,
   статус сразу `Complete`. Иначе устройство создаёт отдельное изображение,
   которое пока видит только код загрузки.
2. Пока статус `Recording`, вызывайте `batch.append(transfer)`. Каждый
   `Recorded` добавляет полосу целых строк одного уровня. Конструктор
   `TcTextureUploadBatch` принимает устройство, ёмкость, выравнивание и
   лимит полосы в байтах (по умолчанию 2 МиБ). В `size_bytes()` входят
   отступы. При `Full` перенесите следующую полосу в новый пакет. Если
   строка не помещается даже в пустой пакет или превышает лимит полосы,
   загрузка завершается с ошибкой.
3. Прочитайте `batch.copy(i)` для каждой из `batch.count()` полос. Поле
   `bytes` ссылается на исходные данные, а `offset` задаёт позицию
   во временном буфере пакета. Выделение буфера, запись и отправка команд
   остаются за устройством. Сохраните пакет и буфер до завершения команд.
   Только после подтверждения устройства вызовите `batch.finish(true)`.
   В Vulkan ожидание `wait_idle()` само по себе не отправляет записанные команды.
4. Когда все полосы выданы, статус остаётся `Waiting` до подтверждения всех
   пакетов. При `Complete` вызовите `cache.publish(retirements, transfer)`.
   Если обычный `ensure` уже опубликовал эту версию, вернётся его дескриптор.
   Освободите объект передачи, чтобы отпустить чтение.

Для отмены сбросьте `transfer = {}`. Отправленные пакеты продолжают
удерживать данные и изображение до завершения. При ошибке пакета вызовите
`finish(false)`, когда устройство больше не обращается к его данным.
Уничтожение неотправленного пакета с полосами имеет тот же эффект. Все
затронутые передачи переходят в `Failed`, публиковать их нельзя.

### Очередь загрузки Vulkan

Код подготовки ресурсов получает `ITcUploadQueue*` из
`<tgfx2/tc_upload_queue.hpp>` через `IRenderDevice::upload_queue()`.
Текстуры и меши делят одну очередь. Указатель принадлежит устройству.
При отсутствии поддержки метод возвращает `nullptr`. Вызовы выполняются
владельцем устройства на том же потоке, что и обычная отправка кадра.

* Для каждой выбранной версии вызовите `queue->begin(read.get())` один раз.
  Проверяйте статус до отправки. Готовую версию можно сразу опубликовать
  через `queue->publish(transfer)` и отпустить чтение.
* В начале очередного шага вызовите `queue->poll()`. Этот метод проверяет
  готовность буферов и fence занятых пакетов без ожидания. Опубликуйте
  завершённые версии. При отмене сбросьте передачи и продолжайте опрос,
  пока в `queue->stats()` выполняется `allocating || in_flight`. Для этого
  не требуется рисовать кадр.
* Передайте активные операции в `queue->submit(textures, meshes, max_copies, deadline)`.
  Для отсутствующей группы передайте `{}`. Срок задаётся по
  `std::chrono::steady_clock`. Проверка между копированиями ограничивает
  время на CPU лишь приблизительно. Один вызов отправляет максимум один
  пакет из 32 полос текстур и диапазонов буферов суммарно. При двух
  отправках за шаг используйте общий срок и вычтите прирост `stats().copies`
  из оставшегося лимита. Создание ресурсов учитывает вызывающий код.
* `Submitted` означает, что пакет отправлен. При `Busy` оба буфера заняты,
  при `Idle` ничего не отправлено. В обоих случаях продолжайте на следующем
  шаге. При `Failed` прервите подготовку. Ошибки Vulkan при отправке и работе
  с fence переводят устройство в терминальное состояние и вызывают исключение.

У Vulkan каждый из двух буферов выделяется при первом использовании
и остаётся у устройства для следующих загрузок. В `stats()` поле
`staging_capacity` показывает их суммарную ёмкость (до 32 МиБ),
`staging_allocation_bytes` — размер выделений по данным VMA. Это размеры
отдельных выделений внутри блоков аллокатора. Счётчики `texture_allocation_bytes`
и `mesh_allocation_bytes` суммируют выделения под назначения за время жизни
устройства, включая отменённые передачи. `texture_bytes` и `mesh_bytes`
учитывают только полезные данные успешно отправленных пакетов.

В начале пакета располагаются полосы текстур. Если остаётся место,
очередь заполняет его диапазонами вершин и индексов до 2 МиБ каждый.
`TcMeshUploadBatch::append` получает размер занятого начала буфера.
Смещения staging отсчитываются от начала всего пакета, смещения назначения
начинаются заново при переходе от вершин к индексам. В Vulkan каждый
записанный диапазон становится доступен для соответствующего чтения
вершин или индексов после барьера в том же командном буфере.

На встроенных GPU в Linux, кроме Android, очередь создаёт пару VBO и IBO
в фоне, если хотя бы один буфер занимает от 16 МиБ. При промахе кеша
`begin` резервирует оба дескриптора. Первый `submit` с доступным бюджетом
запускает выделение памяти. Пока оно идёт, `submit` может передать текстуры
или вернуть `Idle`. Поле `allocating` учитывает эту работу отдельно от
`in_flight`, который считает только отправленные пакеты. После отмены
очередь освобождает результат при очередном опросе по завершении работы.

Операция `TcMeshTransfer` удерживает чтение исходного меша и оба дескриптора.
Только после завершения всех её пакетов `publish` может вернуть пару VBO
и IBO из кеша. При отмене уже отправленные буферы освобождаются сразу
после последнего подтверждения. Для опубликованной пары действует обычное
отложенное освобождение с учётом уже записанных кадров.

## tgfx2 Backend Contract

Внешний tgfx2 API не должен требовать от вызывающего кода знания OpenGL/Vulkan
деталей. Например, CPU row 0 и shader `v=0` считаются верхом изображения для
всех backend-ов; если нативный backend живет в другой системе координат, он
переворачивает upload/sampling/readback внутри себя.

Для кода, которому всё-таки нужно узнать контракт устройства, используйте
`IRenderDevice::capabilities()` или Python `Tgfx2Context.texture_origin_top_left`,
а не ветвление по строке `Tgfx2Context.backend`. Строковый backend оставлен как
диагностика, не как точка принятия rendering-решений.

### Vulkan transfer synchronization

Buffer uploads and command-list buffer copies record range-scoped dependencies
before transfer accesses and after transfer writes. Destination usages select
vertex/index/uniform/storage consumers. This covers both visibility of the new
bytes and overwriting buffers read by earlier GPU commands, without queue idle.

The caller can reuse the source bytes once `upload_buffer` returns. The graphics
queue owns the destination write, including for uniform and `cpu_visible`
buffers. A persistent mapping or coherent memory alone gives the CPU no right
to overwrite bytes still in use by an earlier submission. Vulkan records a
`vkCmdUpdateBuffer` for host-visible updates of at most 64 KiB with four-byte
aligned offset and size. Other uploads use a staging copy. Both paths use the
same transfer barriers. Submit the upload before reading the destination back.

Direct host writes in `ring_ubo_write` and `transient_vertex_write` use fresh
slices of the current frame slot. The slot fence protects reuse, including
after wraparound. Use `bind_uniform_data` for different values needed by
several draws within one submission. A reusable buffer such as the lighting
or skybox UBO can receive its next value after the previous submission.

Image transitions include transfer reads and all supported shader stages.
Copy/blit prepares sampled images for shader reads; non-sampled images preserve
their previous layout, or receive a usage-compatible layout after their first
write. Transfer-only images do not have image views.

The current Vulkan device-level `execute_immediate` path records a **prelude to
the next submission**, before that submission's draw command buffer. It does not
insert an operation between already recorded draws. Use command-list copy
operations between render passes for ordered copies. Device blits/readback
requests consuming a rendered image must follow its producer submission.
General ordering, abandoned/reordered command lists and global image-layout
tracking remain an investigation under #2230.

Vulkan readback (#2202) records GPU-write → HOST_READ dependencies, checks GPU
completion, then maps and invalidates the VMA allocation before copying bytes.
VMA handles non-coherent atom alignment and coherent-memory no-ops. A failed
completion/map/invalidate does not modify the output or publish an async result.
Synchronous producers must be submitted before reading; readback does not execute
unsubmitted draw/prelude commands. Async requests themselves enter the next
submission's prelude and become pollable after its frame fence completes or a
successful `wait_idle()`. An idle device does not complete unsubmitted requests.

Pixel RGBA8 readback accepts RGBA8_UNorm/RGBA8_sRGB; depth readback accepts D32F.
Images must have CopySrc usage, one sample and initialized contents. Use full
texture float readback for other supported color formats. Device-local buffer
readback needs CopySrc; host-visible buffers are read directly after completion.

Native regressions: `tgfx2_vulkan_buffer_sync_test` and
`tgfx2_vulkan_image_sync_test`, run through root `task test:cpp` with mandatory
Vulkan synchronization validation. On Vulkan 1.2 devices with timeline semaphores
the buffer test holds frame A until the CPU has uploaded B. It checks both
frames' pixels from a reused vertex buffer, a reused UBO and a uniform ring
control. Validation alone cannot detect an early host overwrite.
`tgfx2_vulkan_readback_test` covers buffer/color/depth sync and async results;
`tgfx2_vulkan_readback_memory_test` uses an instrumented non-coherent allocator
to verify cache refresh and failure paths independently of the GPU memory type.

## Canonical 2D Draw Lists

`tgfx::DrawList2DBuilder` записывает backend-neutral команды и атомарно
превращает их в immutable `tgfx::DrawList2D`. Замороженный list владеет своими
строками, paths, polylines и custom triangle batches; builder после `freeze()`
можно сразу переиспользовать. Командный state включает exact `Affine2f`,
opacity и geometric `Path2f` clips, а primitives используют общие geometry и
paint values.

Geometric clip не является scissor rectangle. `Canvas2DRenderer::execute`
трансформирует и геометрически клипует triangles на CPU, включая nested,
rotated/sheared clips и `NonZero`/`EvenOdd` path fills. Device scissor может
быть только эквивалентной оптимизацией, но не заменой произвольного clip path.

Для стека прямоугольников, чьи рёбра после transform точно параллельны осям,
`execute()` использует накопленное пересечение и одну обрезку треугольника
по четырём полуплоскостям. Промежуточные вершины помещаются в стековые буферы;
UV интерполируются, дробные границы не округляются до scissor pixels.
Распознавание требует одного замкнутого контура `MoveTo, LineTo×3, Close`
с четырьмя различными углами и прямоугольным порядком рёбер. При наличии
произвольного clip применяется общий геометрический алгоритм. Scope
`Canvas CPU Clipping` показывает стоимость обоих путей; UI scopes разделяют
layout, paint commands, lowering и Canvas execution. В редакторе для их
просмотра нужно включить Include UI (`engine.profile_ui`).

Пиксельный тест `tgfx2_draw_list2d_pixel_smoke` проверяет вложенные и дробные
прямоугольники, UV, пустое пересечение, pop и смешанные клипы с отверстиями.
Известное ограничение общей tessellation самопересекающихся paths отслеживается
в карточке #2316; прямоугольная оптимизация его не исправляет.

Persistent resource identity в draw list не хранится. Image command получает
уже разрешённый device-local `TextureHandle`; text command получает
resolver-local `FontHandle`, который `DrawResourceResolver2D` превращает в
borrowed `FontAtlas` только во время `execute()`. Эти handles должны оставаться
валидными до завершения исполнения, но list не владеет ресурсами и не хранит
сырых указателей на них.
