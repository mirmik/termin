# Termin

Termin — трёхмерный движок и редактор для игр, интерактивных приложений,
робототехники и физического моделирования. Сцены можно собирать в редакторе
и из кода. Одна и та же сцена может работать в игре, в расчёте без окна
и в приложении, которое встраивает движок.

[Документация](docs.md) · [Первые шаги](docs/getting-started.md) ·
[Команды SDK](editor/termin-app/docs/termin-cli.md) ·
[Команды сборки](docs/building/tasks.md)

[Поиск по пяти книгам](docs/documentation-system.md#docs-search) из корня проекта
работает без сборки. Попробуйте `task docs:search -- MeshRenderer`.
В [онлайн-справочнике](https://mirmik.github.io/termin/) нажмите `/`.

[![Надпись Termin из 43 деталей одной сцены](docs/port/type.png)](docs/port/index.md)

> [!IMPORTANT]
> Проект в активной разработке. API и форматы данных ещё могут
> меняться без обратной совместимости. Основной способ получить
> Termin — собрать SDK из исходников.

## Что уже есть

- [Сцены](engine/termin-scene/docs/index.md) с иерархией сущностей,
  компонентами и [модулями на C++ и Python](engine/termin-modules/docs/index.md).
- [Редактор](editor/termin-app/docs/index.md) с инспектором,
  историей действий, браузером проекта и запуском игры.
- [Импорт GLB](docs/assets/glb.md), [префабы](docs/assets/prefabs.md),
  [процедурная геометрия](docs/geometry/solids.md) и
  [анимация](docs/animation/player.md).
- [Графика](docs/render/frame.md) с настраиваемыми проходами,
  материалами, освещением и тенями. [Интерфейс](docs/interface/document.md)
  работает и в самостоятельной программе.
- [Столкновения](physics/termin-collision/docs/index.md),
  [динамика твёрдых тел](docs/physics/step.md),
  [навигация](docs/navigation/bake.md), [управление механизмами](docs/models/tracking.md)
  и [конечные элементы](docs/models/finite-elements.md).
- [Сборка приложений](editor/termin-app/docs/build-profiles.md)
  для настольных систем, Android и Quest. Для браузера есть
  [упаковка сцены с плеером](docs/platform/web-package.md).

## Быстрый запуск

Для [сборки SDK](docs/build-system.md) нужны Go Task 3, Git, CMake,
компиляторы C и C++, системный Python 3 и
[библиотеки для выбранной ОС](docs/building/tools.md). Первая сборка
загружает инструменты и зависимости из сети.

Из корня репозитория в Linux и Windows выполните

```bash
task build
```

В каталоге `sdk/bin` появятся редактор и плеер, собственный Python
и программа выбора проектов `termin_launcher`. На Linux её также можно
вызвать командой `task run`.

Чтобы сразу увидеть работу движка, откройте арену с падающими телами.

```bash
./sdk/bin/termin_editor test-projects/desktop-physics-showcase/DesktopPhysicsShowcase.terminproj
```

**Play** или **F5** запускает симуляцию в игровой копии.
**Stop** возвращает редактор к исходному документу, включая
несохранённые правки. Снимки обеих камер есть в
[первых шагах](docs/getting-started.md).

В [плагине для агентов](plugins/termin/README.md) есть инструменты
генерации и проверки сцен, подключения к редактору выбранного проекта
и управления игрой в Play.

## Игра в браузере

В «Чёрном ящике» вы управляете спасательным батискафом. Подцепите
бортовой самописец, протащите его на тросе через пролом и опустите на приёмную
площадку. У аппарата и груза есть масса и инерция, а зацепившийся за переборку
ящик придётся снимать обратным ходом.

На Linux соберите веб-примеры командой `task build:web -- --setup` и откройте
`build/web-core/bin/Termin-Salvage.html` в Chromium. Всё для игры находится
в одном файле. Рядом лежит `Termin-Bathyscaphe.html` — короткая игра на память
со световыми позывными. [Подробнее о Termin Web](docs/web-runtime-browser-gate.md).

## Новый проект

Команда `termin init` создаёт проект в текущем каталоге.
В Bash можно добавить программы SDK в путь поиска до конца сеанса.
Первая команда выполняется из корня репозитория.

```bash
export PATH="$PWD/sdk/bin:$PATH"
mkdir MyTerminProject
cd MyTerminProject
termin init
termin editor .
```

В новой сцене есть камера, свет, плоскость и куб.
`termin inspect scene.scene --search Cube` покажет его координаты,
`termin inspect --assets mesh` — доступные меши,
`termin inspect --component MeshRenderer` — поля и зависимости
компонента. Работу с несохранёнными изменениями описывает
[MCP редактора](editor/termin-app/docs/editor-mcp.md).

## Документация

- [Портал](https://mirmik.github.io/termin/) и [оглавление в репозитории](docs.md).
- [Сборка сцен, префабов и ресурсов из кода](docs/scene-generation.md).
- [Шесть районов Termin](docs/districts/index.md), [пакеты по назначению](docs/modules.md)
  и [связи библиотек](docs/library-dependencies.md).
- [Встраивание в C++](docs/embedding/cmake.md), [Python SDK](docs/embedding/python.md)
  и [приложения на C#](docs/embedding/csharp.md).
- [Тестовые проекты](test-projects/README.md) с готовыми сценами и инструкциями.

На Linux `task docs:build` собирает все пять книг. Можно сразу открыть
`_site/index.html`. Задача `task docs:offline` добавляет к статьям
[упомянутые в них исходники](docs/documentation-system.md) и упаковывает
всё в `build/termin-handbook/Termin.zip`.

## Разработка Termin

Все [команды проекта](docs/building/tasks.md) вызываются через корневой
`Taskfile.yml`. Сценарии в `scripts/` обслуживают эти задачи.

```bash
task build
task test
task docs:build
```

Параметры задачи передаются после `--`. Например, `task build -- --dry-run`
покажет [план и каталоги сборки](docs/building/plan.md).

В редакторе и `sdk/bin/termin_python` используется один и тот же Python
из SDK. Для проверки [исходников из рабочего дерева](docs/building/overlay.md)
есть `task test:python:setup` и `task run:python`.

## Лицензия

Termin распространяется на условиях [Apache License 2.0](LICENSE).
