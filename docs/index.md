# Termin. Город сложных машин {#termin-город-сложных-машин}

Termin — трёхмерный движок и редактор для игр, интерактивных
приложений и моделирования. На нём можно собрать порт, научить кран
разгружать суда или выяснить, почему у крана раскачивается груз.

<div class="termin-routes" markdown="1">

[Первые шаги](getting-started.md)
[Редактор](https://mirmik.github.io/termin/termin-app/)
[Сцена из кода](scene-generation.md)
[Пакеты](modules.md)
[Команды](building/tasks.md)

</div>

<link rel="stylesheet" href="port/cover.css">
<figure class="port-pair">
<div class="port-panels">
<div data-view="type"><img width="1600" height="640" src="port/type.png" alt="Надпись Termin из кубиков. У буквы i красно-белая ножка и жёлтая светящаяся точка."><svg aria-hidden="true"><polygon></polygon><polygon></polygon></svg></div>
<div data-view="port"><img width="768" height="640" src="port/port.png" alt="Катер с красным флажком у деревянной пристани. Под крышей полосатого маяка горит тот же огонь."><svg aria-hidden="true"><polygon></polygon><polygon></polygon></svg></div>
</div>
<div class="port-choice" hidden>
<div>
<button type="button" aria-label="Предыдущая деталь" data-step="-1">←</button>
<select aria-label="Деталь надписи и пристани"></select>
<button type="button" aria-label="Следующая деталь" data-step="1">→</button>
</div>
<span class="port-status" role="status"></span>
</div>
<output></output>
</figure>
<script src="port/parts.js" defer></script>
<script src="port/cover.js" defer></script>

У надписи и пристани 43 общие детали. Нажмите на букву T, и
на причале отыщется одна из шести свай. А о том, [как точка над i стала огнём маяка](port/index.md),
есть отдельная история с двумя камерами и одним неподвижным кубом.

## Куда идти с конкретной задачей

<span id="пользовательская-документация"></span>

Нажмите `/` для [поиска по пяти книгам](documentation-system.md#поиск-в-браузере).
В рабочей копии та же область доступна через
[`task docs:search -- MeshRenderer`](documentation-system.md#docs-search).

| Задача | С чего начать |
| --- | --- |
| Запустить Termin | [Сборка SDK](getting-started.md#1-соберите-sdk) · [Готовая арена](getting-started.md#2-посмотрите-готовый-проект) · [Новый проект](getting-started.md#3-создайте-проект) |
| Разобраться в чужой сцене | [Файл и дерево объектов](https://mirmik.github.io/termin/termin-app/inspect/) · [Проверка ссылок](https://mirmik.github.io/termin/termin-app/validation/) · [Превью](render/editor-camera.md) |
| Дать агенту доступ к проекту | [Выбор проекта](https://mirmik.github.io/termin/termin-app/agent/) · [MCP редактора](https://mirmik.github.io/termin/termin-app/editor-mcp/) · [Python в открытой сцене](https://mirmik.github.io/termin/termin-app/editor-python/) |
| Найти имя метода или команды | [Интерфейсы сцены](https://mirmik.github.io/termin/termin-scene/api/) · [Модули проекта](https://mirmik.github.io/termin/termin-modules/python-api/) · [Команды `termin`](https://mirmik.github.io/termin/termin-app/termin-cli/) |
| Понять, куда уходит время кадра | [Профилировщик](diagnostics/panels.md) · [Отладчик графа](diagnostics/graph.md) · [Профиль другого процесса](diagnostics/remote.md) |
| Встроить Termin в свою программу | [C и C++](embedding/cmake.md) · [Цели CMake](embedding/catalog.md) · [Python](embedding/python.md) · [C#](embedding/csharp.md) |
| Найти реализацию | [По назначению пакета](modules.md) · [По району](districts/index.md) · [По зависимости](library-dependencies.md) |

## Что здесь можно делать

### Создавать сцены

У мачты и флага на катере есть свои [координаты](https://mirmik.github.io/termin/termin-scene/transforms/).
Стоит сделать мачту родителем флага, и для перемещения пары будет
достаточно изменить одно положение. В [дереве сцены](https://mirmik.github.io/termin/termin-scene/architecture/)
можно собрать весь катер, записать его как [префаб](assets/prefabs.md)
и поставить у соседнего причала [второй экземпляр](assets/overrides.md)
с флагом другого цвета.

Предметы приходят и готовыми [из GLB](assets/glb.md), и в виде
[чертежа](geometry/document.md), [воксельной сетки](geometry/grid.md)
или [рецепта](assets/recipes.md). Связь между источником и предметом
в сцене особенно важна при [повторном импорте](assets/import.md).
Если сцену создаёт генератор, в [производной сцене](assets/derived-scenes.md)
можно сохранить ручные правки отдельно от его результата.

### Настраивать графику

От [камеры](render/camera.md) до [экрана](render/viewports.md)
данные идут через [граф проходов](render/frame-graph.md).
Изображений на этом пути гораздо больше, чем видит зритель.
Можно заглянуть в [карту теней](render/shadows.md), разобрать
[кадр на части](render/deferred.md) или проследить судьбу
[одного пикселя](diagnostics/pixels.md).

Если нужно посмотреть за дом, попробуйте [подвинуть камеру](first-camera/index.md).
Если нужно выбрать сам дом, у задачи появляется обратный ход —
[из точки на экране в пространство сцены](render/projection.md).

### Собирать поведение из компонентов

Что умеет объект, определяют его [компоненты](https://mirmik.github.io/termin/termin-scene/components/).
Один [проигрывает анимацию](animation/player.md), другой
[зажигает свет](render/lighting.md), третий [даёт гудок](audio/source.md).
Гудок можно включить [кнопкой на приборной панели](interface/world-panel.md).
До обработчика нажатие дойдёт по [правилам ввода](interface/routing.md).

Собственный компонент может жить в [модуле проекта](https://mirmik.github.io/termin/termin-modules/).
При изменении программы движок умеет заменить код
[прямо в открытой сцене](https://mirmik.github.io/termin/termin-modules/callbacks/).

### Переходить из комнаты в комнату

Две комнаты в памяти ещё не означают, что в обеих идёт время.
[Менеджер сцен](engine/scene-manager.md) знает об открытых экземплярах,
[контроллер мира](engine/world.md) выбирает, в какую комнату войти,
а [цикл приложения](engine/loop.md) определяет момент перехода.
Иногда даже за ноль секунд [катер успевает пройти два метра](districts/engine/cutters.md).

### Запускать симуляции

У причала есть [форма](physics/collider.md), у катера —
[масса и инерция](physics/body.md). Узнать место встречи борта
и сваи можно в [мире столкновений](https://mirmik.github.io/termin/termin-collision/). Чтобы узнать,
как изменится движение катера, нужен ещё [шаг динамики](physics/step.md).

У механизмов свои вопросы. [Как связаны два вала?](models/rotors.md)
[Как управлять рукой манипулятора?](models/tracking.md)
[Почему разошлись траектории двух одинаковых маятников?](models/pendulum.md)
Для таких расчётов игру можно [запустить без графики](engine/headless.md).

### Находить дорогу

Ширина прохода зависит и от того, кто в него войдёт.
[Навигационная сетка](navigation/bake.md) уже учитывает размеры
агента. На [подъёмном мосту](navigation/drawbridge.md) меняется и
сама дорога. У [найденного пути](navigation/path.md) последнее
звено порой заканчивается здесь, у кромки воды.

### Выпускать приложения

Для [запуска из проекта](https://mirmik.github.io/termin/termin-app/source-player/) достаточно
сохранённой сцены. Для передачи игры на другую машину её вместе с
ресурсами собирают в [пакет](https://mirmik.github.io/termin/termin-app/project-build-manifest/).
Выбор [профиля](https://mirmik.github.io/termin/termin-app/build-profiles/) определяет, что войдёт в
[настольную поставку](https://mirmik.github.io/termin/termin-app/desktop-package/) или в
[приложение для Android и Quest](platform/android-build.md).
У [сцены в браузере](platform/web-package.md) собственный способ упаковки.

## Районы

<span id="карта-всего-города"></span>

В шести районах Termin 84 пакета. На [карте районов](districts/index.md)
можно выбрать два района и увидеть все прямые связи между их
пакетами со ссылками на исходный код.

* <span id="core-нулевой-этаж"></span>[Core](districts/core/index.md)
  задаёт общие типы, хранение значений и правила вызова кода.
* <span id="graphics-машинное-отделение"></span>[Graphics](districts/graphics/index.md)
  работает с изображениями, моделями и графическим устройством.
* [Physics](districts/physics/index.md) отвечает за геометрию контакта,
  навигацию и уравнения движения.
* [Engine](districts/engine/index.md) соединяет подсистемы в работающую сцену.
* [Editor](districts/editor/index.md) ведёт проект от первого файла до сборки игры.
* [Platform](districts/platform/index.md) связывает приложение с Android,
  OpenXR и браузером.

Границы установки проходят иначе. Есть [три профиля SDK](embedding/profiles.md).
Core можно установить самостоятельно. В Graphics входит и Core.
Для работы с редактором нужен полный SDK.

## Разработка Termin

[Сборка](build-system.md) · [Проверки](building/tests.md) ·
[Запуски приложений](smoke-checks.md) · [Выпуск SDK](building/release.md)

[Статический анализ](linting.md) · [Правила C++](cpp-style.md) ·
[Проверка Python](python-linting.md) · [Повторы в коде](code-duplication.md)

[Устройство документации](documentation-system.md) ·
[Как писать о Termin](writing-guide.md) · [Доска задач](taskboard-tool.md) ·
[Карточки](taskboard-guidelines.md)

## Архитектура и следы расследований

В [заметках об архитектуре](architecture/index.md),
[протоколах обсуждений](architecture-council/index.md),
[планах миграций](plans/index.md) и [отчётах об измерениях](analysis/index.md)
видно, как и почему менялся движок. Из каждой записи можно перейти
к статье на ту же тему в справочнике. Для работающего приложения
особенно важна [версия SDK](building/artifacts.md), с которой
его собрали. Форматы данных и интерфейсы Termin ещё меняются.
