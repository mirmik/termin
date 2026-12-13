# Карта документации Termin

[Образец статьи](../../engine/termin-scene/docs/transforms.md) · [Редакционные правила](../writing-guide.md) · [Журнал](progress.md)

Основу документации составляет описание движка. Оглавление повторяет
его понятийную структуру. Если читатель знает слово «сцена», он найдёт
рядом с ним сущности, иерархию, компоненты и время их жизни. Если он знает
имя метода, поиск приведёт к точному описанию операции и её ограничений.

У каждой подсистемы есть обзор, статьи об отдельных механизмах и справочные
сведения. Обзор объясняет место подсистемы в Termin. Статья связывает
понятия между собой. Справочник фиксирует детали, к которым возвращаются
по ходу работы. На небольшой странице эти части могут соседствовать.

## Раздел о сцене

- **Сцена и её содержимое.** Что принадлежит сцене, как устроен пул
  сущностей, какие данные общие для всей сцены.
- **Идентичность сущности.** Имя, путь в иерархии, UUID, идентификатор
  в пуле и срок действия дескриптора. Последствия удаления и загрузки.
- **[Иерархия и пространственные преобразования](../../engine/termin-scene/docs/transforms.md).**
  Локальные данные, композиция, мировая ориентация, форма объекта,
  смена родителя и пересчёт кэша.
- **Компоненты.** Регистрация типа, привязка к сущности, участие
  в обновлении, отключение и уничтожение.
- **Расширения сцены.** Состояние, общее для нескольких сущностей,
  его создание, сохранение и освобождение.
- **Интерфейсы.** Таблицы типов и операций. Различия между C, C++ и Python,
  ошибки, владение и ссылки на реализацию.

Это соседние статьи. Разобраться в смене родителя можно, открыв сразу
раздел о преобразованиях. Пример с дверью в нём занимает одну таблицу.

## Предметное оглавление

Номера связывают темы с [журналом](progress.md) и реестром пакетов внизу.
Они сохраняются при перестановке статей и не задают порядка чтения.
Последний столбец предназначен для авторов. В нём собраны источники
и действующие примеры для сверки фактов.

### Модель сцены и исполнение

| № | Раздел | Содержание | Материалы для сверки |
| --- | --- | --- | --- |
| 03 | Сцена и сущности | Состав сцены, идентичность, владение, иерархия и преобразования. Состояние в памяти и в файле. | [Пул](../../engine/termin-scene/src/tc_entity_pool.c), [дескрипторы](../../engine/termin-scene/docs/handles.md), [тесты трансформаций](../../engine/termin-scene/tests/test_general_transform3.py) |
| 06 | Компоненты и модули | Регистрация типов и зависимостей, жизненный цикл компонента, загрузка кода проекта, точки расширения. | [Модули](../../engine/termin-modules/docs/index.md), [жизненный цикл](../../editor/termin-project-modules/tests/test_runtime_lifecycle.py) |
| 07 | Мир и управление сценами | Создание, активация, переходы, сохранение неактивных сцен и завершение работы. | [Жизненный цикл сцены](../../engine/termin-scene/docs/lifecycle.md), [две комнаты](../../test-projects/world-controller-scene-cycle/README.md) |
| 20 | Базовые типы и инфраструктура | Геометрия, события, инспекция, метаданные полей и сериализация. Границы C, C++ и Python. | [Core](../districts/core/index.md), [инспекция](../../core/termin-inspect/tests/), [биндинги](../../engine/termin-scene/cpp/bindings/transform_bindings.cpp) |

### Ресурсы и состав объектов

| № | Раздел | Содержание | Материалы для сверки |
| --- | --- | --- | --- |
| 09 | Ресурсы и импорт | Идентичность ресурса, обнаружение, загрузка, ссылки, время жизни и повторный импорт. Данные GLB, меши и изображения. | [Контракты ресурсов](../../engine/termin-assets/tests/test_asset_contracts.py), [просмотрщик](../../editor/termin-model-viewer/tests/test_model_viewer.py) |
| 05 | Префабы и экземпляры | Документ префаба, связь с источником, переопределения полей, идентичность экземпляров и повторная генерация. | [Экземпляры](../../engine/termin-prefab/tests/test_prefab_instantiator.cpp), [рецепты сцен](../../editor/termin-scene-recipe/tests/test_cli.py) |
| 10 | Анимация | Клип, дорожка, интерполяция, выбор узла, скелет и воспроизведение. Покадровая анимация спрайтов. | [Адресация узлов](../../engine/termin-components/termin-components-animation/tests/test_animation_player_node_targets.py), [Sprite Flipbook](../../test-projects/sprite-flipbook/README.md) |
| 13 | Процедурная геометрия | Представление и вычисление CSG, воксельная сетка, генерация и размещение растительности. | [CSG](../../engine/termin-csg/tests/test_csg_python.py), [воксели](../../engine/termin-voxels/tests/test_voxel_grid_resource_model.py), [растительность](../../examples/foliage-assets/README.md) |

### Изображение и взаимодействие

| № | Раздел | Содержание | Материалы для сверки |
| --- | --- | --- | --- |
| 02 | Камера и область вывода | Система координат, проекция, поле зрения. Связи камеры, цели рендеринга, области вывода и экрана. Камеры редактора и превью. | [Создание камеры](../../editor/termin-player/termin/player/scene_builder.py), [привязка экрана](../../editor/termin-cli/tests/test_first_camera_guide.py) |
| 11 | Рендеринг | Подготовка кадра, материалы, шейдеры, свет и тени, граф проходов, ресурсы GPU и графические API. | [Graphics](../districts/graphics/index.md), [граф кадра](../../engine/termin-render/tests/framegraph_test.py), [два пути отрисовки](../../test-projects/deferred-prototype-showcase/README.md) |
| 12 | Интерфейс, ввод и звук | Виджеты и экранные слои, маршрутизация событий, фокус, источники звука и воспроизведение. | [Ввод](../../engine/termin-display/tests/test_display_input_router.cpp), [звук](../../engine/termin-audio/tests/test_audio_runtime.cpp), [GUI](../../examples/termin-gui-native-tally/README.md) |
| 17 | Диагностика кадра | Измерения времени, границы кадра, граф проходов, удалённый сбор и ограничения интерпретации данных. | [Сессия профайлера](../../engine/termin-profiler/tests/test_session.cpp), [передача графа](../../engine/termin-framegraph-remote/tests/test_wire_codec.cpp) |

### Физика и пространственные расчёты

| № | Раздел | Содержание | Материалы для сверки |
| --- | --- | --- | --- |
| 14 | Столкновения и динамика | Геометрические запросы, коллайдеры, контакты, свойства тела и шаг симуляции. Связь физического мира со сценой. | [Нормали](../../physics/termin-collision/tests/test_raycast_normals.cpp), [свойства тела](../../engine/termin-components/termin-components-physics/tests/test_rigid_body_mass_properties.py) |
| 15 | Навигация | Построение и хранение навигационной сетки, связь поверхностей, запрос пути и смысл статусов результата. | [Построение](../../physics/termin-navmesh/tests/test_detour_asset_bake.py), [статусы](../../physics/termin-navmesh/tests/test_detour_path_status.cpp) |
| 16 | Расчётные модели и робототехника | Кинематические цепи, обобщённые координаты, ограничения и решатели. Условия применимости моделей и единицы измерения. | [Кинематика](../../test-projects/kinematic-point-tracking/README.md), [динамика](../../test-projects/dynamic-hqp-point-tracking/README.md), [маятник](../../test-projects/fem-double-pendulum/README.md) |

### Проект, инструменты и поставка

| № | Раздел | Содержание | Материалы для сверки |
| --- | --- | --- | --- |
| 01 | Проект и редактор | Структура проекта, настройки, исходные сцены, сеанс редактора, сохранение и границы Play. | [Проект](../../editor/termin-project/tests/test_project_creation.py), [сохранение ссылок](../../editor/termin-app/tests/test_default_scene_roundtrip.py) |
| 04 | Автоматизация | CLI, выбор проекта и сеанса, чтение файлов и доступ к открытому редактору. Форматы ответа, побочные эффекты и ошибки. | [Инспекция файлов](../../editor/termin-cli/tests/test_termin_inspect.py), [плагин](../../plugins/termin/README.md), [MCP](../../editor/termin-app/docs/editor-mcp.md) |
| 08 | Сборка приложения и исполнение | Исходный проект, пакет приложения, включение ресурсов и модулей, граница плеера и встраиваемой библиотеки. | [Упаковка](../../editor/termin-project-build/tests/test_desktop_runtime_package_export.py), [загрузка пакета](../../engine/termin-runtime/tests/test_runtime_package_loader.cpp) |
| 18 | Платформы | Графические поверхности, жизненный цикл приложения, ввод, состав поставки и аппаратные ограничения. | [Android](../../test-projects/android-render-showcase/README.md), [Quest](../../test-projects/quest-openxr-showcase/README.md), [Web](../web-runtime-browser-gate.md) |
| 19 | SDK и встраивание | Профили, состав установки, зависимости приложений, интеграция через CMake, Python, C# и WPF. | [Core SDK](../../tests/installed-core-consumers/), [Graphics SDK](../../tests/installed-graphics-consumers/), [C#](../../termin-csharp/docs/index.md) |

## Примеры и практические материалы

[Первые шаги](../getting-started.md), [интерактивный пример с маяком](../first-camera/index.md)
и [рецепты генерации сцен](../scene-generation.md) сохраняют самостоятельные
точки входа. На них ссылаются соответствующие предметные статьи. Урок
с маяком показывает действие двух параметров камеры. Его наличие само
по себе не закрывает описание камеры, проекции и области вывода.

## Полнота описания

Для каждого пакета важны его назначение, публичный интерфейс и границы
ответственности. Внутреннему пакету иногда достаточно абзаца в описании
подсистемы. Для операций с разными правилами владения и обработки ошибок
оправдан отдельный справочник. Ссылки на проверенные статьи фиксируются
в журнале.

В таблице указаны имена каталогов внутри района. Для `termin-components-*`
есть дополнительный уровень `engine/termin-components/`. Номер указывает,
с каким разделом связана основная ответственность пакета. Новые пакеты сверяйте по
[районам](../../build-system/districts.json),
[составу Python SDK](../../build-system/packages.json) и
[дополнительным модулям](../../build-system/modules.json).

| Район | Тема | Пакеты |
| --- | --- | --- |
| Core | 04 | `termin-mcp` |
| Core | 19, 20 | `termin-base`, `termin-dispatch`, `termin-inspect`, `termin-nanobind-sdk`, `termin-python-host`, `termin-build-tools` |
| Graphics | 09 | `termin-image`, `termin-mesh`, `termin-glb-native`, `termin-glb` |
| Graphics | 10 | `termin-tween`, `termin-skeleton`, `termin-animation` |
| Graphics | 11 | `termin-graphics`, `termin-visual-scene`, `termin-materials`, `termin-shader-runtime`, `termin-render-core`, `termin-window` |
| Graphics | 12, 19 | `termin-gui-native`, `termin-nodegraph`, `tcplot`, `tcplot-gui-native` |
| Graphics | 17 | `termin-graphics-mcp` |
| Physics | 14 | `termin-collision`, `termin-physics`, `termin-physics-world` |
| Physics | 15 | `termin-navmesh` |
| Physics | 16 | `termin-qopt`, `termin-pga`, `termin-physics-fem`, `termin-physics-qopt`, `termin-physics-world-qopt`, `termin-physics-world-mujoco`, `termin-robotics` |
| Engine | 02, 03 | `termin-scene`, `termin-display`, `termin-components-render` |
| Engine | 05, 06 | `termin-prefab`, `termin-modules`, `termin-input`, `termin-stdlib` |
| Engine | 07, 08 | `termin-bootstrap`, `termin-engine`, `termin-runtime` |
| Engine | 09, 10 | `termin-assets`, `termin-default-assets`, `termin-components-mesh`, `termin-components-animation`, `termin-components-skeleton`, `termin-components-tween` |
| Engine | 11, 12 | `termin-lighting`, `termin-render`, `termin-render-passes`, `termin-components-ui`, `termin-audio` |
| Engine | 13 | `termin-csg`, `termin-voxels`, `termin-components-voxels`, `termin-components-foliage` |
| Engine | 14, 16 | `termin-components-collision`, `termin-components-physics`, `termin-components-kinematic`, `termin-components-physics-fem`, `termin-components-physics-fem-ui` |
| Engine | 17 | `termin-profiler`, `termin-profiler-remote`, `termin-frame-profiler`, `termin-framegraph-remote`, `termin-framegraph-remote-client`, `termin-framegraph-remote-target` |
| Editor | 01, 04 | `termin-app`, `termin-project`, `termin-player`, `termin-cli` |
| Editor | 05, 06, 08 | `termin-scene-recipe`, `termin-project-modules`, `termin-project-build` |
| Editor | 09 | `termin-glb-adapters`, `termin-model-viewer` |
| Platform | 18 | `termin-android`, `termin-openxr`, `termin-web-core` |

## Куда ведут ссылки

Корневой портал описывает движок в целом и связи между библиотеками.
Четыре действующих сайта посвящены [редактору](../../editor/termin-app/docs/index.md),
[сценам](../../engine/termin-scene/docs/index.md),
[коллизиям](../../physics/termin-collision/docs/index.md) и
[модулям](../../engine/termin-modules/docs/index.md).
При переносе материала сначала найдите страницу, которая уже отвечает
на вопрос. Сверьте её с кодом и сохраните входящие ссылки.

На [карте районов](../districts/index.md) доступны путеводители
[Core](../districts/core/index.md), [Graphics](../districts/graphics/index.md),
[Physics](../districts/physics/index.md), [Engine](../districts/engine/index.md),
[Editor](../districts/editor/index.md) и [Platform](../districts/platform/index.md).
В каждом есть граница ответственности, пример взаимодействия с соседним
районом, ограничения и способ проверки. [Указатель по назначению](../modules.md)
связывает пакет с исходниками, районом, [графом зависимостей](../library-dependencies.md)
и предметными статьями. Его [проверка](../../scripts/tests/test_package_reference.py)
входит в набор тестов инструментов сборки. У шести районов сейчас три
[профиля SDK](../../build-system/sdk-profiles.json) — `full`, `core` и `graphics`.

Отдельно проверьте сквозные части. В 04 входят команды [плагина](../../plugins/termin/README.md)
и выбор проекта. В 08 — граница [плеера и встраиваемой библиотеки](../architecture/2026-07-15-player-and-runtime-boundary.md).
В 11 и 19 — [графический пример](../../examples/graphics-showcase/README.md)
и [биндинги C#](../../termin-csharp/docs/index.md). В 20 — корневые
[задачи сборки](../../Taskfile.yml), [профили тестов](../../build-system/test-suites.json)
и [публикация](../../build-system/docs-publication.json).
Для сторонних зависимостей описывайте интеграцию с Termin.
