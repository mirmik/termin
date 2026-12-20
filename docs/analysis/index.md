# Разборы и измерения

У профиля одного кадра есть преимущество перед общими разговорами
о быстродействии. Можно спросить, осталась ли на месте камера, те же
ли попали в кадр объекты и совпали ли их номера в буфере выбора.
И только после этого смотреть, сколько времени сэкономили.

Здесь собраны отчёты за 2026 год. Даты в таблицах относятся к записям,
результаты — к описанным в них сборкам, устройствам и сценам. Каждую
запись сопровождает ссылка на близкую тему в справочнике. Так можно
проверить, сохранился ли сегодня тот же путь от вызова до результата.

## Загрузка и работа ColdRelay и ColdRelayShift

При проверке освещения понадобились меши и материалы миссии. Опыт
с одновременным чтением из двух потоков уточняет
[план фоновой загрузки сцены](../architecture/2026-12-14-scene-loading.md).

| Дата | Запись | В справочнике |
| --- | --- | --- |
| 19.12 | [Подёргивания камеры в Player на Wayland](2026-12-19-player-frame-pacing.md) | [Цикл движка](../engine/loop.md) |
| 15.12 | [Загрузка ColdRelay после фоновой подготовки атласов, границ мешей и HUD](2026-12-15-cold-relay-loading.md) | [Выбор ресурсов для запроса](../engine/world.md#scene-resource-policy) |
| 15.12 | [Сколько стоит объявить материал и обновить его в кадре](2026-12-15-material-cost.md) | [Версии материалов](../canonical-c-layer-resource-storage.md#material-versions) |
| 14.12 | [Почему при входе в ColdRelay пропадает окно](2026-12-14-cold-relay-first-frames.md) | [Поставщик и предзагрузка](../engine/world.md#native-preload) |
| 14.12 | [Что нужно знать об объекте, кроме его дескриптора](2026-12-14-pool-ownership.md) | [Владение ресурсами и версиями](../canonical-c-layer-resource-storage.md) |
| 14.12 | [Что делают MainMenu и частная ColdRelay до активации](2026-12-14-cold-relay-callbacks.md) | [Открытые сцены и файлы](../engine/scene-manager.md) |
| 14.12 | [Две сцены и один список экземпляров](2026-12-14-parallel-scenes.md) | [Реестр типов](../core/registry.md) |
| 14.12 | [Что загружают ColdRelay и ColdRelayShift при проверке освещения](2026-12-14-cold-relay-assets.md) | [Владение ресурсами и версиями](../canonical-c-layer-resource-storage.md) |

## Один кадр CargoTerminal

7 октября один и тот же проект послужил материалом для нескольких
разных исследований. При проверке отсечения невидимых объектов
сохранили [два изображения](2026-10-07-cargo-frustum-culling.md)
и соответствующие им буферы выбора. В опыте со скелетами сравнивали
ещё и переданные матрицы костей. Числа из этих опытов нельзя просто
сложить. Часть затрат измерялась на одних и тех же участках кадра.

| Дата | Запись | В справочнике |
| --- | --- | --- |
| 07.10 | [Где тратится время при сборе RenderItem](2026-10-07-render-item-collection-review.md) | [От компонента до команды рисования](../render/items.md) |
| 07.10 | [Отсечение по объёму камеры](2026-10-07-cargo-frustum-culling.md) | [Границы видимости и объединение мешей](../render/visibility.md) |
| 07.10 | [Перечисление зависимостей материала до сбора элементов](2026-10-07-material-dependency-enumeration.md) | [Материал и его фазы](../render/materials.md) |
| 07.10 | [Границы деформируемого меша и цена объединения неподвижных](2026-10-07-skinned-bounds-and-static-batching.md) | [Границы видимости и объединение мешей](../render/visibility.md) |
| 07.10 | [Повторная подготовка данных скелета](2026-10-07-skinning-collection.md) | [Скелет, поза и матрицы](../animation/skeleton.md) |

## Девять серий исправлений Graphics

Проверка графического слоя от 6 сентября разошлась по нескольким
самостоятельным отчётам. Удобно читать их по номерам серий.
Если вопрос касается, например, чтения глубины, у него есть и
общая часть о доступности памяти для CPU, и отдельная проверка
состояния источника.

| Дата | Запись | В справочнике |
| --- | --- | --- |
| 06.09 | [Обзор состояния графического слоя](2026-09-06-termin-graphics-production-audit.md) | [Восемнадцать пакетов Graphics](../districts/graphics/toolbox.md) |
| 06.09 | [1. Проверка Vulkan, текстуры, SPIR-V и пулы](2026-09-06-graphics-repair-pass-1.md) | [Компиляция для устройства](../render/artifacts.md) |
| 06.09 | [2. Барьеры при передаче буферов и чтении текстур](2026-09-06-graphics-repair-pass-2.md) | [Устройство, контекст и команды GPU](../render/devices.md) |
| 06.09 | [3. Когда результат на GPU доступен процессору](2026-09-06-graphics-repair-pass-3.md) | [От текстуры до PNG](../diagnostics/screenshot.md) |
| 06.09 | [4. Версии Vulkan и SPIR-V, возможности устройства](2026-09-06-graphics-repair-pass-4.md) | [Устройство, контекст и команды GPU](../render/devices.md) |
| 06.09 | [5. Повторное использование семафоров при показе](2026-09-06-graphics-repair-pass-5.md) | [Окно и показ изображения](../render/windows.md) |
| 06.09 | [6. Базовое и динамическое смещения буфера, маска записи цвета](2026-09-06-graphics-repair-pass-6.md) | [Как данные попадают в шейдер](../gpu-pipeline-layout.md) |
| 06.09 | [7. Очистка прямоугольника и представления текстур](2026-09-06-graphics-repair-pass-7.md) | [От камеры до экрана](../render/viewports.md) |
| 06.09 | [8. Упакованные данные OpenGL, MSAA и заимствованные объекты](2026-09-06-graphics-repair-pass-8.md) | [Устройство, контекст и команды GPU](../render/devices.md) |
| 06.09 | [9. Чтение глубины, копирование и общие тестовые данные](2026-09-06-graphics-repair-pass-9.md) | [Что видит отладчик графа](../diagnostics/graph.md) |

## Проходы, материалы и шейдеры

| Дата | Запись | В справочнике |
| --- | --- | --- |
| 20.12 | [Когда Player готов к снимку](2026-12-20-player-capture.md) | [Что видит отладчик графа](../diagnostics/graph.md) |
| 23.05 | [Состояние поддержки OpenGL в tgfx2](2026-05-23-tgfx2-opengl-backend-support.md) | [Устройство, контекст и команды GPU](../render/devices.md) |
| 12.06 | [Заданные в коде номера привязок](2026-06-12-hardcoded-bindings-audit.md) | [Как данные попадают в шейдер](../gpu-pipeline-layout.md) |
| 12.06 | [Связывание ресурсов Slang по именам](2026-06-12-slang-shader-bind-by-name-review.md) | [Что описывает файл .shader](../render/shaders.md) |
| 15.06 | [Кто выбирает места ресурсов при компиляции](2026-06-15-shaderc-placement-policy.md) | [Компиляция для устройства](../render/artifacts.md) |
| 21.06 | [Различия между D3D11 и Vulkan](2026-06-21-d3d11-vulkan-abstraction-gap.md) | [Что нужно устройству от шейдера](../districts/graphics/shaders-and-backends.md) |
| 21.06 | [Границы ответственности termin-graphics](2026-06-21-termin-graphics-architecture-review.md) | [Где кончается Graphics](../districts/graphics/boundaries.md) |
| 28.06 | [Что должно попасть в описание раскладки](2026-06-28-shader-resource-layout-boundaries.md) | [Что лежит по смещению 10256](../render/layout.md) |
| 02.07 | [Проверка реализации D3D11](2026-07-02-d3d11-backend-inspection.md) | [Устройство, контекст и команды GPU](../render/devices.md) |
| 02.07 | [Задача об определении области ресурса в shaderc](../tickets/2026-07-02-remove-shaderc-abi-scope-inference.md) | [Как данные попадают в шейдер](../gpu-pipeline-layout.md) |
| 04.07 | [Выбор прохода по фазе](2026-07-04-phase-routing-contract-review.md) | [Метка фазы и выбор программы](../render-phase-semantics.md) |
| 18.07 | [Затраты на подготовку и исполнение кадра](2026-07-18-render-performance-audit.md) | [Из чего складывается кадр](../render/frame.md) |
| 28.07 | [Готовность к отложенному освещению](2026-07-28-deferred-rendering-readiness.md) | [Тень появляется раньше куба](../render/deferred.md) |
| 02.08 | [Первая сверка встроенного Slang с WGSL](2026-08-02-builtin-slang-wgsl-audit.md) | [Встроенные программы движка](../builtin-shader-catalog.md) |
| 07.08 | [Какая часть рендеринга не требует сцены](2026-08-07-scene-neutral-render-core.md) | [Что получает рисовальщик](../districts/graphics/rendering.md) |
| 18.09 | [Дрожание камеры в редакторе при выводе через XWayland](2026-09-18-vulkan-camera-jitter.md) | [После 255 снова ноль](../diagnostics/order.md) |

## Устройства и удалённые измерения

В разборе артефактов Quest 2 отмечена граница доказанного. Подобранный
барьер убирал видимые квадраты на проверенной гарнитуре. Причину
внутри драйвера установить не удалось. В отдельной записи о последующих
изменениях отмечено, какие из них вернули назад.

| Дата | Запись | В справочнике |
| --- | --- | --- |
| 30.07 | [Передача профиля по сети с Android](2026-07-30-remote-profiler-network-android.md) | [Профиль другого процесса](../diagnostics/remote.md) |
| 02.08 | [Что требовалось для исполнения игры в браузере](2026-08-02-web-runtime-feasibility.md) | [Срок жизни сцены на странице](../platform/web-host.md) |
| 06.08 | [Путь кадра на Quest от OpenXR к Vulkan](2026-08-06-quest-openxr-render-path.md) | [Кадр для двух глаз](../platform/xr-frame.md) |
| 06.08 | [Квадратные артефакты на Quest 2](2026-08-06-quest-adreno-tile-artifacts.md) | [Сорок семь пикселей между глазами](../platform/stereo.md) |
| 06.08 | [Отменённые изменения пути Vulkan на Quest](2026-08-06-quest-vulkan-followups.md) | [Приложение на Quest и сеанс OpenXR](../platform/quest.md) |
| 07.08 | [Проверка удалённого отладчика графа](2026-08-07-remote-framegraph-verification.md) | [Удалённый граф и цена снимка](../diagnostics/graph-remote.md) |
| 07.08 | [Цена непрерывного обновления графика в WPF](2026-08-07-retained-wpf-streaming-chart-performance.md) | [Графики и документы в WPF](../embedding/wpf-charts.md) |
| 20.12 | [Что остаётся после удаления контекста OpenGL](2026-12-20-opengl-context-lsan.md) | [Проверки установленного движка](../smoke-checks.md) |
| 20.12 | [Когда Vulkan требуется отдельный буфер параметров](2026-12-20-ring-ubo.md) | [Что получает рисовальщик](../districts/graphics/rendering.md) |

## Сцена, редактор и ресурсы

| Дата | Запись | В справочнике |
| --- | --- | --- |
| 17.06 | [Почему последнее имя сцены должно принадлежать проекту](2026-06-17-editor-last-scene-project-scope-bug.md) | [Какая сцена откроется](https://mirmik.github.io/termin/termin-app/scene-paths/) |
| 18.06 | [Повторные экспорты в редакторе](2026-06-18-termin-app-reexport-cleanup-audit.md) | [Имена пакетов Python](../python-package-naming.md) |
| 10.07 | [Что остаётся в памяти при замене модуля](2026-07-10-termin-modules-hot-reload-audit.md) | [Загрузка, замена и выгрузка](https://mirmik.github.io/termin/termin-modules/lifecycle/) |
| 11.07 | [Статическая регистрация при загрузке библиотек](2026-07-11-static-registration-inventory.md) | [Реестр типов и восстановление](../core/registry.md) |
| 12.07 | [Переход редактора на нативные виджеты](2026-07-12-native-editor-ui-migration-audit.md) | [Оформление редактора](../ui/native-editor-ui-style-guide.md) |
| 20.07 | [Общий слой ресурсов на C](2026-07-20-canonical-c-resource-layer-audit.md) | [Ресурсы ядра](../canonical-c-layer-resource-storage.md) |
| 21.07 | [Фоновое чтение и публикация ресурсов](2026-07-21-async-asset-pipeline.md) | [Обнаружение и повторный импорт](../assets/import.md) |
| 21.07 | [Совместный доступ к состоянию движка](2026-07-21-engine-multithreading-readiness.md) | [События и отложенные вызовы](../core/events.md) |
| 27.07 | [Какие части движка подходят и для двумерных игр](2026-07-27-2d-game-support-foundation.md) | [Спрайт в пространстве сцены](../render/world2d.md) |
| 14.12 | [Что копируется при изменении параметров ресурса](2026-12-14-resource-parameter-costs.md) | [Владение ресурсами и версиями](../canonical-c-layer-resource-storage.md) |

## Устройство репозитория и поставок

| Дата | Запись | В справочнике |
| --- | --- | --- |
| 20.05 | [Нарушения границ модулей, майский разбор с июльскими дополнениями](../architecture_boundary_violations_audit.md) | [Откуда взялась зависимость](../library-dependencies.md) |
| 08.06 | [Какие пакеты Python попадали в SDK с машины сборки](2026-06-08-sdk-python-host-environment-leakage.md) | [Что установил pip](../sdk-python-wheelhouse.md) |
| 17.06 | [Сборка SDK и экспорт приложений](2026-06-17-build-runtime-system-audit.md) | [Как собирается SDK](../build-system.md) |
| 07.07 | [Где используется NumPy](2026-07-07-numpy-usage-inventory.md) | [Меш, поверхность и экземпляр](../assets/meshes.md) |
| 09.07 | [Команды, манифесты и управление сборкой](2026-07-09-repository-control-plane-audit.md) | [Указатель команд Task](../building/tasks.md) |
| 15.07 | [Хрупкие связи и избыточные слои](2026-07-15-overengineering-and-architectural-fragility-audit.md) | [Карта районов](../districts/index.md) |
| 24.07 | [Подготовка к Python без глобальной блокировки](2026-07-24-free-threaded-python-readiness.md) | [Какой Python запускает SDK](../embedding/python.md) |
| 25.07 | [Поиск подсистем с одинаковой ответственностью](2026-07-25-duplicating-systems-audit.md) | [Пакеты по назначению](../modules.md) |
| 07.08 | [Варианты разделения репозитория и SDK](2026-08-07-repository-and-sdk-split.md) | [Состав SDK](../embedding/profiles.md) |

## Проверки и ход работ

Прочерк у перечня исходников означает, что дата не указана в имени
файла. Число тестовых файлов и число проверок, которые исполнились,
различаются. Для разбора конкретного запуска нужны его
[отчёты и манифесты](../building/reports.md).

| Дата | Запись | В справочнике |
| --- | --- | --- |
| 21.05 | [Как менялась интенсивность разработки по истории Git](../development-tension-report.md) | [Другая мера объёма — повторы в коде](../code-duplication.md) |
| 26.06 | [Доска проекта в конце июня](2026-06-26-kanboard-live-tickets-audit.md) | [Доска задач](../taskboard-tool.md) |
| 26.06 | [Журнал проверок при завершении плеера, установке SDK и расчётах](../longrun_logs/2026-06-26-bug-batch.md) | [Smoke-проверки](../smoke-checks.md) |
| 07.07 | [Число аргументов у функций](2026-07-07-function-parameter-count-lint-audit.md) | [Что видит статический анализ](../linting.md) |
| 12.07 | [Реализация классов C++ в заголовочных файлах](2026-07-12-cpp-header-implementation-audit.md) | [Поля и методы класса](../cpp-style.md) |
| 04.08 | [Задача об общей цели сборки CTest на Windows](../tickets/2026-08-04-aggregate-windows-ctest-build-target.md) | [Что проверил task test](../building/tests.md) |
| 30.09 | [Состояние проекта и доски в конце сентября](2026-09-30-project-backlog-review.md) | [Как ведётся доска](../taskboard-guidelines.md) |
| — | [Перечень исходников тестов для пересмотра](test-source-inventory.md) | [Что проверил task test](../building/tests.md) |

## Отдельные материалы

В [обзоре механики контактов](../contact-mechanics-reference.html)
зафиксировано состояние кода в ревизии `231e4f11`.
Действующие структуры описаны в статьях о [контактном пятне](https://mirmik.github.io/termin/termin-collision/contacts/)
и [передаче точек решателю](../models/patches.md).
У [формул сферической системы координат](../spherical-coordinate-frame-formulas.html)
свой пример выбора осей. Общее соглашение движка приведено
в [описании координат](../coord_system.md).

[Архитектурные решения](../architecture/index.md) ·
[Протоколы обсуждений](../architecture-council/index.md) ·
[Планы и миграции](../plans/index.md)
