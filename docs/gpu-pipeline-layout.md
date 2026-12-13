# Как данные попадают в шейдер {#gpu-pipeline-layout}

Три вершинные программы запрашивают данные камеры под именем
`per_frame`. Во всех трёх собранных для Vulkan программах у этого
ресурса `set = 0` и `binding = 2`. У одной на смещении 128 начинается
матрица, у другой лежит ближняя граница видимости, у третьей буфер
**уже кончился**.

Имя помогает найти того, кто отвечает за данные. Например, блок
`per_frame` наполняет проход, которому известна камера. Номер
привязки говорит, куда передать буфер для данной программы.
Чтобы узнать, какие байты прочтёт шейдер, нужны ещё размер блока,
типы, смещения и порядок элементов. Все три случая можно сравнить
в [просмотрщике раскладок](render/layout.md), переключая программы
«Цвет», «Глубина» и «Выбор объекта».

## Что можно узнать из описания стадии {#1-ubo-structures-std140}

Рядом с [результатом компиляции](render/artifacts.md) лежит
`*.layout.json`. Каждая запись `resources` относится к конкретной
стадии. Если фрагментная программа не читает матрицу модели, её
описание может вообще не упоминать матрицу.

| Что ищем | Где смотреть |
| --- | --- |
| Имя, род ресурса, область данных | `name`, `kind`, `scope`. Например, `lighting`, `constant_buffer`, `pass` |
| Какие стадии используют ресурс | `stage_mask`. У вершинной стадии маска 1, у фрагментной 2. При сборке программы становятся известны все потребители |
| Привязка для устройства | `set` и `binding`, у D3D11 также `d3d11`, у WebGPU — `webgpu`. У текстуры и сэмплера могут быть отдельные места |
| Длина блока констант | `size` в байтах. У текстуры ноль здесь ничего не говорит о размере изображения |
| Участки внутри блока | `fields`, если есть. У элемента есть `name`, `offset` и `size`. Для массива может быть известен весь интервал при пустом `type` |

У стандартных ресурсов [реестр](https://github.com/mirmik/termin/blob/master/graphics/termin-graphics/src/resources/tc_shader_abi.c)
хранит имя, вид и область. `tc_shader_abi_find_resource_binding`
проверяет все три. Для части имён реестр знает старые написания.
Здесь ещё нет ни размеров отдельных полей, ни общей для всех шейдеров
таблицы привязок. В частности, [Vulkan](https://github.com/mirmik/termin/blob/master/graphics/termin-graphics/src/tgfx2/vulkan/vulkan_pipeline_resource_sets.cpp#L115)
собирает для конкретного конвейера один набор дескрипторов или
обходится без него при отсутствии привязок.

Ниже приведены смещения от начала каждого блока. Данные в буферах
`std140` выровнены. Это особенно заметно у массивов скаляров, где
одно четырёхбайтовое число может занимать позицию с шагом в 16 байт.

### Данные кадра {#perframe}

#### Полный вид камеры, 352 байта {#engineperframestd140-352-b}

В [`EnginePerFrameStd140`](https://github.com/mirmik/termin/blob/master/graphics/termin-render-core/include/termin/render/frame_uniforms.hpp)
матрицы лежат по столбцам. Движок [строит произведение](https://github.com/mirmik/termin/blob/master/graphics/termin-render-core/src/frame_uniforms.cpp#L16)
`projection * view` один раз при заполнении структуры.

| Смещение | Поле | Что лежит в памяти |
| ---: | --- | --- |
| 0 | `u_view` | Матрица из мира в координаты камеры |
| 64 | `u_projection` | Проекция |
| 128 | `u_view_projection` | Произведение двух матриц |
| 192, 256 | `u_inv_view`, `u_inv_proj` | Обратные матрицы вида и проекции, по 64 байта |
| 320 | `u_camera_position` | Мировые координаты глаза и единица |
| 336 | `u_resolution` | Ширина и высота, два `float` |
| 344, 348 | `u_near`, `u_far` | Расстояния до плоскостей отсечения, по одному `float` |

В режиме двух видов [цветовой проход](https://github.com/mirmik/termin/blob/master/engine/termin-render-passes/src/color_pass.cpp#L647)
готовит `StereoPerFrameStd140`, два таких блока подряд.
Начала видов — 0 и 352, общий размер — 704 байта.

#### Собственная камера прохода {#standalone-geometrydebug-passes}

##### Выбор, тень и нормаль, 128 байт {#shadowpass--idpass--normalpass-perframestd140-128-b}

У встроенных программ [выбора](https://github.com/mirmik/termin/blob/master/engine/termin-render-passes/src/id_pass.cpp#L36),
[карты теней](https://github.com/mirmik/termin/blob/master/engine/termin-render-passes/src/shadow_pass.cpp#L50)
и [нормалей](https://github.com/mirmik/termin/blob/master/engine/termin-components/termin-components-render/src/normal_pass.cpp#L33)
есть короткий вариант из двух матриц. Сначала идёт вид, с байта 64
проекция. В случае тени это вид от источника. У прохода может быть
также вариант с программой материала и полным блоком камеры.

##### Глубина, 144 байта {#depthpass-depthperframestd140-144-b}

[`DepthPerFrameStd140`](https://github.com/mirmik/termin/blob/master/engine/termin-components/termin-components-render/src/depth_pass.cpp#L49)
продолжает те же две матрицы числами `u_near` на 128 и `u_far` на 132.
Следом, на 136, стоит ещё один `float`, `u_depth_encoding`. Линейному,
перспективному и логарифмическому способам записи глубины отвечают
0, 2 и 4. Для обращённого варианта к числу прибавляется единица.
Последние четыре байта доводят размер до кратного шестнадцати.

### Освещение, 688 байт {#lightingblock-688-b}

В блоке `lighting` есть место для восьми источников. Один
[`LightDataStd140`](https://github.com/mirmik/termin/blob/master/engine/termin-render-passes/include/termin/lighting/lighting_ubo.hpp#L28)
занимает 80 байт. У источника с индексом `i` нужно прибавить `80 * i`
к каждому смещению из таблицы.

| Смещение | Первые три числа | Четвёртое число |
| ---: | --- | --- |
| 0 | Цвет | Интенсивность |
| 16 | Направление | Дальность |
| 32 | Положение | Тип источника |
| 48 | Коэффициенты затухания | Внутренний угол |
| 64 | Внешний угол, число каскадов, признак смешивания | Ширина перехода между каскадами |

После восьмой записи, на 640, следуют цвет и интенсивность фонового
освещения. На 656 — положение камеры и число действующих источников.
Последние четыре числа, с 672, задают способ расчёта теней, мягкость,
смещение по глубине и признак освещения от окружения. При чтении
[`termin_lighting.slang`](https://github.com/mirmik/termin/blob/master/graphics/termin-graphics/resources/builtin_shaders/termin_lighting.slang)
сравнивает последнюю компоненту с `0.5`. Тип источника и число
источников тоже записаны как `float`, хотя используются как целые.

### Карты теней, 2336 байт {#shadowblock-2064-b}

В `shadow_block` номера относятся к [картам и каскадам](render/shadows.md).
Один источник может занять несколько позиций. Количество использованных
позиций хранится отдельно от ёмкости массива.

| Смещение | Поле Slang | Устройство |
| ---: | --- | --- |
| 0 | `u_shadow_map_count` | Одно целое и 12 байт до начала массива |
| 16 | `u_light_space_matrix` | 16 матриц, у каждой четыре явно записанные строки по четыре `float` |
| 1040 | `u_shadow_light_index` | Индексы источников, 16 целых с шагом 16 |
| 1296 | `u_shadow_cascade_index` | Индексы каскадов, тот же шаг |
| 1552 | `u_shadow_split_near` | Ближние границы каскадов, 16 значений `float` с шагом 16 |
| 1808 | `u_shadow_split_far` | Дальние границы, тот же шаг |
| 2064 | `u_camera_view_depth` | Строка с индексом 1 матрицы вида наблюдателя |
| 2080 | `u_shadow_texel_size` | 16 векторов по четыре числа. В `xy` обратные ширина и высота соответствующей карты |

При [упаковке](https://github.com/mirmik/termin/blob/master/engine/termin-render-passes/src/shadow_bindings.hpp)
движок берёт минимум из длины переданного списка, предела прохода
и 16. Для матриц он читает `matrix(col, row)` и пишет
`light_space_matrix[i][row][col]`. Благодаря этому
[программа](https://github.com/mirmik/termin/blob/master/graphics/termin-graphics/resources/builtin_shaders/termin_shadow_data.slang)
получает подряд четыре вектора на карту, без дополнительных соглашений
о порядке матриц внутри массива.

Строка вида на 2064 — одна на все карты. Она позволяет выбрать каскад
по глубине вдоль оси `+Y` камеры зрителя. Как выглядят эти числа
для двух карт разного разрешения, видно [в самих байтах](render/layout.md).

### Свойства материала {#materialparams-variable-size}

Длину `MaterialParams` определяет состав конкретной
[фазы программы](render/shaders.md). Когда [парсер](https://github.com/mirmik/termin/blob/master/graphics/termin-materials/src/shader_parser.cpp)
уже разложил свойства, длина записана в `tc_shader::material_ubo_block_size`,
поля — в `material_ubo_entries`. При отсутствии этой разметки
[`pack_material_phase_uniforms`](https://github.com/mirmik/termin/blob/master/graphics/termin-render-core/src/material_ubo_apply.cpp#L377)
может взять размер и поля из описания ресурса `material`.
Для такой упаковки каждому полю нужен известный тип.

Память под значения сначала обнуляется. Поля заполняются по именам
из `phase->uniforms` с учётом их типов. Например, у `SrgbColor`
перед записью меняется цветовое пространство. Ошибка разметки или
преобразования может оставить вызывающий код без блока данных.

### Кости, 8208 байт {#boneblock--bone_block-8208-b}

У ресурса `bone_block` область `draw`. Первые 8192 байта занимают
128 матриц по столбцам. На 8192 записано 32-разрядное целое
`u_bone_count`, в конце остаются 12 байт. В отличие от матриц теней
[матрицы деформации](animation/skeleton.md) можно копировать
одним участком памяти.

Перед рисованием [проверяются индексы с положительными весами](https://github.com/mirmik/termin/blob/master/graphics/termin-render-core/src/render_item_mesh.cpp#L93).
Индекс вне доступной части массива может привести к пропуску всей
секции меша. Статический вариант [преобразования вершин](https://github.com/mirmik/termin/blob/master/graphics/termin-graphics/resources/builtin_shaders/termin_vertex_transform.slang)
обходится без этого ресурса.

## Как прочитать одну вершину {#2-vertex-input-locations}

В вершинном буфере свои единицы счёта. У атрибута есть номер входа
`location` и смещение в байтах. `stride` задаёт расстояние от начала
одной вершины до начала следующей. В готовой раскладке
[`tgfx_vertex_layout_skinned()`](https://github.com/mirmik/termin/blob/master/graphics/termin-mesh/src/tgfx_types.c)
шаг равен 80 байтам.

| Вход | Смещение | Имя | Состав |
| ---: | ---: | --- | --- |
| 0 | 0 | `position` | Три координаты |
| 1 | 12 | `normal` | Три компоненты нормали |
| 2 | 24 | `uv` | Две текстурные координаты |
| 3 | 32 | `tangent` | Три компоненты касательной и знак ориентации базиса |
| 4 | 48 | `joints` | Четыре индекса костей, записанные как `float` |
| 5 | 64 | `weights` | Четыре веса |

У `tgfx_vertex_layout_pos_normal_uv_color()` на входе 5 ожидается
цвет. Его смещение 32, а вся вершина занимает 48 байт. Программа,
которой нужны только позиция и UV, может получить [два входа](render/shaders.md)
из более длинной записи. Следует сверять семантику и тип каждого
входа с конкретной программой. Отсутствие нужного атрибута может
остановить рисование ещё при [планировании](render/items.md).

У меша с костями [импортёр GLB](https://github.com/mirmik/termin/blob/master/editor/termin-glb-adapters/python/termin/glb_adapters/instantiator.py#L161)
всегда оставляет место для касательной. Если в файле её нет, но есть UV,
импортёр вычисляет касательные по треугольникам. Без обоих атрибутов
эти четыре числа остаются нулями.

## Что меняется при каждом вызове {#3-draw-constants-and-push-constants}

[Метка фазы](render-phase-semantics.md) `id` отвечает за выбор
объекта. Для отдельного меша матрица модели и цвет выбора меняются
вместе, но читаются на разных стадиях. В [программе выбора](https://github.com/mirmik/termin/blob/master/graphics/termin-graphics/resources/builtin_shaders/termin-engine-id.slang)
есть два отдельных блока `draw`.

| Программа | Ресурс | Содержимое | Байт |
| --- | --- | --- | ---: |
| Цвет поверхности | `draw_data` | Матрица модели | 64 |
| Карта теней | `shadow_draw` | Матрица модели | 64 |
| Глубина | `depth_draw` | Матрица модели | 64 |
| Нормаль | `normal_draw` | Матрица модели | 64 |
| Выбор, вершина | `id_model` | Матрица модели | 64 |
| Выбор, фрагмент | `id_pick` | Четыре компоненты `pick_color` | 16 |

Если в одной команде [объединены несколько мешей](render/visibility.md),
один цвет выбора на весь вызов потерял бы различие между объектами.
Тогда [вершинная программа](https://github.com/mirmik/termin/blob/master/graphics/termin-graphics/resources/builtin_shaders/termin-engine-id-batched.slang)
принимает от геометрии ещё и целое `a_pick_id`. Значение доживает
до фрагмента, где превращается в цвет.

### Push constants, до 128 байт {#pass-local-push-constants-128-b-max}

Имя `u_push` легко вводит в заблуждение. У
[`termin-engine-static-mesh`](render/stages.md?find=termin-engine-static-mesh)
это обычный буфер констант области `draw` размером 224 байта.
Ограничение в 128 байт относится к отдельной операции
[`RenderContext2::set_push_constants`](https://github.com/mirmik/termin/blob/master/graphics/termin-graphics/src/tgfx2/render_context.cpp#L1204).
Контекст откладывает отправку до подготовки конвейера. При превышении
предела он пишет ошибку в журнал и снимает ожидающую отправку.

| Устройство | Реализация операции |
| --- | --- |
| [Vulkan](https://github.com/mirmik/termin/blob/master/graphics/termin-graphics/src/tgfx2/vulkan/vulkan_command_list.cpp#L482) | Один диапазон с нулевого смещения для всех графических стадий, вызов `vkCmdPushConstants` |
| [OpenGL](https://github.com/mirmik/termin/blob/master/graphics/termin-graphics/src/tgfx2/opengl/opengl_command_list.cpp#L296) | Участок кольцевого буфера констант с привязкой 14 |
| [D3D11](https://github.com/mirmik/termin/blob/master/graphics/termin-graphics/src/tgfx2/d3d11/d3d11_command_list.cpp#L328) | Отдельный буфер констант в регистре `b13` |
| [WebGPU](https://github.com/mirmik/termin/blob/master/graphics/termin-graphics/src/tgfx2/webgpu/webgpu_command_list.cpp) | Операция не поддерживается, список команд сообщает об ошибке |

## Новый блок или текстура {#4-rules-for-adding-a-new-ubo--sampler}

У нового ресурса есть производитель и потребитель. В коде прохода
нужно определить, кто и в какой момент предоставляет данные. В Slang
этому отвечает имя переменной, её тип и область, например
`[[TerminScope("pass")]]`. Место на устройстве назначает
[компилятор](render/artifacts.md). Для программы без его метаданных
владелец должен сам предоставить сведения, необходимые для привязки
по имени.

Для общей структуры полезно зафиксировать с обеих сторон и размер,
и смещения. Два соседних числа могут поменяться местами, и
`static_assert(sizeof(...))` этого не заметит. Пары `offsetof` и
`fields[].offset` такую перестановку обнаружат. Для массивов важен
ещё и шаг. Два **разных** элемента в пробных данных позволяют увидеть
ошибку, которая останется незаметной при чтении элемента с индексом 0.
