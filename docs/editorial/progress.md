# Журнал работы над документацией

[Предметная карта](map.md) · [Редакционные правила](../writing-guide.md) · [Сборка и публикация](../documentation-system.md)

## Точка продолжения

Завершены 03, 06, 07, 09, 05, интерфейсы 20, 02, 11 и 10.
В теме 12 написаны статьи о вводе, документах и графических инструментах.
Далее **12 · Звук**, затем 13. Инфраструктуру 20 совместить с 19 и
итоговой сверкой портала.

## Формулировка для запуска

> Подготовь русскоязычную документацию по устройству и интерфейсам Termin.
> Ориентируйся на предметную карту `docs/editorial/map.md` и принципы
> `docs/writing-guide.md`. Начни с точки продолжения в
> `docs/editorial/progress.md`. За образец стиля возьми
> `engine/termin-scene/docs/transforms.md`. Основу составляют самостоятельные статьи
> о подсистемах, их связях, данных, поведении и ограничениях. Рядом с ними
> нужны справочные сведения о публичном API. Примеры поясняют конкретные
> свойства. Пошаговые материалы храни отдельно.
>
> Сверяй утверждения с реализацией и тестами, проверяй примеры, сохраняй
> работающие ссылки. После каждой завершённой статьи обновляй журнал.
> Если проверка недоступна, запиши, что именно осталось проверить,
> и продолжай независимую работу. В конце сверь все разделы и пакеты,
> проверь навигацию и выполни `task docs:build`. Укажи границы проверки.

## Возобновление работы

1. Сверить последние изменения и `git status --short` с точкой продолжения.
   Прочитать инструкции модуля, в котором предстоят правки.
2. Найти в карте текущую тему и проверить, какие её части уже описаны.
   При наличии прерванной работы начать с последнего непроверенного
   утверждения или изменения.
3. После завершения статьи и перед остановкой обновить точку продолжения.
   В записи указать дату, номер, статью, ссылки на код, способ и результат
   проверки, ограничения и следующую часть темы. Если есть коммит, указать его.
4. Дефекты движка и общие технические долги вести
   [на доске](../taskboard-guidelines.md). В журнале достаточно номера
   карточки и влияния проблемы на достоверность текста.

**Тема готова**, когда из оглавления доступны описание подсистемы и
сведения о её интерфейсах, проверены ключевые утверждения и названы
ограничения. Примеры проверяются отдельно. Наличие демонстрации
не означает, что тема описана целиком.

**Проход завершён**, когда есть результаты по всем темам карты,
сверены пакеты шести районов, проверены ссылки между сайтами и прошла
строгая сборка. Проверки, для которых нужны другие ОС или устройства,
перечисляются в итоговом отчёте с условиями воспроизведения.

## Записи

### 2026-12-12 · 12 · Самостоятельный интерфейс, граф узлов и графики

* [Интерфейс без сцены](../interface/host.md). У [композиции](../../graphics/termin-gui-native/src/offscreen_composition.cpp)
  между `resize` и `tick` получены два разных размера, 640 × 320 и
  480 × 240. Второй кадр прочитан как массив `float32`. Проверены запрос
  следующего кадра, регистрация корня и закрытие. В примере Tally исправлен
  устаревший тип цвета (`0bdaceda1`). Тот же C++ проект собран с двумя
  установленными поставками, оконное приложение не запускалось.
* [Узлы](../interface/nodes.md). В Graphics SDK проверены снимки, правило
  `any`, отказ при несовместимых входах, замена единственного ребра,
  цикл и поведение [кодека](../../graphics/termin-nodegraph/src/serialization.cpp)
  при нарушении кратности. Пример `native_nodegraph_demo.py` вывел PNG.
* [График](../interface/plots.md). Числа из программы на C++ совпали в
  Full и Graphics (`210 140 -> 15 2.4`). У [виджета](../../graphics/tcplot-gui-native/src/plot2d.cpp)
  проверены форма данных, создание маркера, повторное использование индекса
  удалённой линии и перетаскивание. Исправление и регрессионный тест
  `850d11100`. Проверены регистрация в UiScript и тип найденного виджета.
* [Пространственные графики](../interface/plots3d.md). Код из обеих вставок
  выполнен с [моделью](../../graphics/tcplot/include/tcplot/retained_chart3d.h)
  и виджетом. Сверены ортографическое приближение, удаление линии и две
  формы данных поверхности. Пройдено 43 теста Python и 23 CTest пакетов
  графа и графиков.
* [Куда приехала кабина](../interface/cabins.md). [Программа](../interface/cabins.py)
  отрисовала граф с двумя вложенными виджетами через Vulkan на llvmpipe.
  SHA-256 обоих снимков совпадают при повторном запуске и в двух профилях.
  `task docs:build` собрал пять сайтов, проверены 319 страниц и 41 591 URL.

### 2026-12-12 · 12 · Интерфейс и пространство · `83dc78d97`

* [Документ](../interface/document.md). В Graphics SDK на двух кнопках
  воспроизведены раздельное наведение и захват при движении мыши.
  Отпускание над соседней кнопкой не даёт щелчка. При возврате над
  первую получен один. Сверена [доставка](../../graphics/termin-gui-native/src/tc_ui_interaction.c).
* [UiScript](../interface/uiscript.md). Проверены отдельная загрузка,
  зависимости типов, смена подписи, ревизии и замена одного из двух
  экземпляров. Проверены отказы при повторе имени, конфликте вариантов,
  неизвестном типе и неверной раскладке. Сверены
  [реестр](../../graphics/termin-gui-native/src/ui_document_asset.cpp)
  и [упаковщик](../../editor/termin-project-build/python/termin/project_build/runtime_package/ui_documents.py).
* [Распределение места](../interface/layout.md). Извлечённый из статьи
  ряд дал все пять строк таблицы в обоих SDK. Исправлен невыполнимый
  [пример с пропорцией](../../graphics/termin-gui-native/docs/widget-layout-spec.md).
  Короткую запись ребёнка после дефиса и корневые словари неверно
  читал [YAML](../../core/termin-base/src/trent/yaml.cpp). Исправлено
  в `0d2837899`. Новый тест воспроизвёл ошибку до пересборки. После
  пересборки обеих поставок пройдены все 10 проверок trent.
* [Плотность](../interface/density.md) и [экранный слой](../interface/screen.md).
  Из [табло](../interface/plates/board.uiscript) получены два кадра
  960 × 540 через [UIWidgetPass](../../engine/termin-render-passes/src/ui_widget_pass.cpp)
  без окна, на Vulkan llvmpipe. В четырёх случаях сверены реальные нажатия
  через дисплей и захват. Сохранены дескрипторы при смене масштаба,
  проверены отступ 24 пикселя, порог 600 и удаление экземпляра у компонента.
* [Панель в мире](../interface/world-panel.md). Взяты исходные UiScript,
  конвейер и преобразование из [Quest Showcase](../../test-projects/quest-openxr-showcase/).
  Воспроизведены текстура, попадания спереди и сзади, два указателя,
  уход за край и переключение флажка через
  [C API](../../engine/termin-input/include/termin/input/tc_world_pointer_surface.h).
  Сопоставлены 273 точки в собранном JS и SDK, отклонение UV до 1,42 × 10⁻⁸.
  Проверены светлая и тёмная вёрстка на ширинах 1290 и 390. Без HMD.
* Пройдены 50 тестов Core, GUI и компонентов, тест взаимодействия XR,
  110 Python-проверок интерфейса и 79 проверок упаковки и валидации.
  Пять сайтов собраны, 314 страниц и 39 544 ссылки проверены. Далее
  графические инструменты и звук.

### 2026-12-12 · 12 · Ввод · `8f5e13219`

* [Выбор области](../interface/routing.md). На экране без окна 800 × 400
  воспроизведены [доставка мыши и фокус](../../engine/termin-display/src/tc_display_input_router.c),
  два независимых касания и отмена при потере фокуса. Луч из примера
  начинается в `(0.1, 1, 0.3)`, без смещения X стал −1,9. При прокрутке
  над соседней областью во время захвата возможны устаревшие координаты,
  #4140.
* [Обработчики](../interface/handlers.md). Проверены приоритет, маска,
  `handled` и возврат из [Python](../../engine/termin-bootstrap/src/bootstrap_python.cpp),
  доставка при STOP и INACTIVE через прямой вызов дисплея. Потеря
  фокуса не доходит до `InputComponent`, #4141. Сверен [рабочий вид](../../editor/termin-app/cpp/termin/editor/editor_viewport_input_manager.cpp).
  Программа C++ в SDK проверила [реестр](../../engine/termin-input/src/input_device_registry.cpp)
  с нулём, одним и двумя синтетическими устройствами XR.
* 41 тест C/C++ по вводу, UI, графам и звуку, 11 тестов Python по
  дисплею, UI и звуку прошли. Сборка строгая. Все 37 109 ссылок
  проверены на 308 страницах, включая 486 переходов к коду.

### 2026-12-12 · 11 · Размерная скоба · `e5bb74ca3`

* [Линии и надписи](../render/annotations.md) и [путеводитель по компонентам](../../engine/termin-components/termin-components-render/docs/index.md).
  Из [четырёх точек](../../engine/termin-components/termin-components-render/src/line_renderer.cpp)
  и [надписи](../../engine/termin-components/termin-components-render/src/world_text_component.cpp)
  на сцене Deferred Prototype получены три кадра на Vulkan без окна.
  Сопоставлены ориентации, размер трубки и положение подписи. Оба
  фрагмента Python извлечены из статьи и запущены вместе. После
  растяжения по X получилось `2,76`. Прошли 35 тестов Python по API
  компонентов и реестру импортёров, строгая сборка и обход ссылок
  306 страниц.

### 2026-12-12 · 10 и 11 · Переходы, спрайты и карты · `dd8610860`

* [Плавные переходы](../animation/tween.md) и [идентичность ссылок](../../engine/termin-scene/docs/handles.md).
  В `d55f2bbdb` исправлены сравнение и хеш ссылок на узел,
  [отмена и запуск цепочки](../../graphics/termin-tween/python/termin/tween/manager.py).
  Воспроизведены шесть отказов, после пересборки SDK прошли 70 тестов
  сцены, переходов, клипов и компонентов. Пример даёт X = 3,5, далее
  в игровом шаге проверены автоматическое продвижение и снятие
  [компонента](../../engine/termin-components/termin-components-tween/python/termin/tween_components/component.py).
  Пересобран отдельный Graphics SDK.
* [Прыжок](../animation/sprites.md). Для 201 положения шкалы считаны
  рисунок, номер кадра и список событий [аниматора](../../engine/termin-components/termin-components-render/src/sprite_animator_2d.cpp)
  на реальном [клипе](../../test-projects/sprite-flipbook/Assets/Hop.spriteclip).
  При одном шаге сцены семь результатов отличаются от целочисленной
  шкалы миллисекунд, все совпали с режимом `float` в статье.
  Проверены светлая страница и тёмная мобильная вёрстка.
* [Спрайт в сцене](../render/world2d.md). Импортированы пять рамок,
  проверены границы в XZ, сравнивались основная и временная ссылки.
  Сверены [проход](../../engine/termin-render-passes/src/world2d_pass.cpp)
  и [сортировка](../../graphics/termin-render-core/src/world2d_ordering.cpp).
  Пройдены четыре теста C++, включая чтение пикселей с Vulkan.
* [Карта](../render/tiles.md). В SDK проверены адресация отрицательных
  клеток, заливки по 256, 257 и 768 занятых клеток, поворот, удаление,
  получение ссылок из JSON. Сверены [данные](../../engine/termin-components/termin-components-render/src/tile_map_asset.cpp)
  и [обновление кэша](../../engine/termin-components/termin-components-render/src/tile_map_renderer_2d.cpp).
  13 тестов импортёров спрайтов, клипов и карт прошли.
* `task docs:build` собрал пять сайтов, проверены 305 страниц,
  35 958 ссылок и 472 перехода в репозиторий.

### 2026-12-12 · 10 · Ключи и скелет · `c2a64b014`

* [Клип и время](../animation/clip.md). Сопоставлены [реестр](../../graphics/termin-animation/src/tc_animation_registry.c),
  [Python](../../graphics/termin-animation/cpp/bindings/animation_module.cpp)
  и [импорт](../../graphics/termin-animation/python/termin/animation/clip.py).
  В Graphics SDK проверена первая выборка, пустой результат `sample`
  для дорожек и отказы `sample_track` для кубических кривых, весов
  и отсутствующего индекса.
* [Файл](../animation/file.md). Извлечённые из текста JSON и Python
  проверены через [загрузчик](../../graphics/termin-animation/python/termin/animation/clip_io.py).
  Получены две независимые версии длительностью 2 и 1 с, при ошибке
  порядка ключей сохранена прежняя версия. Сверена
  [политика .meta](../../engine/termin-default-assets/python/termin/default_assets/animation/asset_plugin.py).
* [Привязки](../animation/player.md). В `940b6e14f` исправлены
  [обновление привязок](../../engine/termin-components/termin-components-animation/src/animation_player.cpp)
  после добавления и замены клипов, замены целей и выдача Python-ссылки
  на элемент изменяемого вектора. Две новые проверки падали на прежнем SDK.
  После пересборки прошли 136 тестов импортёра, клипов, компонентов, ресурсов
  и инспектора. Усиленная [проверка чтения через инспекцию](../../engine/termin-components/termin-components-animation/tests/test_animation_player_node_targets.py)
  также прошла. В сцене из примера проверены две одноимённые цели
  и восстановление пустой позиции между ними после сохранения и загрузки.
* [Шкала времени](../animation/sampling.md). Функция из собранного JS
  сравнена с данными `sample_track` и проигрывателя в SDK во всех 388
  сочетаниях времени, способа интерполяции и повтора. Наибольшее
  расхождение менее 5 × 10⁻¹⁶. Проверены светлая широкая и тёмная
  узкая страницы в браузере без дисплея.
* [Скелет](../animation/skeleton.md). Проверены [экземпляр](../../graphics/termin-skeleton/src/skeleton_instance.cpp),
  [контроллер](../../engine/termin-components/termin-components-skeleton/src/skeleton_controller.cpp)
  и [рендерер](../../engine/termin-components/termin-components-render/src/skinned_mesh_renderer.cpp).
  Примеры дали 5 и 3, для меша 2. Пройдены 56 тестов Python по матрицам
  и компонентам, два нативных теста скелета и клипа. Отмечены пересчёт
  при чтении Python (#4138, воспроизведено) и усечение блока до 128
  матриц (#4139, по коду упаковки и шейдера).
* Собраны пять сайтов, сверены 301 страница и 450 ссылок на исходники.
  Следующая часть — переходы и спрайты.

### 2026-12-12 · 11 · Самостоятельная графика · `14e7c5424`

* [Устройство](../render/devices.md). Проверены [хост](../../graphics/termin-graphics/src/tgfx2/graphics_host.cpp),
  [фабрика](../../graphics/termin-graphics/src/tgfx2/device_factory.cpp) и
  [контекст](../../graphics/termin-graphics/src/tgfx2/render_context.cpp).
  Отдельная программа C++ воспроизвела отказ второго общего устройства,
  одновременную работу изолированного и общего, повторную установку после
  закрытия, лишний вход и выход из кадра, завершение предыдущего прохода
  при отклонении пустого описания следующего.
* [Один пиксель](../render/one-pixel.md). Код C++ и CMake из статьи
  собран против установленного Graphics SDK. Вне окна на Vulkan llvmpipe
  получены 0,2510 и 0,5020 для RGBA8, 0,2500 и 0,5000 для RGBA16F.
* [Координаты](../coord_system.md). Сверены [Slang](../../graphics/termin-graphics/resources/builtin_shaders/termin_prelude.slang),
  параметры компилятора, порядок вершин и [функции OpenGL](../../graphics/termin-graphics/src/tgfx2/opengl/gl_coordinates.cpp).
  Из C++ для трёх уровней возможностей получены строки 270 и 509, для
  ограниченных реализаций z = 3,8. Пройдены 13 тестов устройства и форматов.
  Расчёты и исходники других API проверены без физического вывода.
* [Окна](../render/windows.md). Сопоставлены [очереди](../../graphics/termin-window/src/window_manager.cpp),
  [показ SDL](../../graphics/termin-window/src/sdl_backend_window.cpp) и
  [Python-адаптер](../../graphics/termin-gui-native/python/bindings/gui_native_bindings_window_adapter.cpp).
  Проверены сигнатуры установленного пакета. Интерактивный сеанс с
  переносом окна между мониторами не проводился.
* [Визуальная сцена](../render/visual-scene.md). Обе вставки исполнены
  в Graphics SDK. Проверены [поиск](../../graphics/termin-visual-scene/src/tc_visual_scene3d.c)
  и [кубик](../../editor/termin-app/termin/editor_native/orientation_cube.py).
  Внутренний справочник обещал линейный обход, замеры пустых групп от 128
  до 2048 подтвердили квадратичный рост затрат на перебор, #4137.
  Вместе с окнами пройдены ещё 20 нативных проверок и 48 тестов Python,
  включая просмотрщик моделей. [Graphics Showcase](../../examples/graphics-showcase/README.md)
  прошёл без окна 12 секций, получены отчёт и PNG, проверены глазами.
* Обновлены указатели и описания пяти библиотек. Строгая сборка пяти
  сайтов прошла, 296 страниц и 431 ссылка в исходники проверены.
  Далее — клипы, проигрыватель, скелет, плавное изменение свойств и спрайты.

### 2026-12-12 · 11 · Свет и тени · `72b9b89a3`

* [Свет](../render/lighting.md). Сопоставлены [Light](../../engine/termin-lighting/cpp/light.cpp),
  [компонент](../../engine/termin-components/termin-components-render/src/light_component.cpp),
  [сбор](../../engine/termin-engine/src/scene_light_collector.cpp) и
  [окружение](../../engine/termin-render-passes/src/environment_lighting.cpp).
  Листинг SDK дал (2, 2, 2) на границе и ноль за ней.
  Проверены поля сохранённого прожектора, значения по умолчанию и
  `match_range(10)`. Обновлён [вход пакета](../../engine/termin-lighting/docs/index.md).
* [Карты и каскады](../render/shadows.md). Отдельно проверены
  [C++](../../engine/termin-render-passes/src/shadow_camera.cpp) через
  установленную библиотеку для трёх разбиений и листинг Python
  на пустой сцене. В `d6ed0a0b5` устранена потеря первой записи
  `shadow_settings`. [Регрессия](../../engine/termin-engine/tests/test_scene_rendering_lifecycle.py)
  падала, после сборки прошла. Пройдены 79 тестов Python по жизненному
  циклу, теням и рендеру, ещё 11 по настройкам редактора и конвейеру.
  Пройдены шесть нативных тестов со сравнением пикселей прямого
  и отложенного света, проверкой каскадов и отбора геометрии.
* На Vulkan llvmpipe отрисованы режимы Hard, PCF и Poisson, один
  и три каскада, без теней, с изменением обоих полей bias. По проходу
  с тремя каскадами команды распределились как 1, 2, 2. Независимость
  изображения от `LightComponent.shadows_bias` подтверждена равными
  SHA-256, #4136. Бездействующее присваивание удалено из [маяка](../first-camera/harbor.py),
  [проверка CLI](../../editor/termin-cli/tests/test_first_camera_guide.py) прошла.
* Собраны пять сайтов, сверены 292 страницы и 407 ссылок в репозиторий.
  Следующая часть — самостоятельное графическое приложение.

### 2026-12-12 · 11 · От меша до программы устройства · `da744e2e6`

* [От компонента до команды](../render/items.md).
  [Выбор материала](../../engine/termin-components/termin-components-render/src/mesh_renderer.cpp)
  и [планировщик](../../graphics/termin-render-core/src/render_item_submission.cpp).
  Проверены разные материалы в слоте 0 и общей ссылке, локальная копия,
  два проектных бита с промежутком, ошибки имени и длины реестра.
  В `bc05244ae` исправлены две ложные диагностики о подстановке слота 0,
  добавлен [тест](../../engine/termin-components/termin-components-render/tests/python/test_render_components_api.py).
  После `task build` и обновления тестового окружения 168 проверок
  Python для компонентов, материалов и рендера прошли.
* [Видимость и группы](../render/visibility.md).
  [Плоскости](../../graphics/termin-render-core/src/render_item_culling.cpp),
  [объединение](../../engine/termin-render/src/static_mesh_batch.cpp).
  В DeferredPrototypeShowcase на Vulkan llvmpipe оба куба перенесены
  по X в 1000 и 1010. Три прохода дали 0, 1, 1 команд. При отключении
  отбраковки получилось 2, 2, 1. В исходном виде тоже 2, 2, 1.
* [Материалы](../render/materials.md).
  [Загрузчик](../../engine/termin-default-assets/python/termin/default_assets/render/material_asset.py)
  и [повторное чтение](../../engine/termin-default-assets/tests/test_material_asset_texture_persistence.py).
  Проверены два JSON-фрагмента и листинг с копией. Проверены также
  сохранение общего значения 0,9, символическая ссылка и 17 тестов
  материалов и обновления шейдера. Потеря настроек transparent — #4134.
* [Блик](../render/normals.md).
  [Преобразование вершин](../../graphics/termin-graphics/resources/builtin_shaders/termin_vertex_transform.slang)
  сопоставлено с CPU. Листинг дал 6050 вершин и 12096 треугольников.
  Два кадра с одинаковой геометрией получены в SDK на Vulkan llvmpipe,
  расхождение при неравномерном масштабе — #4135. Проверена тёмная тема.
* [Программа Signal](../render/shaders.md) прошла [парсер](../../graphics/termin-materials/src/shader_parser.cpp),
  импорт и действительный вывод на правом кубе в той же сцене.
  Сверены стандартные программы и порядок фаз.
* [Компиляция](../render/artifacts.md). [Профили](../../graphics/termin-graphics/include/tgfx2/shader_artifact_target.hpp)
  и [разрешение инструментов](../../graphics/termin-shader-runtime/termin/shader_runtime.py).
  Листинг скомпилирован для Vulkan (16 байт материала, привязка 11),
  OpenGL 450, 330, WebGL2 (проверены версии в тексте GLSL). Для последних
  трёх проверка ограничена компиляцией. Отдельно прошли 17 нативных
  тестов сборки шейдеров, отсечения, группировки, ABI и выбора устройства.
  D3D11 и WebGPU здесь проверены по исходникам, без исполнения.
* `task docs:build` собрал пять сайтов, сверены 290 страниц и 394
  ссылки в репозиторий. Далее свет, тени и графические API.

### 2026-12-12 · 11 · Расписание, конвейеры и отложенное освещение · `4c19441c7`

* [Кадр](../render/frame.md). [Планировщик](../../engine/termin-engine/src/render_frame_planner.cpp)
  и [проверки](../../engine/termin-engine/tests/test_render_frame_planner.cpp)
  связывают запрошенные цели, зависимости от материалов, скрытые потребители
  и циклы. Сверены две стадии вывода и поиск `file:`.
* [Граф проходов](../render/frame-graph.md). Различены
  [структурный граф](../../graphics/termin-render-core/src/tc_frame_graph.c)
  и [расписание исполнения](../../graphics/termin-render-core/src/frame_graph_schedule.cpp).
  Пример извлечён из Markdown. SDK вернул 10 проходов, общий буфер для пяти
  версий `empty` и отдельную группу финального цвета. При ошибке двух
  писателей `PipelineFrameGraphView` удерживал неудачный граф после
  исключения в `__enter__`. Повторный запрос после устранения конфликта
  возвращал пустой список. Отдельная правка `4de7eb3cf` проверена до и после
  на [тесте](../../engine/termin-render/tests/framegraph_test.py), затем в
  установленном SDK после `task build` и обновления окружения.
* [Конвейеры](../render/pipelines.md). Проверены [обе формы импорта](../../engine/termin-default-assets/tests/test_pipeline_asset_identity.py),
  [состав Default](../../engine/termin-engine/src/default_pipeline_factory.cpp),
  [цвет](../../graphics/termin-render-core/src/color_output.cpp) и возврат
  `UnknownPass` в файл. Исправлена устаревшая копия спецификации шаблона.
  Пустой экземпляр C и загруженный конструктором C++ — разные стадии.
* [Тень появляется раньше куба](../render/deferred.md).
  Фрагмент из статьи дал 13 узлов, включая два `GraphAliasPass`. Из
  [проверочного проекта](../../test-projects/deferred-prototype-showcase/README.md)
  получены четыре PNG 960 × 540 через Vulkan на llvmpipe. В отдельном
  экземпляре `DeferredPrototype` для исходной камеры по очереди выбраны
  экспорт базового цвета, отложенного света, прямой отрисовки и штатный
  выход. Кадры и переключатель на странице проверены визуально.
* Штатный `task test:cpp -- --no-window-tests` пересобрал старые бинарники
  (включая ранее падавший `UIWidgetPass`). С разрешёнными сокетами loopback
  прошли 277 из 277 выбранных регистраций CTest, в манифесте две вне отбора.
  Выборки Python по рендеру и графике — 257 успешных, пропущены 6
  платформенных проверок, ещё 16 успешных по конвейерам и импорту.
  После правки представления графа повторно прошли 52 теста.
  Строгая сборка пяти сайтов и проверка ссылок на 284 страницах прошли.

### 2026-12-12 · 02 · Камера и область вывода · `219c32320`

* [Камера](../render/camera.md). По [компоненту](../../engine/termin-components/termin-components-render/src/camera_component.cpp)
  и [строителю](../../editor/termin-player/termin/player/scene_builder.py)
  сверены режимы, единицы, поведение при опечатке и роль `target`.
  Проверены в SDK чётная и нечётная ширина, округление позиции,
  различие `aspect` и размеров области. Пример с маяком проходит тест CLI.
* [Проекция и луч](../render/projection.md) и [схема](../render/field-of-view.md).
  Код из Markdown исполнен в живой сцене. [Проекция](../../core/termin-base/include/termin/camera/screen_ray.hpp)
  точки за камерой даёт центр кадра с глубиной 1.32. Луч из `(580, 210)`
  пересекает плоскость на исходной точке. Формулы JavaScript сопоставлены
  с камерой SDK в 120 сочетаниях (4 режима, 5 углов, 6 удалений), максимальное
  расхождение менее 4·10⁻¹³. Проверены снимки страницы при 1440 × 1060
  и 415 × 930, светлая и тёмная темы.
* [Цель и область](../render/viewports.md). Оба фрагмента исполняются
  с примером проекции. На [рабочем Viewport](../../engine/termin-display/src/tc_viewport.c)
  проверены три размера, маска и способ получения камеры. Конструктор
  [Python](../../engine/termin-display/bindings/viewport/viewport_module.cpp)
  игнорирует `camera` и `pipeline` (№4133). Привязка через цель работает.
  Сверены [подключение](../../engine/termin-engine/src/rendering_manager.cpp),
  [планировщик](../../engine/termin-engine/src/render_frame_planner.cpp)
  и [вывод](../../engine/termin-engine/src/display_presenter.cpp).
* [Камера редактора и превью](../render/editor-camera.md).
  [Переход проекций](../../editor/termin-app/tests/test_editor_camera_render_binding.py),
  рабочая плоскость и [снимки из SDK](../../editor/termin-app/tests/test_scene_preview.py)
  прошли 11 проверок, включая серию PNG вне экрана. Интерактивный сеанс
  оконного редактора не запускался.
* Отдельный коммит `e069f7093` устранил расхождение при чтении полей
  [инспекции](../core/inspection.md). В `serialize_all` дублировалось
  преобразование без `TC_VALUE_DOUBLE`. Потеря скаляра и элементов списка
  воспроизведена [регрессионным тестом](../../engine/termin-scene/tests/test_entity_clone_python.py).
  Прямая запись через `SceneManager.save_scene` сохраняла их верно.
  После `task build` и `task test:python:setup` прошли 83 теста Python
  сцены, инспекции, камеры, вывода, рендера и CLI. Дополнительно сверены
  словари Python, копия и JSON. До пересборки прошли 9 профильных CTest.
* `task docs:build` прошёл для пяти сайтов. Проверены ссылки и якоря
  на 280 страницах, включая ссылки на исходники.

### 2026-12-12 · 20 · Геометрия, значения и общие службы · `6b7393a2b`

* [Геометрия](../core/geometry.md). По [биндингам](../../core/termin-base/python/bindings/geom/)
  и в SDK проверены порядок умножения, ромб со скалярным произведением
  −1.5, нормаль длиной меньше единицы, вырождение, доступ по столбцам
  и возврат копий `lin`/`scale`. Отсутствие проверки границ матриц
  по коду — №4127. Некорректные адреса не передавались.
* [Имена и дескрипторы](../core/storage.md). Клиент C с
  [пулом](../../core/termin-base/src/tc_pool.c) и сохранённой эпохой
  получил в ячейке 0 поколения 1, 2, 3. Сверено интернирование строк.
* [Данные](../core/values.md). В C проверены независимость копии дерева,
  разница между пустым и отсутствующим ключом, копирование двух строк
  в [плотный буфер](../../core/termin-base/src/tc_tensor.c). В C++
  после [конверсии](../../core/termin-base/src/tc_value_trent.cpp) 3.0
  стала целым, 2⁵³ + 1 округлилось до 2⁵³ (№4129).
* [События](../core/events.md). Проверены замена подписчика во время
  [доставки](../../core/termin-base/src/tc_event.c), время жизни
  `SceneEventSubscription`, отличие отмены работы до и после
  [выбора порции](../../core/termin-dispatch/src/dispatcher.cpp),
  вложенный разбор и нулевой предел. Накопление отписок — №4128.
* [Журнал и настройки](../core/log.md). На [биндинге](../../core/termin-base/python/bindings/tcbase_module.cpp)
  записаны и удалены вложенные настройки во временном файле, получены
  два сообщения при ёмкости 2 и потери 1, 0 при двух чтениях.
* [Поля](../core/inspection.md) и [реестр](../core/registry.md).
  Проверены [переходы Python](../../core/termin-inspect/src/tc_inspect_python.cpp),
  повтор путей в разных классах, два независимых флага, отсутствие
  ограничения записи по `max` и `read_only`, обработчик пары,
  исключения. Все листинги Python из семи статей выполнены вместе.
  По [диспетчеру C](../../core/termin-inspect/src/tc_inspect.c) проверена
  частичная запись до первого неизвестного поля.
* Обновлены [справочные страницы пакета](../../core/termin-inspect/docs/index.md)
  вместо прежних примеров с указателями на возвращаемые значения,
  устаревшей публикацией и сборкой из подкаталога. Из Markdown извлечены
  полная программа и CMakeLists, собраны с установленным SDK. Получено
  `hours=7 applied=1 stopped_at=minutes`. Отдельные клиенты C подтвердили
  отсутствие двух объявленных символов JSON (№4130), 21 объявленный
  обработчик при нуле заполненных имён (№4132).
* Пройдено 26 тестов CTest и 239 проверок Python с 18 подпроверками
  Core. Пять сайтов собраны строго, 275 страниц, 24 933 URL без
  неразрешённых целей. Дополнительно собран в строгом режиме внутренний
  справочник `termin-inspect` с отдельным каталогом вывода.

### 2026-12-12 · 05 · Префабы и повторная генерация · `1d8d305bd`

* [Префаб и его экземпляры](../assets/prefabs.md). Сверены
  [документ](../../engine/termin-prefab/src/prefab_document.cpp),
  [размещение](../../engine/termin-prefab/src/prefab_instantiator.cpp) и
  [запись](../../engine/termin-prefab/python/termin/prefab/persistence.py).
  В SDK проверены два дерева, отличающиеся UUID, перевод адресов в обе
  стороны и два переопределения при создании с именем и положением.
* [Обновление](../assets/overrides.md). Проверены
  [структура](../../engine/termin-prefab/src/prefab_structure_reconcile.cpp)
  и [поля](../../engine/termin-prefab/src/prefab_override_restore.cpp).
  Прямая запись имени стёрлась, записанное правило сохранилось.
  Подавление сделало старый дескриптор недействительным, счётчик
  отложенных правок сменился с 0 на 1 и обратно. Сброс вернул
  `Departure`. Повтор совпавших редакций дал `revision_updated=True`.
* [Рецепты](../assets/recipes.md). Сверены
  [слияние](../../editor/termin-scene-recipe/python/termin/scene_recipe/model.py)
  и [адаптер](../../editor/termin-app/termin/editor_core/scene_recipe_adapter.py).
  На сцене SDK c UndoStack повторены UUID из статьи, конфликт 2/3/5,
  решение `scene`, отсутствие повторного конфликта, сброс и Undo.
  Вне GUI проверено 63 теста Python и 4 подпроверки префабов,
  редактирования и рецептов, 3 теста CTest. Вызовы по MCP проверены
  тестами CLI с подменой транспорта. Сеанс пользователя не затрагивался.
  Сборка пяти сайтов и проверка ссылок на 268 страницах прошли.

### 2026-12-12 · 09 · Графические ресурсы · `bebd83321`

* [От файла GLB до сцены](../assets/glb.md) сверено по
  [декодеру](../../graphics/termin-glb/python/termin/glb/native.py),
  [регистрации](../../editor/termin-glb-adapters/python/termin/glb_adapters/asset.py),
  [экземплярам](../../editor/termin-glb-adapters/python/termin/glb_adapters/instantiator.py)
  и [просмотрщику](../../editor/termin-model-viewer/python/termin/model_viewer/model.py).
  В файле с одним треугольником получены переносы `(2, 3, 4)` и
  `(2, −4, 3)`, указанные в статье границы, два уровня иерархии
  и `UnknownMaterial` при отсутствии `CookTorrancePBR`. После
  регистрации материалов из копии stdlib найден настоящий материал.
  Изменение длины ребра с 1 до 2 видно через прежний дескриптор.
  Воспроизведены и зарегистрированы коллизия дочерних UUID у двух
  моделей (№4123) и удержание старых частей при замене (№4124).
* [Меши](../assets/meshes.md). Сверены [запросы](../../graphics/termin-mesh/src/resources/tc_mesh.c)
  и [компонент](../../engine/termin-components/termin-components-mesh/components/mesh_component.cpp).
  Пример с лучом в SDK вернул `1.0 (0.5, 0.25, 0.25) (0, 1, 2)`.
  Проверены координаты и обход граней OBJ. При смене типа публикации
  исчезла ссылка из сцены, получены ревизии 0, 1, 2, 3.
  Ложный успех повторного чтения повреждённого OBJ — №4125.
  В заметках пакета исправлен устаревший импорт `tmesh`.
* [Пиксели и текстуры](../assets/textures.md). Проверены кодирование
  и [декодирование](../../graphics/termin-image/python/termin/image/__init__.py)
  изображения 1 × 2, отложенная регистрация и порядок пикселей
  в [передаваемых данных](../../graphics/termin-graphics/src/tgfx_texture_handle.cpp)
  до и после транспонирования. Проверка на CPU без вывода в окно.
* В дополнение к проверкам реестра пройдены 138 тестов Python по
  моделям и мешам, 12 тестов данных текстуры, 2 проверки команды
  `termin show` и 7 нативных тестов геометрии, кодеков и GLB.
  Строгая сборка прошла, проверены ссылки на 265 страницах.

### 2026-12-12 · 09 · Ресурсы и импорт · `688501816`

* [Ресурсы и ссылки](../assets/index.md) сверены с
  [реестром](../../engine/termin-assets/termin_assets/asset_registry.py),
  [хранилищем](../../engine/termin-assets/termin_assets/asset_store.py)
  и [загрузчиком](../../engine/termin-assets/termin_assets/data_asset.py).
  В примере получено `2`, `True`, `True`. При снятии регистрации
  в снимке осталось две записи, в живом представлении одна.
  После отказа при разборе файла сохранилось 200 с версией 0,
  после исправления получено 210 с версией 1.
* [Обнаружение и повторный импорт](../assets/import.md) сверены с
  [наблюдателем](../../engine/termin-assets/termin_assets/project_file_watcher.py),
  [менеджером](../../engine/termin-assets/termin_assets/resource_manager.py)
  и [поставкой ресурсов](../../engine/termin-stdlib/python/termin/stdlib/__init__.py).
  Из установленного SDK перечислены 17 импортёров. Временный проект
  получил 22 файла при первом запуске синхронизации, 0 при втором.
  В пробном режиме очистки лишний файл попал в счётчик, но остался
  на диске. Пройдено 40, 181 и 5 тестов трёх пакетов соответственно.
  Строгая сборка пяти сайтов и проверка ссылок обеих страниц прошли.

### 2026-12-12 · 07 · Мир, сцены и цикл приложения · `619440fae`

* [Реестр и файлы](../engine/scene-manager.md). Сверены
  [реестр C++](../../engine/termin-engine/src/scene_manager.cpp)
  и [биндинг](../../engine/termin-engine/bindings/scene_manager_bindings.cpp).
  В SDK выполнено копирование неактивной сцены с передачей пути.
  При закрытии копии оригинал остался жив. Исправлены устаревшие
  сведения о ключах и запросах в [заметках пакета](../../engine/termin-engine/docs/index.md).
* [Мир между двумя комнатами](../engine/world.md). Пример с
  `enter_workshop` проверен с двумя привязанными сценами.
  В копии [Portal Walk](../../test-projects/world-controller-scene-cycle/README.md)
  при `--headless --frames 500 --dt 0.02` с автоматическим движением
  получено `PASS`, две активации двора, один запуск и сохранённое
  расстояние 6,85. README теперь отражает пропуск ресурсов рендеринга.
  [Принятие запроса](../../engine/termin-engine/src/world_context.cpp)
  и [шаг смены сцены](../../engine/termin-engine/src/engine_core.cpp)
  проверены также с двумя разными запросами до шага.
* [Цикл](../engine/loop.md). В отдельном процессе SDK получены `None`,
  `Yard SceneMode.PLAY`. Без [инициализации](../../engine/termin-bootstrap/src/bootstrap_core.cpp)
  запрос был принят, но подключение `render_mount` сорвалось и
  основной сцены не появилось. Пройдено 47 тестов Python по сеансу,
  контроллеру, циклу и рендерингу, 10 готовых тестов CTest движка
  и bootstrap. Проверки без рабочего стола. Пять сайтов собраны,
  ссылки на 260 страницах проверены.

### 2026-12-12 · 06 · Модули проекта · `f5a598d21`

* [Модель](../../engine/termin-modules/docs/index.md),
  [дескрипторы](../../engine/termin-modules/docs/descriptors.md) и
  [порядок замены](../../engine/termin-modules/docs/lifecycle.md)
  сверены с [разбором](../../engine/termin-modules/src/module_descriptor_parser.cpp)
  и [загрузчиком](../../engine/termin-modules/src/module_runtime.cpp).
  В копии примера Linux `--module python_demo` завершился с кодом 1
  из-за незагруженного поставщика. После явного указания `cpp_demo`
  первым загружены оба модуля, код 0.
* [Библиотека и поколения](../../engine/termin-modules/docs/native.md).
  [Проверка ABI](../../engine/termin-modules/src/native_module_abi.cpp)
  через `termin_module_native_validator --inspect` подтвердила
  `cpp_demo` и ABI 1. В отдельно собранной библиотеке `probe` пример
  с `ctypes` получил 11, после замены старый вызов завершился с
  ожидаемым `RuntimeError`, новый вернул 11.
* [Пакеты Python](../../engine/termin-modules/docs/python.md) сверены с
  [импортом](../../engine/termin-modules/src/module_python_backend.cpp)
  и [учётом регистраций](../../engine/termin-modules/python/termin_modules/module_context.py).
  В SDK без установки пакетов `termin-scene==9999.0` пропустил
  установленную версию 0.5.8. Ограничение зарегистрировано в №4118.
* [Открытая сцена](../../engine/termin-modules/docs/callbacks.md) и
  [интерфейсы](../../engine/termin-modules/docs/python-api.md) сверены
  с [интеграцией](../../engine/termin-engine/src/modules/term_modules_integration.cpp)
  и [проектной обёрткой](../../editor/termin-project-modules/python/termin/project_modules/runtime.py).
  Пример с `resolve_closure` выполнен в SDK. Старый [пример C++](../../engine/termin-modules/examples/basic/main.cpp)
  игнорировал отказ при живом потребителе. После исправления `4ccc822fe`
  программа, собранная с установленным SDK, успешно заменила пару.
  На некорректном дескрипторе получены диагностика и код 1.
* 52 теста `termin-project-modules` и 5 тестов `termin-stdlib` прошли
  через `task test:python`. В готовой сборке пройдены
  `termin_modules_runtime_test` и `termin_engine_cpp_module_hot_reload_test`.
  Пять сайтов собраны, ссылки на 257 страницах проверены.
  Ветвь загрузчика DLL сверена по коду, без запуска Windows.

### 2026-12-12 · 06 · Компоненты, активация и замена · `42bda8906`

* [Тип и экземпляр](../../engine/termin-scene/docs/components.md) сверены с
  [публикацией Python](../../engine/termin-scene/python/termin/scene/python_component.py)
  и [требованиями типов](../../engine/termin-scene/src/tc_entity_pool.c).
  Фрагмент с часами запущен через `sdk/bin/termin_python`. В сцену
  добавлены `Bell`, затем `Chime`. При загрузке `on_added` увидел
  записанное 5 вместо начального 3.
* [Жизненный цикл](../../engine/termin-scene/docs/lifecycle.md).
  Воспроизведено различие между [очередью запуска и списками обновления](../../engine/termin-scene/src/tc_scene.c)
  при выключенной сущности. 15 тестов регистрации, переходов, удаления
  и восстановления прошли, а также CTest `termin_render_lifecycle_test`.
  Проверенный [пример с мостом](../../engine/termin-scene/docs/getting-started.md)
  теперь находится рядом с другими примерами. В `Bridge.scene` есть
  ожидаемый UUID меша.
* [Компонент без реализации](../../engine/termin-scene/docs/unknown.md).
  При [временной замене](../../engine/termin-scene/cpp/entity/unknown_component_ops.cpp)
  и восстановлении в памяти сохранены `source_id` и показание часов.
  При отсутствии типа сопоставлены четыре пути записи данных, включая
  [SceneManager.save_scene](../../engine/termin-engine/bindings/scene_manager_bindings.cpp).
  Потеря имени исходного типа воспроизведена в файле, карточка №4117.
  `task docs:build` прошёл, ссылки на 14 страницах Scene разрешаются.

### 2026-12-12 · 03 · Сцена и сущности · `2012b2f16`

* [Содержимое сцены](../../engine/termin-scene/docs/architecture.md) и
  [модель](../../engine/termin-scene/docs/philosophy.md) сверены с
  [ядром](../../engine/termin-scene/src/tc_scene.c) и
  [чтением и записью](../../engine/termin-scene/cpp/tc_scene.cpp).
  Для двух кадров по 16 мс при шаге 10 мс в SDK получены один и два
  фиксированных шага. При нулевом масштабе времени вызовы `update(0)`
  и `late_update(0)` продолжаются.
* [Идентичность](../../engine/termin-scene/docs/handles.md),
  [преобразования](../../engine/termin-scene/docs/transforms.md),
  [владение](../../engine/termin-scene/docs/ownership.md) и
  [ограничения](../../engine/termin-scene/docs/gotchas.md) сверены с
  [пулом](../../engine/termin-scene/src/tc_entity_pool.c) и
  [клонированием](../../engine/termin-scene/cpp/entity/entity.cpp).
  В SDK проверены одинаковые имена, смена порядка, отказ при цикле,
  клонирование, повторное чтение и удаление. Воспроизведены и
  зарегистрированы ошибки кэша при удалении родителя (№4113),
  удаления из чужой сцены (№4114) и частичного переноса при конфликте
  UUID у потомка (№4115).
* [Массивы и архетипы](../../engine/termin-scene/docs/soa.md).
  Функция выборки собрана с заголовками SDK, в обратном порядке
  регистрации столбцов получено 58 Дж. Отдельно воспроизведён
  пропуск `destroy` при [смене архетипа](../../engine/termin-scene/src/tc_entity_pool_soa.c)
  (№4116). Для [расширений](../../engine/termin-scene/docs/extensions.md)
  проверены повторное подключение, запись пустого словаря, освобождение
  и восстановление [через реестр](../../engine/termin-scene/src/tc_scene_extension.c).
* [Интерфейсы](../../engine/termin-scene/docs/api.md) и
  [два примера без окна](../../engine/termin-scene/docs/getting-started.md).
  C11 и Python из SDK дали `2` и `2 False Hinge Door`.
  `task test:python -- engine/termin-scene/tests` прошёл 20 тестов.
  В готовой Linux-сборке CTest прошли девять тестов `termin_scene_*`
  и `termin_bootstrap_scene_extension_lifecycle_test`.
* `task docs:build` собрал пять сайтов. Проверены ссылки и якоря
  на 253 страницах HTML, включая пути в репозиторий. Исправлен путь
  к `graphics/tcplot` в старом плане. Корневой портал ведёт в
  [новое оглавление](../../engine/termin-scene/docs/index.md).

### 2026-12-12 · 03 · Иерархия и преобразования · Образец статьи

[Текст](../../engine/termin-scene/docs/transforms.md) · [Пул](../../engine/termin-scene/src/tc_entity_pool.c) · [C++](../../engine/termin-scene/cpp/geom/general_transform3.cpp) · [Python](../../engine/termin-scene/cpp/bindings/transform_bindings.cpp)

На Linux в установленном SDK проверены численные примеры из обеих таблиц.
После отсоединения полотна от повёрнутой петли `set_parent(None)`
сохранил локальные координаты. Вариант `try_reparent_preserve_world(None)`
сохранил мировые. Для повёрнутого на 45° дочернего объекта под родителем
с масштабом `(2, 1, 1)` второй вызов вернул `False`, родитель и локальная
поза сохранились. При нулевом масштабе по X у родителя установка мировой
позиции дочернего объекта завершилась ожидаемым `RuntimeError`.

Смежные проверки — [мировой кэш](../../engine/termin-scene/tests/test_world_transform_cache.c),
[смена родителя](../../engine/termin-scene/tests/test_general_transform3.cpp)
и [Python API](../../engine/termin-scene/tests/test_general_transform3.py).

### 2026-12-12 · 02 · Дополнительный материал · Пример с камерой

[Урок](../first-camera/index.md) · [Сцена](../first-camera/harbor.py) · [Тест](../../editor/termin-cli/tests/test_first_camera_guide.py) · `aec715b90`

Читателю в первой версии было трудно понять, чему учит опыт. В новой
версии задача сформулирована до первого кадра. При одинаковом `eye`
можно сравнить два значения `target`. На четвёртом шаге видны оба здания
либо дом обрезан слева. Проверены пять шагов в обоих режимах, включая
общую исходную позицию, в широком и узком окне браузера.

На Linux тест проверяет сцены для `x = 0, 4, -4`, поворот, угол обзора
и связь камеры с `Main`. Кадр из команды `termin preview` совпал с
`view-4.png`. Проверка загрузки в плеере без окна не проверяет вывод
на монитор. При съёмке следующих примеров учитывать потерю поверхности
окна в сеансе Wayland, Termin №4075. Для статичных кадров подходит
`termin preview` с явными параметрами камеры и выходным PNG.

### 2026-12-12 · Подготовка · Состав репозитория

Основа сверки — `aec715b90`. В реестре районов 83 пути. Дополнительно
учтён `editor/termin-model-viewer` из состава Python SDK. Каждый из 84
путей встречается в таблице пакетов один раз. Пропуск в
`task ownership` зарегистрирован под №4112. Издательский план включает
корневой портал и четыре специализированных сайта. Внутренние каталоги
с документацией не становятся отдельными сайтами автоматически.

Сверены семь ссылок из №3979 с файлами на `origin/master`. Проверена
успешная сборка Docs в CI на `aec715b90`. Карточка закрыта. Для Scene
и Collision исправлены ссылки на репозиторий и пути редактирования.
Локальная сборка прошла для всех пяти сайтов. Проверены адреса обоих
сайтов, ссылки на монорепозиторий и отсутствие рабочих файлов в поиске.

### 2026-12-12 · 03 · Подготовлен численный опыт

В чистом проекте Linux через `open_authoring_project` и `SceneBuilder`
проверена пара `Hinge/Door` из [статьи о преобразованиях](../../engine/termin-scene/docs/transforms.md).
После сохранения и загрузки `door.transform.local_position()` вернул
`(1, 0, 1)`, а `door.transform.global_position` — `(3, 2, 1)`.
В выводе `termin inspect Door.scene --search Door --details` у дочернего
узла записано `[1, 0, 1]`. Опыт проводился без геометрии и окна.

Контрольные команды из корня репозитория для начала следующего сеанса.

```bash
task test:python -- editor/termin-cli/tests/test_first_camera_guide.py engine/termin-scene/tests/test_general_transform3.py editor/termin-player/tests/test_project_authoring.py
task docs:build
```

Все шесть тестов прошли на Linux. Они проверяют камеру, преобразования
и работу с проектом. Числа из статьи дополнительно сверены в установленном SDK.
