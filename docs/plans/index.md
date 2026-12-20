# Планы и миграции {#plans-and-migration-notes}

Летом 2026 года у дисплея, плеера, редактора и сборщика несколько
раз менялись границы. Один из следов этого движения — три разных
июньских плана о плеере. Перенос исполнения на C++, выделение
плеера в собственный пакет и разделение обязанностей экспортёра
потребовали разных изменений. Где проходит граница теперь, видно
в [описании запуска](https://mirmik.github.io/termin/termin-app/app-run/) и [загрузки пакета](../engine/package.md).

В каждой строке дата записи за 2026 год, исходный план и статья
по той же теме в действующей документации. Списки действий и
отметки о выполнении внутри файлов сохранены в исходном виде.
Дальнейшие решения могут менять даже цель перехода.

## Май {#2026-05}

Отдельные планы для настольного компьютера и Android сходятся на
одном вопросе. Если каталог проекта остался у автора, что передаст
приложению всё необходимое для первого кадра?

| Дата | Запись | В справочнике |
| --- | --- | --- |
| 09.05 | [Результат графа во внешней текстуре](2026-05-09-external-render-target-graph-output.md) | [Конвейер и его результат](../render/pipelines.md) |
| 12.05 | [Оболочки рисовальщика tgfx](2026-05-12-tgfx-renderer-facades.md) | [Устройство, контекст и команды GPU](../render/devices.md) |
| 13.05 | [Подключение своих видов ресурсов](2026-05-13-plugin-asset-system.md) | [Обнаружение и повторный импорт](../assets/import.md) |
| 19.05 | [Вариант исполнения Python на Android](2026-05-19-android-python-runtime.md) | [Поверхность и срок жизни игры](../platform/android.md) |
| 19.05 | [Выделение библиотеки материалов](2026-05-19-termin-materials-intent.md) | [Материал и его фазы](../render/materials.md) |
| 20.05 | [Перенос сцены в приложение Android](2026-05-20-android-scene-build-export.md) | [Одна сцена в двух APK](../platform/apk.md) |
| 20.05 | [Первые шаги OpenXR на Quest](2026-05-20-quest-openxr-foundation.md) | [Приложение на Quest и сеанс OpenXR](../platform/quest.md) |
| 20.05 | [Чтение пакета сцены без редактора](2026-05-20-termin-runtime-package-loader.md) | [Загрузка пакета из C++](../engine/package.md) |
| 21.05 | [Перенос штатных проходов отрисовки](2026-05-21-termin-render-passes-migration.md) | [Граф проходов](../render/frame-graph.md) |
| 25.05 | [Добавление языка Slang](2026-05-25-slang-shader-support-plan.md) | [Что описывает файл .shader](../render/shaders.md) |
| 26.05 | [Распределение растительности](2026-05-26-foliage-scatter-system.md) | [Слой растительности](../geometry/foliage.md) |

## Июнь {#2026-06}

У июньских записей две длинные линии. Одна ведёт от исходного
проекта к приложению, другая от исходника шейдера к месту каждого
ресурса на GPU. Планы сгруппированы по этим линиям.

### Программы и ресурсы GPU

| Дата | Запись | В справочнике |
| --- | --- | --- |
| 07.06 | [Стадии конвейера Slang](2026-06-07-slang-shader-pipeline.md) | [Компиляция для устройства](../render/artifacts.md) |
| 09.06 | [Поиск ресурса по имени при исполнении](2026-06-09-slang-bind-by-name-runtime.md) | [Материал и его фазы](../render/materials.md) |
| 11.06 | [Привязки цветового прохода по раскладке](2026-06-11-layout-only-color-pass-binding.md) | [Как данные попадают в шейдер](../gpu-pipeline-layout.md) |
| 11.06 | [Сначала область действия ресурса, затем привязка](2026-06-11-slang-scope-first-binding.md) | [Как данные попадают в шейдер](../gpu-pipeline-layout.md) |
| 12.06 | [Материалы в конвейере Slang](2026-06-12-material-pipeline-slang-plan.md) | [Что описывает файл .shader](../render/shaders.md) |
| 15.06 | [Готовность реализации D3D11](2026-06-15-d3d11-backend-readiness-plan.md) | [Устройство, контекст и команды GPU](../render/devices.md) |
| 20.06 | [Размещение ресурсов при исполнении D3D11](2026-06-20-d3d11-runtime-placement-goal-plan.md) | [Компиляция для устройства](../render/artifacts.md) |
| 21.06 | [Представление плана привязок в tgfx2](2026-06-21-tgfx2-backend-binding-plan-layer.md) | [Как данные попадают в шейдер](../gpu-pipeline-layout.md) |
| 21.06 | [Перенос расчёта привязок в графические API](2026-06-21-tgfx2-backend-binding-layer-completion-goal-plan.md) | [Что нужно устройству от шейдера](../districts/graphics/shaders-and-backends.md) |
| 27.06 | [Границы системы материалов](2026-06-27-material-pipeline-target-architecture.md) | [Материал и его фазы](../render/materials.md) |
| 27.06 | [Что о материале сообщает шейдер](2026-06-27-shader-contract-material-pipeline-architecture.md) | [Что описывает файл .shader](../render/shaders.md) |
| 30.06 | [Двоичный интерфейс шейдеров Termin](2026-06-30-termin-shader-abi-formalization-plan.md) | [Как данные попадают в шейдер](../gpu-pipeline-layout.md) |

### Проект, плеер и редактор

У записи от 17 июня есть ещё [иллюстрированная версия в HTML](2026-06-17-build-system-target-architecture.html).
Её удобно сопоставить с [форматом сегодняшнего пакета](https://mirmik.github.io/termin/termin-app/project-build-manifest/).

| Дата | Запись | В справочнике |
| --- | --- | --- |
| 07.06 | [Перестройка сборки движка](2026-06-07-build-system-refactor.md) | [Как собирается SDK](../build-system.md) |
| 07.06 | [Редактор дерева CSG](2026-06-07-procedural-csg-editor-refactor.md) | [Эскиз и выдавливание](../geometry/document.md) |
| 17.06 | [Целевая схема сборки и упаковки](2026-06-17-build-system-target-architecture.md) | [Пакет приложения](https://mirmik.github.io/termin/termin-app/project-build-manifest/) |
| 18.06 | [Порядок выполнения сборки проекта](2026-06-18-project-build-pipeline-execution-plan.md) | [Профили сборки](https://mirmik.github.io/termin/termin-app/build-profiles/) |
| 19.06 | [Проверки на границах сборки](2026-06-19-project-build-contract-gate-plan.md) | [Что проверяет сборщик](https://mirmik.github.io/termin/termin-app/build-checks/) |
| 23.06 | [Удаление повторных экспортов из termin-app](2026-06-23-termin-app-native-reexport-cleanup-plan.md) | [Имена пакетов Python](../python-package-naming.md) |
| 23.06 | [Порядок запуска и начальная регистрация](2026-06-23-termin-bootstrap-startup-plan.md) | [Почему в списке нет физического мира](../districts/engine/registry.md) |
| 24.06 | [Перенос исполнения плеера на C++](2026-06-24-cpp-termin-player-migration-plan.md) | [Загрузка пакета из C++](../engine/package.md) |
| 26.06 | [Окно профилей сборки](2026-06-26-build-profiles-editor-window.md) | [Сборка из редактора](https://mirmik.github.io/termin/termin-app/build-editor/) |
| 28.06 | [Регистрация встроенных компонентов при запуске](2026-06-28-builtin-component-bootstrap-migration-plan.md) | [Тип и экземпляр компонента](https://mirmik.github.io/termin/termin-scene/components/) |
| 28.06 | [Реестр типов во время исполнения](2026-06-28-runtime-type-registry-refactor-plan.md) | [Реестр типов и восстановление](../core/registry.md) |
| 29.06 | [Сокращение зависимостей редактора от ресурсов](2026-06-29-termin-app-asset-footprint-goal-plan.md) | [Где кончается Editor](../districts/editor/boundaries.md) |
| 29.06 | [Перенос проверок из termin-app](2026-06-29-termin-app-tests-migration-plan.md) | [Что проверил task test](../building/tests.md) |
| 29.06 | [Выделение пакета плеера](2026-06-29-termin-player-extraction-plan.md) | [Плеер исходного проекта](https://mirmik.github.io/termin/termin-app/source-player/) |
| 30.06 | [Разделение обязанностей экспортёра пакета](2026-06-30-runtime-package-exporter-split-plan.md) | [Пакет приложения](https://mirmik.github.io/termin/termin-app/project-build-manifest/) |

## Июль {#2026-07}

Когда таким же способом понадобилось собирать второй продукт, стало
важно разобраться, где заканчивается общее описание и начинается
решение для конкретного приложения. Так появились планы о профилях
сборки и общем графическом устройстве.

| Дата | Запись | В справочнике |
| --- | --- | --- |
| 02.07 | [Сохранение областей ресурсов Slang при компиляции D3D11](2026-07-02-d3d11-slang-scope-preservation-plan.md) | [Как данные попадают в шейдер](../gpu-pipeline-layout.md) |
| 03.07 | [Части меша и несколько материалов GLB](2026-07-03-tcmesh-submesh-glb-plan.md) | [Меш, поверхность и экземпляр](../assets/meshes.md) |
| 04.07 | [Разделение метки фазы и контракта программы](2026-07-04-phase-contract-decoupling-plan.md) | [Метка фазы и выбор программы](../render-phase-semantics.md) |
| 05.07 | [Линейные участки пути в Detour](2026-07-05-detour-1d-linear-paths.md) | [Путь до цели и путь до края](../navigation/path.md) |
| 05.07 | [Источники геометрии и полоса у края прохода](2026-07-05-navmesh-bake-visitors-ledge-ribbon.md) | [Геометрия прохода](../navigation/bake.md) |
| 07.07 | [Разделение элемента рисунка и работы над ним](2026-07-07-render-item-task-architecture.md) | [От компонента до команды рисования](../render/items.md) |
| 09.07 | [Массивы NumPy на входе нативных операций](2026-07-09-numpy-input-buffer-contracts.md) | [Дерево значений и буфер данных](../core/values.md) |
| 09.07 | [Единое управление репозиторием и Python из SDK](2026-07-09-repository-control-plane-and-sdk-python-plan.md) | [Откуда Python взял этот файл](../building/overlay.md) |
| 09.07 | [Список работ по переносу нативного интерфейса](2026-07-09-termin-gui-native-porting-checklist.md) | [Оформление редактора](../ui/native-editor-ui-style-guide.md) |
| 10.07 | [Переход на общие правила устройства классов C++](2026-07-10-cpp-class-layout-migration-map.md) | [Поля и методы класса](../cpp-style.md) |
| 11.07 | [Единственный владелец прохода tc_pass](2026-07-11-tc-pass-single-owner-migration.md) | [Граф проходов](../render/frame-graph.md) |
| 16.07 | [Профили и варианты сборки продукта](2026-07-16-build-profiles-product-build-system-plan.md) | [Профили сборки](https://mirmik.github.io/termin/termin-app/build-profiles/) |
| 16.07 | [Общее графическое устройство приложения](2026-07-16-single-graphics-domain-plan.md) | [Окно и показ изображения](../render/windows.md) |
| 16.07 | [Запуск игры и возврат в редактор как транзакция](2026-07-16-transactional-play-stop-plan.md) | [Play, пауза и остановка](https://mirmik.github.io/termin/termin-app/play/) |
| 29.07 | [Как кодировать цвет текстуры](2026-07-29-texture-encoding-contract-plan.md) | [Изображение и текстура](../assets/textures.md) |
| 30.07 | [Переход на нативный UIComponent](2026-07-30-native-ui-component-migration.md) | [Экранный слой в сцене](../interface/screen.md) |
| 31.07 | [Адаптация интерфейса к размеру и плотности](2026-07-31-adaptive-native-ui-layout-plan.md) | [Два экрана одного размера](../interface/density.md) |

## Август {#2026-08}

Вместо запланированного на 13 августа разделения репозиториев позднее
[закрепили районы](../architecture/2026-08-14-district-monorepo.md).
В названиях профилей SDK сохранилось важное для обоих вариантов
различие между Core и Graphics.

| Дата | Запись | В справочнике |
| --- | --- | --- |
| 06.08 | [График из доступных по отдельности частей](2026-08-06-open-retained-chart-composer-plan.md) | [График и его данные](../interface/plots.md) |
| 06.08 | [Переход пространственных графиков на сохраняемые объекты](2026-08-06-retained-chart3d-migration-plan.md) | [Пространственные графики](../interface/plots3d.md) |
| 09.08 | [Значения цвета и преобразования](2026-08-09-color-value-contract-refactor-plan.md) | [Два разных синих по 255](../diagnostics/pixels.md) |
| 11.08 | [Масштабирование ветки виджетов и вложенных сцен](2026-08-11-native-widget-subtree-transforms.md) | [Два экрана одного размера](../interface/density.md) |
| 13.08 | [Вынос Core в отдельный репозиторий](2026-08-13-termin-core-repository-extraction.md) | [Что установлено в Core SDK](../districts/core/sdk.md) |
| 13.08 | [Вынос Graphics в отдельный репозиторий](2026-08-13-termin-graphics-repository-extraction.md) | [Что установлено в Graphics SDK](../districts/graphics/sdk.md) |

## Декабрь {#2026-12}

| Дата | Запись | В справочнике |
| --- | --- | --- |
| 19.12 | [Общий хост для termin play и настольной сборки](2026-12-19-shared-player-host.md) | [Цикл движка](../engine/loop.md) |

[Архитектурные решения](../architecture/index.md) ·
[Протоколы обсуждений](../architecture-council/index.md) ·
[Отчёты и измерения](../analysis/index.md)
