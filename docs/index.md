# Termin: город сложных машин

<div class="termin-kicker">Engine / editor / simulation</div>

<div class="termin-lead" markdown>
Termin — 3D-движок и нативный редактор для интерактивных приложений, игр,
робототехники и физического моделирования. Внутри — сцены, рендеринг,
симуляция, Python, C++ и достаточно движущихся частей, чтобы сухая
документация стала ещё одной разновидностью производственной аварии.
</div>

Проект активно развивается и пока ориентирован на сборку из исходников. Если
вы здесь впервые, начните с [первых шагов](getting-started.md): там есть готовая
физическая сцена и маршрут создания собственного проекта. Если вы меняете сам
движок, сначала посмотрите [карту районов](districts/index.md) — она объясняет,
кто чем владеет и почему ближайший каталог не всегда является законным местом
для нового кода.

## Что здесь можно делать

### Создавать сцены

В [сцене](https://mirmik.github.io/termin/termin-scene/) есть два порядка, которые особенно легко
перепутать. [Дерево](https://mirmik.github.io/termin/termin-scene/architecture/) определяет, как вместе
движутся связанные объекты. Очерёдность обновления задают
[компоненты](https://mirmik.github.io/termin/termin-scene/lifecycle/). При [смене родителя](https://mirmik.github.io/termin/termin-scene/transforms/)
можно сохранить локальные координаты или положение и форму в мире.

### Настраивать графику

[Модель GLB](assets/glb.md) может дать сцене целое дерево объектов,
а вместе с ним — [меши](assets/meshes.md), [текстуры](assets/textures.md),
скелеты и клипы. [Ссылки на ресурсы](assets/index.md) связывают
их с исходными файлами при [повторном импорте](assets/import.md).

### Собирать поведение из компонентов

В документе сцены записаны [имена типов и значения полей](https://mirmik.github.io/termin/termin-scene/components/).
Код может находиться в самом SDK или [модуле проекта](https://mirmik.github.io/termin/termin-modules/).
При [перезагрузке модуля](https://mirmik.github.io/termin/termin-modules/callbacks/) движок сохраняет
состояние открытых объектов на время замены их реализации.

### Переходить из комнаты в комнату

Для одного уровня могут существовать [оригинал и игровая копия](engine/scene-manager.md).
При [переходе в другую комнату](engine/world.md) первая остаётся в памяти.
Момент перехода определяет [цикл приложения](engine/loop.md).

### Запускать симуляции

[Форма объекта](physics/collider.md) позволяет выбрать его лучом.
[Тело](physics/body.md) отвечает на толчок, а [мир](physics/scene.md)
связывает его движение с остальной сценой. На примере свободного падения
можно сравнить [два способа расчёта движения](physics/backend.md).

Чтобы управлять [механизмом](models/frames.md), полезно понять,
что может [один шарнир](models/priority.md) и как из отдельных задач
получается [движение всей руки](models/tracking.md).

### Находить дорогу

[Геометрия прохода](navigation/bake.md) зависит от размеров агента.
Две половины [подъёмного моста](navigation/drawbridge.md) показывают,
как меняется [результат поиска пути](navigation/path.md), если под ногами
повернуть целую площадку.

### Выпускать приложения

Build profiles описывают entry scene, ресурсы, runtime backend и target.
Pipeline формирует desktop products, Android/Vulkan APK и Quest/OpenXR APK.

## Районы

<div class="termin-card-grid" markdown>

<div class="termin-card termin-card--core" markdown>

### [Core: нулевой этаж](districts/core/index.md)

Значения, dispatch, inspect, Python 3.14t, nanobind и installed SDK contract.
Здесь верхние домены получают фундамент и не получают права протащить вниз
собственную мебель.

</div>

<div class="termin-card termin-card--graphics" markdown>

### [Graphics: машинное отделение](districts/graphics/index.md)

Изображения, меши, GPU, шейдеры, render core, окна, retained UI, visual scene,
nodegraph и plotting — законченная графическая closure без Engine и Editor.

</div>

<div class="termin-card" markdown>

### [Карта всего города](districts/index.md)

Core, Graphics, Physics, Engine, Editor и Platform; направление зависимостей,
SDK profiles и честный статус ещё незамкнутых границ.

</div>

</div>

## Куда идти с конкретной задачей

| Задача | Документ |
|---|---|
| Увидеть Termin в работе | [Первые шаги](getting-started.md) |
| Сравнить прямой и отложенный рендеринг | [Тень появляется раньше куба](render/deferred.md) |
| Выяснить, куда попадает точка и что видит камера | [Проекция и луч](render/projection.md) · [Поле зрения в числах](render/field-of-view.md) |
| Связать камеру, цель рендеринга и экран | [От камеры до экрана](render/viewports.md) |
| Задать положение и поворот игровой камеры в коде | [Куда пропал маяк?](first-camera/index.md) |
| Собрать из кода уровень, префаб или ресурс проекта | [Генерация сцен, префабов и ресурсов](scene-generation.md) |
| Собрать только нижний SDK | [Core: первый спуск](districts/core/getting-started.md) |
| Запустить графический showcase | [Graphics: первый кадр](districts/graphics/getting-started.md) |
| Понять команды проекта | [Termin CLI](https://github.com/mirmik/termin/blob/master/editor/termin-app/docs/termin-cli.md) |
| Собрать полный SDK | [Система сборки](build-system.md) |
| Найти владельца пакета | [Карта районов](districts/index.md) |
| Изменять код движка | [Карта модулей](modules.md) и [smoke-проверки](smoke-checks.md) |

## Пользовательская документация

- [Первые шаги](getting-started.md) — сборка SDK, showcase, новый проект и
  первый запуск сцены.
- [Termin CLI](https://github.com/mirmik/termin/blob/master/editor/termin-app/docs/termin-cli.md)
  — `init`, `editor`, `play`, build profiles и packaged runtime.
- [Тестовые проекты](https://github.com/mirmik/termin/tree/master/test-projects)
  — editor-openable примеры для desktop, Android, Quest/OpenXR, physics,
  кинематики и FEM.

## Разработка Termin

- [Система документации](documentation-system.md) — где живут district,
  module, user и architecture documents.
- [Система сборки](build-system.md) — SDK stages, profiles и Python runtime.
- [Smoke-проверки](smoke-checks.md) — поддерживаемые проверки editor и runtime.
- [Linting и статический анализ](linting.md), [C++ Style Guide](cpp-style.md) и
  [Python Linting](python-linting.md).
- [Карта модулей](modules.md) и
  [граф зависимостей библиотек](library-dependencies.md).
- [Документация доски](taskboard-tool.md) и
  [правила ведения карточек](taskboard-guidelines.md).

## Архитектура и следы расследований

Эти материалы нужны при изменении самого двигателя. Для первого запуска их
читать не требуется; для архитектурного refactor — требуется раньше, чем
появится третий почти одинаковый manager.

- [Архитектурные заметки](architecture/index.md) — cross-module contracts и
  принятые решения.
- [Планы и миграции](plans/index.md) — текущие и исторические планы.
- [Architecture Council](architecture-council/index.md) — протоколы спорных
  системных границ.
- [Анализы и аудиты](https://github.com/mirmik/termin/tree/master/docs/analysis)
  — техническое состояние отдельных подсистем.
- [Каталог встроенных шейдеров](builtin-shader-catalog.md),
  [render phase semantics](render-phase-semantics.md) и
  [GPU pipeline layout](gpu-pipeline-layout.md).

!!! warning "Активная разработка"

    API, formats и отдельные workflows могут меняться без compatibility
    layer. Документация описывает текущий checkout и обязана падать вместе с
    устаревшим контрактом, а не сопровождать его ещё десять лет из вежливости.
