# Что остаётся после удаления контекста OpenGL

В [восьмой серии проверок Graphics](2026-09-06-graphics-repair-pass-8.md)
три теста успешно проверили пиксели и время жизни ресурсов, а при выходе
LeakSanitizer сообщил об утечках. Для #2263 повторили создание и удаление
контекстов в отдельном процессе на SDL2 без Termin и GLAD. На NVIDIA через
X11 контроль с двумя контекстами воспроизвёл все девять выделений каждого
из трёх тестов. На Mesa llvmpipe через X11 оба варианта завершились чисто.

## Независимый контроль

На Linux нужны заголовки SDL2 и OpenGL. Соберите
[исходный файл](../diagnostics/opengl_context_leaks.cpp) из корня репозитория.
Число в аргументе задаёт количество пар окно–контекст. При нуле программа
только запускает и останавливает видеоподсистему SDL.

```bash
g++ -std=c++17 -g -O1 -no-pie -fsanitize=address,undefined -fno-omit-frame-pointer \
  docs/diagnostics/opengl_context_leaks.cpp -o /tmp/opengl-context-lsan -lSDL2 -lOpenGL
export ASAN_OPTIONS=detect_leaks=1:fast_unwind_on_malloc=0:malloc_context_size=28
export UBSAN_OPTIONS=halt_on_error=1

# Программный рендерер через X11
xvfb-run -a env SDL_VIDEODRIVER=x11 __GLX_VENDOR_LIBRARY_NAME=mesa \
  LIBGL_ALWAYS_SOFTWARE=1 /tmp/opengl-context-lsan 2

# Дисплей с доступным NVIDIA GLX
for n in 0 1 2 4; do
  env SDL_VIDEODRIVER=x11 __GLX_VENDOR_LIBRARY_NAME=nvidia /tmp/opengl-context-lsan "$n"
done
```

Для каждого контекста программа печатает `GL_RENDERER` и `GL_VERSION`,
выполняет `glClear` и `glFinish`, проверяет `glGetError`, вызывает
`SDL_GL_DeleteContext` и `SDL_DestroyWindow`. В конце вызывается `SDL_Quit`.
У окна короткий заголовок из ASCII. В этих запусках отдельный стек кодирования
заголовка из #2255 отсутствовал.

## Результаты X11

20 декабря 2026 года, AionShad, SDL 2.30.0, GeForce RTX 5090 с драйвером
595.99.02 и llvmpipe с LLVM 20.1.2, Mesa 25.2.8. Контроль запрашивал OpenGL
3.3 core. NVIDIA вернула 3.3.0, Mesa вернула 4.5 core. Тесты `tgfx2`
использовали OpenGL 4.5 для обоих профилей устройства.

| Процесс | Контекстов | Mesa, байт | NVIDIA, байт |
| --- | ---: | ---: | ---: |
| Только SDL | 0 | 0 | 0 |
| Контроль SDL + GL | 1 | 0 | 7 494 |
| Контроль SDL + GL | 2 | 0 | 13 090 |
| Контроль SDL + GL | 4 | 0 | 24 258 |
| Каждый из `tgfx2_opengl_upload`, `tgfx2_opengl_resolve`, `tgfx2_opengl_ownership` | 2 | 0 | 13 090 |
| `termin_window_opengl33_tier` | 1 | 0 | 5 584 |

У двух групп выделений разная зависимость от числа контекстов.

* **5 584 байта на контекст.** Вызов из SDL через `glXDestroyContext`
  в `libGLX_nvidia.so.0` приводит к двум прямым выделениям по 1 392 байта
  и одному косвенному на 2 800 байт в `libnvidia-glcore.so.595.99.02`.
  Для двух контекстов это ровно 5 568 прямых и 5 600 косвенных байт.
* **Около 1,9 КБ на процесс.** Во время `glXChooseVisual` библиотека
  `libnvidia-glcore` вызывает `dbus_bus_register`. В стеке видны
  `dbus_connection_send_with_reply_and_block` и `_dbus_message_loader_queue_messages`.
  В запуске с двумя контекстами это 184 прямых и 1 650 + 88 косвенных байт.
  Размер сообщения менялся между процессами.

Все три теста освобождают контекст, затем окно и вызывают `SDL_Quit`.
Вызова `SDL_Quit` в независимом процессе также оказалось недостаточно для
исчезновения обоих стеков. Оснований завершать глобальные соединения D-Bus
из графического устройства или менять порядок освобождения ресурсов Termin
по этим отчётам нет.

В тесте профиля 3.3 метод `SDLWindowSystem::close` освобождает графический
контекст и служебное окно. Жизненным циклом SDL в целом управляет приложение.
В этом процессе LSan показал только три выделения из `glXDestroyContext`.

## Почему offscreen выбирает другой драйвер

CTest задаёт для `termin_window_manager_live` переменные
`TERMIN_BACKEND=opengl` и `SDL_VIDEODRIVER=offscreen`. Этот драйвер SDL2
перечисляет устройства через EGL. Переменная `__GLX_VENDOR_LIBRARY_NAME`
управляет GLX и оставляет выбор EGL открытым. На проверенной машине даже с
`__GLX_VENDOR_LIBRARY_NAME=mesa LIBGL_ALWAYS_SOFTWARE=1` программа сообщила
о NVIDIA. Сначала проверьте фактический рендерер в журнале обоих процессов.

```bash
env SDL_VIDEODRIVER=offscreen __GLX_VENDOR_LIBRARY_NAME=mesa \
  LIBGL_ALWAYS_SOFTWARE=1 /tmp/opengl-context-lsan 1
env SDL_VIDEODRIVER=offscreen \
  __EGL_VENDOR_LIBRARY_FILENAMES=/usr/share/glvnd/egl_vendor.d/10_nvidia.json \
  /tmp/opengl-context-lsan 1
env SDL_VIDEODRIVER=offscreen LIBGL_ALWAYS_SOFTWARE=1 SDL_HINT_EGL_DEVICE=1 \
  __EGL_VENDOR_LIBRARY_FILENAMES=/usr/share/glvnd/egl_vendor.d/50_mesa.json \
  /tmp/opengl-context-lsan 1
```

Имена файлов GLVND и номер устройства зависят от машины. В последнем
примере номер 1 соответствовал llvmpipe. Без выбора программного устройства
Mesa пыталась открыть аппаратную карту NVIDIA и обе программы падали
в `driCreateNewScreen3` до создания контекста.

| Выбор EGL | Рендерер | Контроль SDL, байт | `termin_window_manager_live`, байт |
| --- | --- | ---: | ---: |
| Оба поставщика, GLX направлен на Mesa | NVIDIA | 2 170 | 2 170 |
| Только NVIDIA | NVIDIA | 1 922 | 1 922 |
| Только Mesa, устройство 1 | llvmpipe | 3 184 | 248 |

Здесь 1 922 байта приходятся на D-Bus из `libnvidia-eglcore`.
Ещё 104 прямых и 144 косвенных байта относятся к перечислению устройств
в `libEGL_mesa` и `drmGetDevices2`. Они возникают и при выборе NVIDIA,
если загрузчику доступны оба поставщика. В самостоятельном контроле Mesa
дополнительно видны 2 680 байт в `libEGL_mesa` и 256 байт в `libgallium`.
При выгрузке EGL до проверки LSan часть имён пропадает. Для сопоставления
адресов с библиотеками повторите тот же запуск с
`LD_DEBUG=files LD_DEBUG_OUTPUT=/tmp/opengl-loader` и сверьте адреса
в отчёте с полями `base` и `size` из файла загрузчика того же процесса.

## Как проверять изменения

Соберите графический профиль с инструментированными библиотеками и тестами
в отдельном каталоге. Сохраните параметры санитайзеров из первого примера.
Общий прогон захватывает и отдельный случай offscreen, поэтому проверяйте
также итог целевых тестов X11. Для сравнения offscreen с конкретной строкой
таблицы передайте в первую команду `xvfb-run` соответствующие переменные EGL.

```bash
export BUILD_DIR="$PWD/build/bugs-2263-asan"
export CFLAGS='-fsanitize=address,undefined -fno-omit-frame-pointer'
export CXXFLAGS="$CFLAGS"
export LDFLAGS='-fsanitize=address,undefined'
xvfb-run -a env SDL_VIDEODRIVER=x11 __GLX_VENDOR_LIBRARY_NAME=mesa LIBGL_ALWAYS_SOFTWARE=1 \
  task test:cpp -- --profile graphics --no-vulkan --window-tests --no-python --debug
xvfb-run -a env SDL_VIDEODRIVER=x11 __GLX_VENDOR_LIBRARY_NAME=mesa LIBGL_ALWAYS_SOFTWARE=1 \
  ctest --test-dir "$BUILD_DIR" -V \
  -R '^(tgfx2_opengl_(upload|resolve|ownership)|termin_window_opengl33_tier)$'
```

На этой машине в сборке Debug с ASan и UBSan все четыре выбранных теста
прошли под Xvfb с llvmpipe. В общем прогоне с выбором Mesa и устройства 1
для EGL из 144 тестов прошли 136, пропущены семь. Единственный сбой дал
`termin_window_manager_live` с описанными выше 248 байтами.

На Mesa через X11 требуйте успешного завершения каждого выбранного теста
без пропусков и диагностик санитайзеров. На NVIDIA и в offscreen сохраняйте
код выхода и стек LSan, рядом запускайте контроль в той же среде. Ошибка
LSan остаётся ошибкой прогона. Любой дополнительный стек или изменение
зависимости от числа контекстов требует отдельного разбора. Не отключайте
проверки утечек и ODR и не подавляйте сообщения целых библиотек.
