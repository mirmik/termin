# Что едет в браузер вместе со сценой

В автономном HTML со сценой Termin живут две программы. Одна, на JavaScript,
связывает холст с движком и принимает события страницы.
Другая, собранная из C++ в WebAssembly, читает пакет, ведёт сцену
и рисует кадры. Обе уезжают вместе с данными проекта. Для показа
следующей сцены тот же плеер можно оставить на странице и сменить
только файл `.trpkg`.

## Два вида поставки

В каталоге `build/web-core/bin` у [просмотрщика](https://github.com/mirmik/termin/blob/master/platform/termin-web-core/web/viewer.html)
несколько соседей. Сам `viewer.html` можно отдать с ними по HTTP.
Запрос за сценой у этой страницы по умолчанию идёт к
`./fixtures/render-package/package.trpkg`. Для своего сайта удобно
сохранить раздельные файлы и [передать адрес пакета плееру](web-host.md).

| Файл | Зачем он странице |
| --- | --- |
| `termin-web-core.mjs` | Создание и завершение экземпляра движка, проверочные вызовы |
| `termin_web_core.mjs`, `termin_web_core.wasm` | Загрузчик Emscripten и сам модуль |
| `termin-web-assets.mjs` | Поиск встроенного файла или построение URL с версией |
| `termin-web-host.mjs` | Загрузка сцены, графика, цикл, связь с объектами |
| `termin-web-input.mjs` | Перевод событий DOM в [координаты и коды Termin](web-input.md) |
| `scene.trpkg` | Имя встроенного [контейнера](../engine/reader.md) с манифестом, сценами и ресурсами |

Автономная версия содержит всё это внутри одного HTML. В ней можно
открыть сцену с диска в отсутствие сети. Если хочется раздать файл
вместе с письмом, достаточно вложить сам HTML. Для публикации на сайте
это означает, что вместе с изменившейся сценой читатель снова получит
и весь движок.

[Упаковщик](https://github.com/mirmik/termin/blob/master/platform/termin-web-core/tools/package_web_html.py) обходит
статические импорты соседних `.mjs` из единственного входного
`<script type="module">`. Модуль с именем `./termin-web-host.mjs?v=…`
получает имя `termin-web/termin-web-host.mjs`. Текст модуля с переписанными
импортами, Wasm и пакет по отдельности сжимаются gzip и попадают
в элементы `script[data-termin-asset]` в кодировке Base64.

При открытии [загрузчик страницы](https://github.com/mirmik/termin/blob/master/platform/termin-web-core/tools/standalone-loader.js)
распаковывает их через `DecompressionStream("gzip")`. У каждого файла
появляется свой адрес `blob:`. Карта импортов (`importmap`) связывает
имена JavaScript с адресами. У остальных файлов появляются элементы
`link` в заголовке документа. Только после этого запускается входной
модуль. Повторное открытие сцены в той же вкладке использует живой
`blob:`. Эту ссылку нельзя вклеить в другой HTML вместо самого пакета.

Такой упаковщик рассчитан на устройство страниц Termin. Произвольные
динамические импорты или путь в родительский каталог он не собирает.
У размещённой на сервере автономной страницы политика исполнения скриптов
должна допускать её встроенный код, модули `blob:` и WebAssembly.

## Как получаются три файла с одним маяком

В [первом кадре из C++](../engine/postcard.md) пристань загружалась
из пакета Linux. Для браузера я взял исходный
[Port.scene](https://mirmik.github.io/termin/termin-app/compass/Port.scene) с теми же 45 сущностями.
Три размера описывают разные вещи.

| Что измерено | Байт |
| --- | ---: |
| Запись `scenes/Scenes/Port.scene.json` внутри пакета | 120 544 |
| Весь `scene.trpkg` для WebGPU и WebGL2 | 472 090 |
| Переносимый `Port.html` с плеером | 2 730 924 |

В [контейнере Linux](../engine/reader.md) 132 файла. В браузерном их
187. Совпадает каждый байт записи самой сцены, вплоть до пробелов.
Этот же файл [нашёлся и в APK](../districts/platform/toolbox.md).
В пакете для Linux стоят `linux/x86_64`, `vulkan` и 39 файлов SPIR-V.
В браузерном в `target_requirements` указаны `web/wasm32`, `webgpu`
и `webgl2`. Есть 39 файлов WGSL и 39 GLSL. Для записи пристани теперь
нужно отсчитать от начала контейнера **79 976 байт**. Первые 31 846
приходятся на заголовок с индексом, ещё 48 130 — на предшествующие
ей файлы.

Большую часть HTML занимает движок. В этой сборке из 5 531 285 байт
Wasm вышло 1 943 179 байт gzip, а в странице на них ушло 2 590 908
байт Base64. Пакету со всей пристанью хватило 62 512 байт Base64.
Текст страницы, оформление, входной скрипт и распаковщик вместе
заняли 7 396 байт. Остальное приходится на пять модулей JavaScript.

Эти числа относятся к одной сборке. [Скрипт описи](harbor/contents.py)
на стандартном Python читает её без запуска страницы. Ключ `--scene`
записывает пакет в **новый** файл. Второй скрипт сверяет границы
и контрольные суммы всех записей.

```bash
python3 docs/platform/harbor/contents.py build/Port.html --scene build/Port.trpkg
python3 docs/engine/reader/inspect_blob.py build/Port.trpkg
```

## Две команды упаковки

В Linux `task build:web -- --setup` устанавливает закреплённые версии
Emscripten и инструментов шейдеров, затем собирает плеер.
При готовом окружении достаточно `task build:web`. Сборка состоит из
двух частей. На машине разработчика появляются `termin_shaderc`
и каталог встроенных программ в `build/web-core-host-tools`. В
`build/web-core` собираются библиотеки для wasm32 и страницы. Расположение
можно изменить переменными `TERMIN_WEB_HOST_BUILD_DIR` и
`TERMIN_WEB_BUILD_DIR`. Их стоит сохранить для следующих команд.

`task package:web:project` дополнительно нужен установленный полный SDK
из `task build`. Из его Python запускается экспорт проекта. Здесь
`--project` указывает на каталог, `--entry-scene` задаёт файл относительно
него. Для воспроизведения приведённых размеров в `build/Port` достаточно
`Port.terminproj` с содержимым `{"version": 1, "name": "Port"}` и файла
`Scenes/Port.scene` из ссылки выше. В каталоге нет копии стандартной
библиотеки проекта.

```bash
task package:web:project -- --project build/Port --entry-scene Scenes/Port.scene build/Port.html
```

Экспорт берёт пути к компиляторам и каталогу шейдеров из
`build/web-core/CMakeCache.txt`, собирает ресурсы с `resource_policy="strict"`,
проверяет пакет и только затем создаёт страницу. Нативный SDK здесь
нужен сборщику. В браузере не возникает интерпретатора Python.
Возможности компонента на целевой стороне определяются кодом, вошедшим
в Wasm. Например, у игры `Termin-Salvage.html` есть собственный
[модуль с игровой логикой](https://github.com/mirmik/termin/blob/master/platform/termin-web-core/examples/salvage/web_salvage.cpp)
`termin_web_salvage.wasm`. Обычная упаковка проекта его не подключает.

`task package:web:scene` нужна для уже готового **браузерного** пакета.
Её можно выполнить с системным `python3`. Следующий вызов заново
вкладывает файл, извлечённый скриптом описи.

```bash
task package:web:scene -- build/Port.trpkg build/Again.html
task test:web:viewer -- build/Again.html --captures build/port-frames
```

Версия из проекта передаёт странице ещё и имя проекта в
`meta[name="termin-project"]`. Оно попадает в заголовок окна
и доступное имя холста, служебные подписи просмотрщика скрываются.
У версии из готового пакета эти подписи остаются.

**Совместимость проверяется при исполнении лишь отчасти.**
`package:web:scene` может вложить в HTML даже [пакет Vulkan](../engine/postcard/port.trpkg).
Упаковка пройдёт, загрузчик найдёт сцену, но перед выводом кадра
понадобится `shaders/webgpu/termin-engine-output-transform.frag.wgsl`.
В журнале появятся ошибки поиска шейдеров,
а просмотрщик сообщит `canvas output transform failed`. Пересобрать
для Web нужно пакет из исходного проекта. Повторное сжатие прежнего
файла не добавит в него шейдеры.

## Где проходит проверка

[Тест готового HTML](https://github.com/mirmik/termin/blob/master/platform/termin-web-core/tests/viewer_browser_smoke.py)
копирует его во временный каталог, отключает сеть страницы, открывает
в Chromium под Xvfb и проверяет выбранный способ вывода, продвижение
счётчика кадров, размер холста и ошибки. По умолчанию проходят оба
варианта. Можно выбрать один через `--backend webgpu` или `--backend webgl2`.
В каталоге `--captures` останутся `webgpu.png` и `webgl2.png`.
Сравнения с эталоном в этой команде нет. Даже у исправной сцены
[далеко не все пиксели совпадают](band.md).

[Сборка](https://github.com/mirmik/termin/blob/master/scripts/build/web.sh) ·
[Состав Wasm](https://github.com/mirmik/termin/blob/master/platform/termin-web-core/CMakeLists.txt) ·
[Команды экспорта](https://github.com/mirmik/termin/blob/master/taskfiles/distribution.yml) ·
[Проверки браузера и демонстрации](../web-runtime-browser-gate.md)
