# Где в пакете лежит сцена

В файле [port.trpkg](postcard/port.trpkg) первый байт сцены стоит
на позиции **67 273**. В оглавлении того же файла напротив имени
`scenes/Scenes/Port.scene.json` написано **45 093**.
Разница в 22 180 байт — это место, которое занимает само оглавление
вместе с заголовком.

Пакет один и тот же, что и в [программе с камерой](postcard.md).
Внутри 132 файла. В каждой строке схемы 32 КиБ.
Слева указано смещение строки от начала пакета в КиБ. Белая линия отмечает выбранный
байт. Можно нажать на полосу, указать адрес с клавиатуры или перейти
к файлу по имени.

<link rel="stylesheet" href="reader.css">
<div id="package-atlas" hidden>
<div class="map-key">
<span style="--color:#e9c769">Индекс</span>
<span style="--color:#90a8eb">Встроенные шейдеры</span>
<span style="--color:#fab17b">Манифест</span>
<span style="--color:#c496de">Материал, меш, модули</span>
<span style="--color:#80e3c2">Сцена</span>
<span style="--color:#3d8ba1">Шейдеры</span>
</div>
<svg id="pkg-map" viewBox="0 0 448 220" role="img" aria-label="Расположение файлов в контейнере port.trpkg. Сцена занимает почти четыре строки по 32 КиБ."></svg>
<div class="map-row">
<label for="pkg-address">Байт №</label>
<input id="pkg-address" type="number" step="1" min="0" inputmode="numeric">
<input id="pkg-slider" type="range" min="0" step="1" aria-label="Байт от начала контейнера">
</div>
<div class="map-row">
<button type="button" data-jump="manifest.json">Манифест</button>
<button type="button" data-jump="meshes/">Куб</button>
<button type="button" data-jump="scenes/">Сцена</button>
<button type="button" data-jump="end">Последний байт</button>
</div>
<select id="pkg-file" aria-label="Файл из оглавления пакета"></select>
<div id="pkg-path" aria-live="polite"></div>
<div class="map-values">
<div>Байты в контейнере<strong id="pkg-bounds"></strong></div>
<div>Размер файла<strong id="pkg-size"></strong></div>
<div>Начало по индексу<strong id="pkg-begin"></strong></div>
<div>Байт внутри файла<strong id="pkg-within"></strong></div>
</div>
<div class="map-check">SHA-256<span id="pkg-hash"></span></div>
</div>
<script src="data.js" defer></script>
<script src="reader.js" defer></script>

Вся геометрия маяка, причала, ящика и катера помещается на
коротком сиреневом участке с 62 077 по 67 145. Это одна сетка
куба. Сразу за ней ещё 127 байт со сведениями о модулях. А вот
состав сцены с положением и цветами всех деталей занимает 120 544
байта. Почти в 24 раза больше, чем сама сетка.

## Три начала отсчёта

Адреса на схеме начинаются с нуля. Последний байт сцены имеет адрес
187 816. Вслед за ним, с 187 817, начинается описание одной из
шейдерных фаз. Между ними нет разделителя.

| Отрезок в байтах | Содержание |
| --- | --- |
| 0…7 | Сигнатура `TRPKG01` и перевод строки LF |
| 8…11 | Длина индекса в байтах, беззнаковое 32-битное целое, младший байт первым |
| 12…22 179 | JSON с полями `version` и `entries`. В этом примере длина 22 168 |
| 22 180…368 555 | Содержимое файлов подряд в порядке записей индекса |

У записи есть `path`, `offset`, `size`, `sha256`. Для любого байта
внутри файла положению в контейнере соответствует сумма

```text
12 + длина индекса + offset + положение внутри файла
```

У последнего байта сцены получается `12 + 22168 + 45093 + 120543 = 187816`.
Внутри сцены это байт 120 543, в потоке данных — 165 636,
а во всём контейнере — 187 816.

**Версия индекса 1** и **версия [манифеста](https://mirmik.github.io/termin/termin-app/project-build-manifest/) 4**
описывают разные вещи. Индекс знает границы каждого файла, включая
`manifest.json`. В самом манифесте у сцены есть ключ, у материала UUID,
а у пакета — требования к выводу. Именно эти связи нужны
[загрузчику сцен](package.md).

## Как до байтов добирается приложение

Для `RuntimePackageReader` файл всегда имеет путь внутри пакета.
В примере `port.trpkg` куб лежит в `meshes/00000000-0000-0000-0003-000000000001.tmesh.json`.
В новых сборках у [двоичного меша](../assets/meshes.md#runtime-mesh) расширение `.tmesh`.
Разделителем служит `/`. В обеих реализациях запрещены начальный `/`,
обратная косая черта, двоеточие, пустые части пути, `.` и `..`.
При чтении из каталога путь после разрешения ссылок должен оставаться
внутри корня.

| Операция | `open_runtime_package_directory(root)` | `open_runtime_package_blob(bytes, label)` |
| --- | --- | --- |
| `contains(path)` | Проверяет обычный файл | Ищет ключ в индексе |
| `read(path)` | Читает в новый буфер | Возвращает участок исходного буфера |
| `describe(path)` | Полное имя на диске | Для нашего файла, например, `port.trpkg#manifest.json` |
| `materialized_path(path)` | Путь в файловой системе | Пустая строка |

У `contains` некорректный путь даёт `false`. У `read` недоступная
запись вызывает исключение. `describe` служит для сообщений и
`source_path` сцены. Получение такого имени само по себе ещё
не доказывает существование файла.

Результат `read` имеет тип `RuntimePackageBytes`. Поле `owner`
сохраняет за собой память, `data` указывает на первый байт, `size`
задаёт длину. Метод `view()` возвращает `std::span<const std::uint8_t>`.
У него нет своей доли владения. Такая запись сохраняет владельца
рядом с представлением.

```cpp
auto contents = reader->read("manifest.json");
auto bytes = contents.view();
```

Если оставить только результат `reader->read("manifest.json").view()`,
уже на следующей строке для каталога это может быть ссылка
на освобождённую память. У контейнера тот же код порой продолжает
работать до закрытия всего пакета. Один сохранённый `RuntimePackageBytes`
размером в 127 байт способен удерживать в памяти все 368 556.

## Данные игровых компонентов

Компонент получает читающий объект своей сцены через
`termin::runtime::scene_package_reader(scene_handle)`. Он доступен
до десериализации компонентов и возвращает пустой указатель для
сцены исходного проекта. Нельзя определять каталог пакета по
`source_path`. У сцены в контейнере это диагностическое имя.

Для настольной сборки в `content.resources.include` укажите пути
к файлам `*.resources.json` от корня проекта. Пример описания ресурсов
для игры с портретом и индивидуальными настройками персонажей

```json
{
  "textures": {"portrait": "8af2c7e8-1203-5018-96b5-331c055ec792"},
  "json_fields": ["Actor.profile"],
  "json_files": ["Assets/Dialogue/intro.json"]
}
```

Все три поля необязательны. Текстуры добавляются в общую таблицу
по UUID. Для каждого компонента `Actor` в собранных сценах сборщик
берёт непустой путь из `data.profile`. Эти файлы и явные пути из
`json_files` должны указывать на JSON в UTF-8 внутри проекта.
Сборщик проверяет JSON, сохраняет исходные байты и записывает пути
в `manifest.json` в список `data_files`. Один файл копируется один раз.

```cpp
auto reader = termin::runtime::scene_package_reader(scene.handle());
if (reader) {
    auto script = reader->read("data/Assets/Dialogue/intro.json");
    // Parse script.view() while script is alive.
}
```

## Что проверяется при открытии

Вариант в памяти принимает `std::shared_ptr<const std::vector<std::uint8_t>>`.
Буфер передают готовым и сохраняют неизменным. До возврата из
`open_runtime_package_blob` проверяются сигнатура, размер и версия
индекса, уникальность путей, границы, непрерывность записей и
контрольные суммы **всех** файлов. В конце не должно оставаться
неописанных байтов. Проверка целиком проходит до чтения первой
сцены и может выбросить исключение ещё до вызова `load`.

В копии пристани мы изменили один бит последнего байта. Эта часть
контейнера далека от маяка. Даже программа, которой нужен только
список сущностей, получает при открытии сообщение

```text
runtime package blob hash mismatch: shaders/vulkan/termin-engine-world2d.vert.spv.layout.json
```

Хеши хранятся тут же, рядом с данными. Они позволяют обнаружить
повреждение при передаче. О том, кому принадлежит пакет, они
ничего не сообщают.

## Как получен файл

Программа сборки обходит переданный каталог в отсортированном порядке.
Она включает содержимое файлов, пропуская в корне `package.trpkg`.
Если рядом со сценой лежит посторонний файл, его тоже можно увидеть
в индексе, даже когда манифест на него не ссылается. Поэтому результат
с другим именем удобно писать за пределами исходного каталога.

```bash
sdk/bin/termin_python -m termin.project_build.runtime_package_blob \
    "/path/to/Port/dist/linux/package" port.trpkg
python3 inspect_blob.py port.trpkg
```

[Программа чтения индекса](reader/inspect_blob.py) печатает начало
и правую границу каждого файла. Правая граница здесь **не входит**
в интервал. С ключом `--javascript` программа выдаёт
[данные для схемы](reader/data.js). Для сверки оглавления ей достаточно
стандартной библиотеки Python. За чтение самих сцен отвечает движок.

[Упаковка на Python](https://github.com/mirmik/termin/blob/master/editor/termin-project-build/python/termin/project_build/runtime_package_blob.py) ·
[Чтение в C++](https://github.com/mirmik/termin/blob/master/engine/termin-runtime/src/runtime_package_reader.cpp) ·
[Типы для приложения](https://github.com/mirmik/termin/blob/master/engine/termin-runtime/include/termin/runtime/runtime_package.hpp)
