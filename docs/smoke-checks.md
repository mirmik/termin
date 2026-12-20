# Проверки установленного движка

Сцена открылась, шейдер скомпилировался, плеер выдал первый кадр.
У каждого события есть свидетель. У сцены можно спросить путь к проекту,
у компилятора забрать получившийся файл, у графического устройства
прочитать текстуру. А вот чтобы узнать, в каком порядке кадры
**увидел зритель**, придётся выйти за пределы программы.

Это справочник по выбору короткой проверки. Состав общего прогона
описан в статье [«Что проверил task test»](building/tests.md).
Команды выполняются из корня репозитория после [сборки](build-system.md)
соответствующего SDK. Для проверки редактора нужен полный SDK с Python.

## Пять проверок редактора на Linux {#editor}

```bash
task test -- --process-smoke-only
```

В полном SDK по умолчанию выбран профиль `editor-smoke`.
Сценарии создают временные проекты и запускают редактор из установки.
В [общем прогоне](building/tests.md) эти же проверки подключаются
через `--full`. Ключ `--no-process-smoke` позволяет их исключить.

| Сценарий | Что должно произойти |
| --- | --- |
| [Перезагрузка модуля Python](https://github.com/mirmik/termin/blob/master/scripts/smoke-python-module-hot-reload) | При намеренной ошибке компонент становится `UnknownComponent`. После восстановления кода тип снова узнаётся, значение поля сохраняется, шаг меняется с 1 на 10 |
| [Каскадная перезагрузка C++](https://github.com/mirmik/termin/blob/master/scripts/smoke-cpp-module-cascade-hot-reload) | После изменения зависимости модуль с компонентом снова загружается. Тип зарегистрирован, данные экземпляра сохранились |
| [Шейдеры редактора](https://github.com/mirmik/termin/blob/master/scripts/smoke-sdk-editor-shaders) | В новом проекте появились исходники `.slang` и результаты `.glsl` для OpenGL, включая цветокоррекцию и преобразование для вывода на экран. В журнале нет известных ошибок компиляции |
| [Окно на Xvfb](https://github.com/mirmik/termin/blob/master/scripts/smoke-editor-virtual-display) | MCP видит нужный проект и сцену. В графе есть цель редактора. Получены два непустых снимка, ресурса `color+widgets` и окна. Редактор штатно завершился |
| [Два редактора без окон](https://github.com/mirmik/termin/blob/master/scripts/smoke-editor-mcp-offscreen) | У двух процессов разные сеансы и проекты. Доступны команды, снимки Vulkan и редактирование конвейера. Один процесс закрыт по запросу, второй по `SIGINT`, оба убрали файлы сеансов |

Последнюю проверку стоит выбирать, когда меняется путь от командной
строки до [открытия проекта](https://mirmik.github.io/termin/termin-app/getting-started/).
Два редактора могут независимо отвечать на запросы, иметь разные PID
и разные адреса MCP и всё-таки показывать одну и ту же сцену.
Именно так вёл себя прежний запуск через общий `launch_project.json`.
Поэтому проверка сопоставляет каждый запущенный процесс с каталогом,
который передали именно ему. У каждого сеанса должен быть свой
`project_path`.

### Где откроется окно

Первые три сценария используют доступный сеанс рабочего стола.
Если переменные `DISPLAY` и `WAYLAND_DISPLAY` отсутствуют,
на Linux они обращаются к [обёртке Xvfb](https://github.com/mirmik/termin/blob/master/scripts/termin-editor-virtual-display).
Четвёртый сценарий всегда запускает собственный Xvfb. Пятый
вообще обходится без оконной системы.

Чтобы все оконные проверки этого профиля получили собственные Xvfb,
можно убрать из их окружения адреса действующих дисплеев.

```bash
env -u DISPLAY -u WAYLAND_DISPLAY -u WAYLAND_SOCKET -u XAUTHORITY \
  task test -- --process-smoke-only
```

Обёртке нужны `xvfb-run`, `Xvfb`, `xauth` и `glxinfo`.
Она выбирает X11 и запускает редактор с OpenGL на Mesa llvmpipe.
По умолчанию она запрашивает OpenGL 4.6 и GLSL 4.60. Сценарий шейдеров
явно задаёт 4.5 и 4.50. Проверке двух безоконных редакторов
по-прежнему нужен Vulkan.

В [каталоге проверок](https://github.com/mirmik/termin/blob/master/build-system/test-suites.json)
условие `virtual-display` записано только у четвёртого из этих пяти
сценариев. При отсутствии утилит он может попасть в пропущенные.
Остальные оконные проверки на машине без дисплея в этом случае
могут завершиться **ошибкой** при попытке поднять Xvfb.

## Что увидит программа после установки {#installed}

| Вопрос | Проверка |
| --- | --- |
| Скомпилируется ли внешний потребитель Core | `task smoke:installed`. По умолчанию берётся `sdk/`. Для отдельной установки на Linux — `SDK_PREFIX="$PWD/sdk-core" task smoke:installed` |
| Подключается ли отдельная графическая поставка | `task smoke:installed:graphics` на Linux. По умолчанию берётся `sdk-graphics/`. В проверку входят CMake, Python, шейдеры и [отрисовка галереи](embedding/gallery.md) через [scripts/smoke-graphics-showcase](https://github.com/mirmik/termin/blob/master/scripts/smoke-graphics-showcase) |
| Откуда загрузятся библиотеки после копирования каталога | `task smoke:relocated`. Проверяются состав поставки и [пути загруженных библиотек](embedding/move.md#origins) |
| Устанавливаются ли пакеты Graphics в чистый Python | `task package:graphics:python`. Создаёт и проверяет [свои дистрибутивы](embedding/graphics.md) для двух ABI. У этой операции есть собственные каталоги сборки и результата |
| Работает ли приложение .NET со сценой | `task smoke:avalonia-positioner`. [Модель каретки](embedding/positioner.md) и её отражение в элементах управления |
| Может ли другой процесс загрузить игровой пакет | На Linux у полного SDK в профиле `sdk-installed` есть [проверка плеера](https://github.com/mirmik/termin/blob/master/scripts/smoke-native-player-mcp.py). Она собирает приложение, читает состояние через MCP, получает PNG и запрашивает выход |

Внутри `task smoke:installed:graphics` работает [проверка галереи](https://github.com/mirmik/termin/blob/master/scripts/smoke-graphics-showcase).
Ей важны и содержимое кадра, и происхождение программы. Интерпретатор
должен находиться в проверяемой копии SDK. Импорт `termin.display`,
`termin.engine` и `termin.runtime` должен быть недоступен. В отчёте
ожидаются все двенадцать разделов галереи, в каждом — не меньше 256
пикселей, отличающихся от фона. Этого хватает, чтобы обнаружить пустой
кадр. Правильность формы и цвета по такому числу установить нельзя.

У `task smoke` две зависимости, `smoke:installed` и `smoke:relocated`.
У профиля `sdk-installed` свой состав. Например, на Linux для Full SDK
он проверяет перенос и плеер. Для Core и Graphics остаётся только перенос.
Так выглядят отдельные вызовы для двух уже собранных продуктов.

```bash
task test -- --process-smoke-only --process-smoke-profile=sdk-installed
task test -- --profile graphics --process-smoke-only
```

На Linux у Core и Graphics `--process-smoke-only` выбирает
`sdk-installed` по умолчанию. Обычный `--full` у этих двух продуктов
сам по себе такой проверки не добавляет.

## Где искать результат {#report}

[Сценарий Linux](https://github.com/mirmik/termin/blob/master/scripts/test/all.sh) пишет в
`build/process-smoke/<продукт>/<профиль проверки>/`.
У [Windows](https://github.com/mirmik/termin/blob/master/scripts/test/all.ps1) в пути отсутствует уровень продукта.
Внутри лежат план `expected.json`, журналы в `logs/` и отчёт
`execution-manifest.json`. В отчёте полезно посмотреть сразу
три поля — `executed`, `skipped` и `failed`. У CTest есть
[собственный отчёт](building/reports.md) с похожим именем.

Переменная `TERMIN_PROCESS_SMOKE_CAPABILITIES` **заменяет**
автоматически составленный список возможностей. В частности,
для проверки копии SDK нужны и `installed-sdk`, и `sdk-relocation`.
При отсутствии любого из этих условий проверка может быть
пропущена с успешным общим итогом. Для плеера требуются
`installed-sdk` и `virtual-display`.

`TERMIN_PROCESS_SMOKE_TIMEOUT` задаёт предел в секундах
для отдельной программы. По умолчанию это 900 секунд.
У программы бывают и собственные сроки ожидания, например
45 секунд на готовность MCP при перезагрузке модуля. Если процесс
уже завершился, причину стоит искать в конце журнала редактора.

## Сцена и D3D11 в Windows {#windows}

У общего [сценария PowerShell](https://github.com/mirmik/termin/blob/master/scripts/test/all.ps1) отдельные
процессы доступны для Full SDK. По умолчанию `--process-smoke-only`
выбирает `windows-d3d11-bound`. Под этим именем стоит
[проверка графического устройства](https://github.com/mirmik/termin/blob/master/scripts/validate-tgfx2-d3d11-bound-path.ps1)
с тестом `tgfx2_d3d11_smoke`. У неё есть собственная сборка.

Другая проверка требует установленной версии с D3D11, работающей
графической среды и отладочного слоя. Для неё возможность `d3d11`
нужно указать явно. В отдельном сеансе PowerShell вызов выглядит так.

```powershell
$env:TERMIN_PROCESS_SMOKE_CAPABILITIES = 'd3d11'
task test -- --process-smoke-only --process-smoke-profile=windows-d3d11
```

В этом профиле [редактор](https://github.com/mirmik/termin/blob/master/scripts/smoke-windows-d3d11-editor.py)
читает сцену и показывает результат на снимках графа и интерфейса.
[Нативный плеер](https://github.com/mirmik/termin/blob/master/scripts/smoke-windows-d3d11-player.py) получает
собранное приложение. В [SceneApp](https://github.com/mirmik/termin/blob/master/scripts/smoke-windows-d3d11-wpf-scene.py)
за вывод отвечает [мост WPF](embedding/wpf.md). Две последние
программы должны показать по тридцать кадров. Отдельно последнюю
проверку вызывает `task smoke:wpf-scene`.

## От текста шейдера до пакета

На Linux имена из этой таблицы можно ввести в
[сравнение двух реальных прогонов](building/reports.md).
Поиск находит и части имени. Например, по `backend_triangle` видны
варианты для двух графических API.

| Где искать расхождение | Имя в CTest |
| --- | --- |
| Знаки и метрики шрифтов, поле расстояний | `tgfx2_sdf_test` |
| Привязка ресурсов OpenGL | `tgfx2_opengl_bound_resource_set` |
| [Удаление контекста OpenGL под LeakSanitizer](analysis/2026-12-20-opengl-context-lsan.md) | `tgfx2_opengl_upload`, `tgfx2_opengl_resolve`, `tgfx2_opengl_ownership` |
| Линковка стадий GLSL 330, отказ `dispatch` и отрисовка холста | `termin_window_opengl33_tier` |
| Команды Vulkan и создание окна | `tgfx2_vulkan_smoke`, `tgfx2_vulkan_window` |
| Выдача треугольника через SDL в разных режимах | `termin_window_backend_triangle` |
| Пиксели, текст и отсечение в GUI | `termin_gui_native_renderer_pixel_smoke` |
| Исходники встроенных шейдеров | `termin_render_passes_builtin_shader_sources_test` |
| Простой проход и проход с материалом | `termin_render_passes_debug_triangle_pixel_smoke`, `termin_render_passes_color_pass_pixel_smoke` |
| Освещение по данным G-буфера | `termin_render_passes_standard_deferred_lighting_pass_` |
| Лучи камеры, глубина и [однородный туман](render/atmosphere.md) в HDR | `termin_render_passes_atmosphere_pixel_smoke` |
| Ограничитель частоты кадров | `termin_engine_frame_cadence_test` |
| Чтение [пакета приложения](engine/package.md) | `termin_runtime_package_loader_test` |

Для отчёта LSan после показа кадра есть [контрольная программа без движка для Lavapipe](diagnostics/lavapipe-lsan.md).

По другую сторону границы C++ есть [выборочные проверки Python](building/tests.md#glb).
Здесь приведены четыре независимых вызова для полного SDK.

```bash
task test:python -- graphics/termin-materials/tests/test_shader_parser.py engine/termin-voxels/tests/test_voxel_shader.py
task test:python -- graphics/termin-shader-runtime/tests/test_shader_tool_resolution.py editor/termin-app/tests/test_shader_tool_resolution.py
task test:python -- graphics/termin-gui-native/python/tests/test_gui_native.py engine/termin-engine/tests/test_engine_frame_limit.py
task test:python -- --full editor/termin-project-build/tests/test_runtime_package_exporter.py
```

[Атмосферу и свет в облаках](render/atmosphere-performance.md) можно
проверить на Vulkan в установленном SDK. Вариант с `--full` включает
сравнение с эталоном на границах геометрии, вход в облако, движение
теней, перемотку времени и восстановление цвета по глубине.

```bash
task test:python -- --full engine/termin-render-passes/tests/test_atmosphere_examples.py
```

Для приложений на других платформах есть свои проверки
[содержимого APK](platform/apk.md), [пары глаз](platform/stereo.md)
и [программы в браузере](web-runtime-browser-gate.md).

## Как узнать порядок показа кадров {#present}

У снимка текстуры есть принципиальное ограничение. Даже если программа
нарисовала все кадры в нужном порядке, между ней и зрителем ещё
остались очередь показа, оконная система и экран. Для наблюдения
снаружи служит [окно со счётчиком](https://github.com/mirmik/termin/blob/master/scripts/smoke-present-order).
Следующие две команды открывают окно на **текущем дисплее** Linux.
Каталог создаётся заново, поскольку при повторе с тем же префиксом
предыдущие файлы измерения будут заменены.

```bash
dir=$(mktemp -d)
TERMIN_BACKEND=vulkan task smoke:present-order -- --mode vsync --seconds 7 --fps 45 --output "$dir/vsync"
TERMIN_BACKEND=vulkan task smoke:present-order -- --mode immediate --seconds 7 --fps 45 --output "$dir/immediate"
```

В комплекте 256 заранее подготовленных текстур. Программа выбирает
следующую и вызывает [`window.present`](render/windows.md).
В файле `.ready` остаются запрошенный и полученный режимы, драйвер
и устройство. В `.csv` попадают полный номер кадра, время перед
вызовом и время после возврата в секундах от начала цикла.

Для сопоставления с журналом нужна **независимая запись окна**.
В верхнем ряду на изображении восемь бит. Белый квадрат означает
единицу, младший бит находится слева. Второй ряд должен быть
точным дополнением первого. Если это условие нарушено, отсчёт
придётся отбросить. Внизу виден ещё один ориентир — левый край
белой черты на координате `20 + 3 × номер` в пикселях при исходном
размере 800 × 400. В обоих случаях номер на экране берётся по модулю 256.

После 255 черта прыгает влево. В этом месте особенно просто принять
правильную последовательность за сбой. Если между отсчётами
было меньше 128 показов, разность можно вычислить так.

```python
def step(previous, current):
    return (current - previous + 128) % 256 - 128
```

У пары `255 → 0` результат `+1`, у `0 → 255` получится `−1`.
Пропуски и повторы возникают и при разных частотах захвата и вывода.
Если условие о числе показов неизвестно, одних восьми бит уже
недостаточно для выбора направления. На [двух записях одного окна](diagnostics/order.md)
можно посмотреть, как изменится результат, если читать счётчик реже.

У другого распространённого вопроса, чем занят редактор **между**
кадрами, есть отдельная [проверка простоя](editor-idle-smoke.md).
