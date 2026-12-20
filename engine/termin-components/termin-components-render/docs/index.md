# Компоненты изображения

Пакет `termin-components-render` связывает данные сущности с камерой,
источниками света и командами рисования. Его интерфейс в Python —
[`termin.render_components`](../python/termin/render_components/__init__.py).
Соседние библиотеки отвечают за [сборку кадра](../../../termin-render/docs/index.md)
и [работу с графическим устройством](../../../../graphics/termin-graphics/docs/index.md).

| Объект | Где описан |
| --- | --- |
| `CameraComponent`, `Camera`, `CameraProjection` | [Камера узла и параметры проекции](https://mirmik.github.io/termin/render/camera/) |
| `LightComponent` | [Свет](https://mirmik.github.io/termin/render/lighting/) и [тени](https://mirmik.github.io/termin/render/shadows/) |
| `LightProbeVolume` | [Локальная плотность проб и переход между сетками](https://mirmik.github.io/termin/render/bake-lighting/#local-probes) |
| `MeshRenderer` | [Геометрия узла](https://mirmik.github.io/termin/assets/meshes/) и [выбор материала](https://mirmik.github.io/termin/render/materials/) |
| `LineRenderer`, `WorldTextComponent` | [Линии и надписи в мире](https://mirmik.github.io/termin/render/annotations/) |
| `SpriteRenderer2D`, `TileMapRenderer2D` | [Области атласа и порядок рисования](https://mirmik.github.io/termin/render/world2d/), [карта и заливка](https://mirmik.github.io/termin/render/tiles/) |
| `SpriteAnimator2D` | [Время и события кадров](https://mirmik.github.io/termin/animation/sprites/) |

## Геометрия и время жизни

`MeshComponent` хранит ссылку на меш и локальные смещения.
`MeshRenderer` на том же узле задаёт материалы, их переопределения и
участие в построении теней. Поэтому в Python у `MeshRenderer` нет
параметра конструктора `mesh` или метода `set_mesh`.

Для разреза здания оставьте `entity.visible = True` и поменяйте
`renderer.visible_in_camera` на `False`. Крыша исчезнет из изображения,
глубины, нормалей и выбора по ID. При `cast_shadow = True` и наличии
фазы `shadow` у материала крыша продолжит отбрасывать тень.
Общее скрытие сущности через `entity.visible = False` исключает её
также из прохода теней.

Флаг `MeshRenderer.bake_static` включает геометрию в расчёт затенения
неба и запечённого рассеянного света. Он независим от `visible_in_camera`,
`cast_shadow` и `static_batching`. В старых сценах действуют значения
по умолчанию `visible_in_camera = True` и `bake_static = False`.

Для [карты освещения](../../../termin-render/docs/index.md#карты-освещения)
каждый экземпляр получает временный меш с атрибутом `lightmap_uv` в фазе
`opaque`. Исходные UV, материалы, меш для теней и коллайдер остаются
прежними. Пока привязка действует, фазы этого экземпляра исключены из
объединения статической геометрии. `SkinnedMeshRenderer` эту привязку
не использует.

При сборке команд `collect_render_items` лениво готовит матрицу модели.
Перед первой выдачей вызывается `prepare_mesh_render_items`, затем для
каждой пары части меша и фазы материала — `populate_mesh_render_item`.
У `SkinnedMeshRenderer` на первой стадии вычисляются
[матрицы костей](https://mirmik.github.io/termin/animation/skeleton/), на второй к записи прикладывается
ссылка на этот массив. Новый сбор заново учитывает позу.
Перечисление материалов и сбор без выдачи команд не требуют расчёта
скиннинга. Для прямого сбора предварительный `prepare_render` не нужен.
Массив остаётся собственностью компонента до окончания синхронного
исполнения, хранить его адрес в снимке для следующего кадра нельзя.

Аналогичное ограничение есть у [линии](../src/line_renderer.cpp)
и [текста](../src/world_text_component.cpp). В записях кадра лежат
заимствованные адреса точек и строк. За время между сбором и
исполнением команды их хранилище не должно поменяться.

## Линия и надпись

Видимая геометрия `LineRenderer` — объёмная трубка. За её проекцию
отвечает `VertexOutputAdapter` прохода. Это позволяет использовать
одно и то же построение в обычном и стереоскопическом виде. Участие
в теневом проходе задаёт `cast_shadow`. Названия прежних режимов
`WorldBillboard`, `ScreenSpace`, `WorldMesh`, `RawLines` и поле
`raw_lines` в интерфейс компонента больше не входят.
[Решение о геометрии линии](../../../../docs/architecture-council/2026-08-07-line-renderer-contract.md)
объясняет выбор представления.

`WorldTextComponent` использует `Text3DRenderer` и собственную фазу
материала. `orientation` в Python принимает `WorldTextOrientation`,
а строка `"fixed"` или `"billboard"` присваивается через `orientation_name`.
Для пакетов приложения в каталоге встроенных шейдеров есть
`termin-engine-text3d`.

## Указатель в пространстве

[`XrRayInteractorComponent`](../src/xr_interaction_components.cpp)
берёт положение у узла с `XrTrackedPoseComponent`. Луч идёт по местной
оси +Y. Среди компонентов с возможностью `world_pointer_surface`
выбирается ближайшее попадание. Нажатие и отпускание переходят в
`DOWN` и `UP`, потеря отслеживания или невозможность продолжить
проекцию отменяет захват через `CANCEL`. Линия на том же узле
показывает длину луча до цели.

Поверхность публикует [операции проекции и приёма события](../../../termin-input/include/termin/input/tc_world_pointer_surface.h).
За этим интерфейсом может стоять, например,
[панель с виджетами](../../termin-components-ui/docs/index.md).
Поиск попадания обходится без доступа к дереву виджетов и без
физического коллайдера.

## Рисунки и клипы

`SpriteAnimator2D` и `SpriteRenderer2D` принадлежат одному узлу.
Клип `.spriteclip` содержит UUID спрайтов, длительности и необязательные
строковые метки входа. На время показа меняется `effective_sprite_uuid`,
а сохраняется исходная ссылка `sprite_uuid`. В
[Sprite Flipbook](../../../../test-projects/sprite-flipbook/README.md)
видно, как один рисунок используется в двух разных кадрах.

[Проверки публичного API](../tests/python/test_render_components_api.py) ·
[Работа с картой и спрайтами](../tests/test_sprite_renderer_2d.cpp) ·
[Обработка событий](../tests/test_sprite_animator_2d.cpp)
