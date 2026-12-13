# Карта районов

Положение камеры в Termin можно вычислить, даже если на машине
нет видеокарты. Правило поворота вокруг мачты принадлежит **Core**.
Связь камеры с мачтой как с родительской сущностью появляется
в **Engine**. Вид из рубки можно сохранить, вообще не открывая окна.
Записью команд для графического устройства займётся **Graphics**.

Район отвечает за часть работы, которую можно назвать и проверить
отдельно. В репозитории у каждого из шести районов свой каталог.
В работающей программе их границы приходится искать уже между
вызовами. Даже у одного щелчка по [окну маяка](https://mirmik.github.io/termin/termin-app/lamp/)
история длиннее одной библиотеки.

**[Пакеты по назначению](../modules.md)** ·
[Карта зависимостей](../library-dependencies.md) ·
[Что установлено в SDK](../embedding/profiles.md)

## Шесть вопросов в одной гавани

| Район | За что отвечает | Наблюдение |
| --- | --- | --- |
| <span id="core-нулевой-этаж"></span>[Core](core/index.md) · [7 пакетов](core/toolbox.md) | Значения, координаты, время жизни, реестры и вызовы | Потянули за один огонь. [Почему другой уехал вдвое дальше?](core/getting-started.md) |
| <span id="graphics-машинное-отделение"></span>[Graphics](graphics/index.md) · [18 пакетов](graphics/toolbox.md) | Изображения и модели, анимация, устройство, граф проходов, окна и интерфейс | [Сколько солнца видно сквозь два паруса?](graphics/getting-started.md) |
| <span id="physics"></span>[Physics](physics/index.md) · [11 пакетов](physics/toolbox.md) | Формы и контакты, навигация, механизмы и уравнения движения | Путь по сходням найден. [Почему луч упёрся в край?](physics/gangway.md) |
| <span id="engine"></span>[Engine](engine/index.md) · [36 пакетов](engine/toolbox.md) | Время сцены, сущности, компоненты, ресурсы, сеанс игры и исполнение готового пакета | [Как катер прошёл два метра за ноль секунд?](engine/cutters.md) |
| <span id="editor"></span>[Editor](editor/index.md) · [9 пакетов](editor/toolbox.md) | Проект и его файлы, редактор, плеер, инструменты и сборка приложения | [На чём держится маяк](editor/gap.md), если под ним два с половиной миллиметра воздуха? |
| <span id="platform"></span>[Platform](platform/index.md) · [3 пакета](platform/toolbox.md) | Запуск, ввод и показ кадра на Android, в OpenXR и браузере | [Кто погасил маяк](platform/signal.md) на полоске экрана высотой 129 пикселей? |

## От владельца к поставке {#район-профиль-и-пакет--три-разные-вещи}

В каталоге `graphics/termin-render-core/` находится исполнитель графа.
Он получает [снимок данных кадра](graphics/rendering.md).
В `engine/termin-render/` знают, как [собрать этот снимок](../render/items.md)
из работающей сцены. Если сменить способ хранения сущностей, меняться
может только вторая часть. В этом и состоит смысл границы.

На диске за первую часть отвечает пакет `termin-render-core`.
**Район** Graphics — его владелец. **Профиль** `graphics` —
заказ на сборку, в который попадают эта библиотека, соседние пакеты
и весь Core. У профиля есть своя установка с интерпретатором Python.
Можно перенести её на другую машину целиком. Подкладывать под неё
ранее собранный Core SDK не требуется.

| Сборка из корня репозитория | Что получает программа |
| --- | --- |
| `task build:core` | В `sdk-core/` есть [службы и типы Core](core/sdk.md), включая геометрию орбитальной камеры |
| `task build:graphics` | В `sdk-graphics/` можно [рисовать, строить интерфейсы и графики](graphics/sdk.md) без сцены движка |
| `task build` | В `sdk/` есть [библиотеки физики](physics/sdk.md), [исполнение сцен](engine/sdk.md), [проект, редактор и плеер](editor/sdk.md) |

Это три [профиля SDK](https://github.com/mirmik/termin/blob/master/build-system/sdk-profiles.json).
Для запуска на устройстве важен ещё и адресат сборки. Например,
плееру на телефоне потребуются [библиотеки Android нужной ABI](platform/sdk.md),
а браузеру — [WebAssembly и программы шейдеров](../platform/web-package.md).
Правила отбора данных проекта задаёт
[профиль сборки приложения](https://mirmik.github.io/termin/termin-app/build-profiles/). Он хранится
у автора проекта и описывает, в частности, стартовую сцену.

## Как читать связи между районами {#направление-движения}

В [архитектурном решении](../architecture/2026-08-14-district-monorepo.md)
Core можно использовать самостоятельно. Graphics и Physics опираются
на Core, Engine собирает их вместе в сцене, Editor добавляет работу
с проектом. Приложению на конкретной платформе нужны те части
движка, с которыми оно работает.

А вот что можно найти прямо сейчас. **Строка** задаёт район
потребителя, **столбец** — район зависимости. Число в клетке
показывает, сколько разных пар пакетов связывают эти районы.
По диагонали видны связи внутри одного района. В клетке с числом
можно открыть список пар, а оттуда перейти к модулям и исходникам.

<link rel="stylesheet" href="matrix.css">
<div id="district-map" data-graph="../library-dependencies.html" hidden>
<div role="group" aria-label="Где искать связи">
<button type="button" data-source="all">Все связи</button>
<button type="button" data-source="cmake">CMake</button>
<button type="button" data-source="requires">Установка</button>
<button type="button" data-source="import">Импорты</button>
</div>
<table class="district-matrix" aria-label="Число прямых связей из района в строке в район в столбце"></table>
<output aria-live="polite"></output>
<ul tabindex="0" aria-label="Прямые связи выбранных районов"></ul>
</div>
<script src="../library-dependencies.js" defer></script>
<script src="matrix.js" defer></script>

Здесь те же [три источника](../library-dependencies.md), что
и на карте модулей. Если одна библиотека называет другую в двух
разных местах, в общем итоге эта пара учтена один раз.
У C# и [галереи Graphics](../embedding/gallery.md) собственные
каталоги вне районов. Их связи остались на карте модулей.

### Что видно из Core

От [`termin-inspect`](../library-dependencies.html?module=termin-inspect&kind=import)
к `termin-modules` ведёт одна стрелка. Её источник — импорт в
[`KindRegistry.register_python`](https://github.com/mirmik/termin/blob/master/core/termin-inspect/python/termin/inspect/kind.py).
При регистрации обработчика реестр хочет узнать, кому тот
принадлежит. Ответ пригодится при [выгрузке модуля проекта](https://mirmik.github.io/termin/termin-modules/lifecycle/).
Если передать владельца явно, за ответом идти уже не нужно.

В Core SDK нет `termin_modules`. Там регистрация без явного
владельца проходит с именем `termin-inspect-python`. В полном
SDK действует то же правило для функций, у которых нет владельца в проекте.
А если проектный модуль заявил права на пакет, реестр может найти
[владельца по имени модуля функции](https://github.com/mirmik/termin/blob/master/engine/termin-modules/python/termin_modules/module_context.py).
Поэтому в строке Core под заголовком Engine в режиме «Импорты»
стоит единица, а в режиме «Установка» — ноль.

### Что видно из Physics

У [навигации](../library-dependencies.html?module=termin-navmesh&kind=cmake)
дело обстоит иначе. Для расчёта пути программе иногда достаточно
массива треугольников. Но у того же пакета есть сборщик геометрии
сцены. В числе его [зависимостей CMake](https://github.com/mirmik/termin/blob/master/physics/termin-navmesh/CMakeLists.txt)
уже есть `termin-scene` и `termin-components-mesh`.
В обратную сторону [поставщик ресурсов](https://github.com/mirmik/termin/blob/master/engine/termin-default-assets/python/termin/default_assets/navmesh/asset.py)
из Engine умеет открыть навигационную сетку по файлу.
Из одного лишь каталога `physics/` самостоятельную поставку сейчас
[собрать не получится](physics/boundaries.md).

## Как проверить состав {#где-лежит-истина}

`task ownership` сверяет [реестр районов](https://github.com/mirmik/termin/blob/master/build-system/districts.json)
с деревом каталогов и [перечнем пакетов Python](https://github.com/mirmik/termin/blob/master/build-system/packages.json).
Сейчас проверка находит 84 пакета. Для библиотеки внутри
`engine/termin-components/` учитывается полный путь. Сам общий
каталог при этом отдельного места в списке не занимает.

Чтобы понять, почему один пакет ссылается на другой, полезнее
[обновить граф](../library-dependencies.md) и открыть конкретное
объявление. А то, что поставка работает без остальных районов,
проверяют [сборкой Core](core/build-and-test.md) и запуском
[внешней программы с Graphics](graphics/sdk.md). У такого испытания
есть свойство, которого нет у таблицы. Оно умеет обнаружить
отсутствие [одного файла шрифта](https://github.com/mirmik/termin/blob/master/examples/graphics-showcase/graphics_showcase/sections.py).
