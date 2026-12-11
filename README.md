# Termin

Termin — активно развивающийся 3D-движок и редактор для интерактивных
приложений, игр, робототехники и физического моделирования. Проект объединяет
редактирование сцен, компонентную модель, рендеринг, симуляцию и сборку
приложений в одном workflow.

> [!IMPORTANT]
> Termin находится в активной разработке. API, формат проектов и отдельные
> пользовательские сценарии пока могут меняться без обратной совместимости.
> Основной способ получить Termin — собрать SDK из исходников.

## Что уже есть

- **Нативный редактор сцен:** иерархия сущностей, 3D viewport, инспектор
  свойств, project browser, undo/redo и Play Mode.
- **Сцены и компоненты:** сущности образуют иерархию, а поведение собирается из
  C++- и Python-компонентов.
- **Графика:** материалы, текстуры, PBR-рендеринг, источники света, тени,
  настраиваемые render targets и pipelines.
- **Физика и моделирование:** коллизии, rigid-body dynamics, кинематика,
  навигация и специализированные FEM/QP-модели.
- **Ресурсы:** встроенные ресурсы проекта и импорт GLB/glTF-сцен, мешей,
  материалов и анимаций.
- **Расширение проекта:** Python- и C++-модули с интеграцией в редактор и
  runtime.
- **Сборка приложений:** самостоятельные desktop bundles, Android/Vulkan и
  Quest/OpenXR APK через project build profiles.

## Быстрый запуск

Для сборки из checkout нужны Git, CMake, C/C++ toolchain и системный Python,
запускающий build orchestration. Точный Python runtime и его зависимости
формируются самим SDK из закреплённых версий; первая сборка требует доступ к
сети.

На Linux выполните:

```bash
task build
```

На Windows используйте соответствующий PowerShell-скрипт:

```powershell
task build
```

После сборки можно запустить launcher:

```bash
task run
```

Или сразу открыть готовую физическую сцену:

```bash
./sdk/bin/termin_editor \
  test-projects/desktop-physics-showcase/DesktopPhysicsShowcase.terminproj
```

Нажмите **Play** на панели редактора или клавишу **F5**. Тела начнут падать,
сталкиваться с ареной и отбрасывать тени. Повторный переход из Play Mode
возвращает сцену к сохранённому состоянию.

Подробный маршрут от сборки до собственного проекта находится в
[первых шагах](docs/getting-started.md).

Для работы с Termin из Codex доступен [плагин для агентов](plugins/termin/README.md).
Он помогает генерировать и проверять сцены, подключаться к редактору нужного
проекта и проверять игру в Play.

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

`termin` — общая командная точка входа SDK. Из корня checkout временно добавьте
её в текущий shell, затем создайте проект:

```bash
export PATH="$PWD/sdk/bin:$PATH"
mkdir MyTerminProject
cd MyTerminProject
termin init
termin editor .
```

Команда `termin init` создаёт минимальный проект с готовой сценой: камерой,
освещением, плоскостью и кубом. Существующие project-owned файлы она не
перезаписывает.

Для сборки сцены из кода начните с `termin inspect` в каталоге проекта.
Команда `termin inspect --assets mesh` покажет доступные меши,
а `termin inspect --component MeshRenderer` — поля и зависимости компонента.
В [плагине для агентов](plugins/termin/README.md) есть генератор сцены с
префабами, проверкой и двумя ракурсами для просмотра.

## Документация

- [GitHub Pages](https://mirmik.github.io/termin/) — собранный пользовательский
  и инженерный портал.
- [Первые шаги](docs/getting-started.md) — собрать SDK, посмотреть showcase и
  создать первый проект.
- [Генерация сцен, префабов и ресурсов](docs/scene-generation.md) — API и примеры
  сборки уровня из кода, создания префабов и размещения их экземпляров.
- [Документация Termin](docs/index.md) — пользовательские и инженерные маршруты
  чтения.
- [Районы Termin](docs/districts/index.md) — ownership, направление
  зависимостей и самостоятельные guides Core и Graphics.
- [Termin CLI](editor/termin-app/docs/termin-cli.md) — команды проекта, build profiles
  и запуск собранного приложения.
- [Система сборки](docs/build-system.md) — профили SDK, toolchain и устройство
  артефактов.
- [Карта модулей](docs/modules.md) — границы подсистем монорепозитория.
- [Тестовые проекты](test-projects/README.md) — законченные сцены для desktop,
  Android и Quest/OpenXR.

## Разработка Termin

Полная сборка и тесты запускаются через единые точки входа:

The root `Taskfile.yml` is the sole public command interface. Scripts under
`scripts/` are implementation details and should be reached through `task`:

```bash
task build
task test
task docs:build
```

Pass task-specific options after `--`, for example `task build -- --no-wheels`.

Python редактора и bundled-библиотеки исполняются через
`sdk/bin/termin_python`. Для тестового source overlay используется
`task test:python:setup`; root virtual environment проекту не требуется.

## Лицензия

Termin распространяется на условиях [Apache License 2.0](LICENSE).
