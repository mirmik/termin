# Документация Termin

[Главная страница](docs/index.md) · [Первые шаги](docs/getting-started.md) ·
[Пакеты по назначению](docs/modules.md) · [Указатель команд Task](docs/building/tasks.md)

## Сцена и проект

* [Редактор](editor/termin-app/docs/index.md) — файл проекта, работа
  с документами, [Play](editor/termin-app/docs/play.md),
  [команды SDK](editor/termin-app/docs/termin-cli.md) и
  [сборка приложения](editor/termin-app/docs/build-profiles.md).
* [Сцена и сущности](engine/termin-scene/docs/index.md) — идентичность,
  [иерархия и координаты](engine/termin-scene/docs/transforms.md),
  компоненты и [интерфейсы C, C++ и Python](engine/termin-scene/docs/api.md).
* [Модули проекта](engine/termin-modules/docs/index.md) — как
  загружается код и что происходит с открытыми объектами при его замене.
* [Столкновения](physics/termin-collision/docs/index.md) — формы,
  запросы и контакты. [Динамика](docs/physics/scene.md) отвечает за
  движение тел в сцене.

Для работы из кода есть [справочник по генерации](docs/scene-generation.md),
[команды проверки](editor/termin-app/docs/validation.md) и
[инструменты агента](plugins/termin/README.md).

Для [игровых скриншотов, виджетов, HDR и визуальных регрессий](docs/diagnostics/player-series.md)
есть `termin preview --play`, [управляемый Player](editor/termin-app/docs/source-player.md#controlled-player)
и [пример съёмки за одну загрузку](docs/diagnostics/player_series.py).

## Шесть районов

| Район | Материал | Вопрос к одной пристани |
| --- | --- | --- |
| [Core](docs/districts/core/index.md) | Значения, позы, типы и вызовы | [За какой огонь держится камера?](docs/districts/core/getting-started.md) |
| [Graphics](docs/districts/graphics/index.md) | Модели, изображение, устройство и окно | [Сколько солнца видно сквозь два паруса?](docs/districts/graphics/getting-started.md) |
| [Physics](docs/districts/physics/index.md) | Столкновения, движение и навигация | [Какой ширины должны быть сходни?](docs/districts/physics/gangway.md) |
| [Engine](docs/districts/engine/index.md) | Время сцены, переходы и исполнение игры | [Как пройти два метра за ноль секунд?](docs/districts/engine/cutters.md) |
| [Editor](docs/districts/editor/index.md) | Проект и его инструменты | [На чём держится маяк?](docs/districts/editor/gap.md) |
| [Platform](docs/districts/platform/index.md) | Android, OpenXR и браузер | [Кто погасил огонь?](docs/districts/platform/signal.md) |

На [карте районов](docs/districts/index.md) видны связи между частями
движка. [Граф библиотек](docs/library-dependencies.md) доводит их до
конкретного пакета. Для внешней программы важны [состав установки](docs/embedding/profiles.md),
[цели CMake](docs/embedding/catalog.md) и доступные
[интерфейсы .NET](docs/embedding/csharp.md).

## Сборка и сопровождение

* [Как собирается SDK](docs/build-system.md) и [как его проверяют](docs/building/tests.md).
* [Как устроена документация](docs/documentation-system.md) и [как писать о Termin](docs/writing-guide.md).
* [Предметная карта](docs/editorial/map.md), [итоги проверки](docs/editorial/verification.md)
  и [журнал по статьям](docs/editorial/progress.md).
* [Заметки об архитектуре](docs/architecture/index.md),
  [протоколы](docs/architecture-council/index.md) и [история миграций](docs/plans/index.md).

На Linux `task docs:build` собирает все пять книг в `_site/`.
В `index.html` есть общий поиск по `/`. Задача `task docs:offline`
добавляет к статьям исходники. В `build/termin-handbook/` можно открыть
книгу на месте или взять с собой `Termin.zip`.
[`task test:docs`](docs/documentation-system.md#проверка-книги) проверяет
распакованную книгу в Chromium с отключённой сетью.
[Обложка и её исходники](docs/port/index.md) показывают, что у шести
свай и буквы T общего больше, чем кажется.
