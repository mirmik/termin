# Отчёт LSan после показа кадра на Lavapipe

Если `tgfx2_vulkan_window` завершил кадры с `errors=0`, а при выходе
LSan показывает 256 + 56 + 56 байт в выгруженном модуле, повтори операцию
в [отдельном процессе без Termin](lavapipe_lsan.cpp). Пример рассчитан
на Linux, X11, один ICD Lavapipe и очередь 0 с поддержкой вывода.

Из корня репозитория запусти два варианта. Во втором случае линковщик
сохраняет зависимость от системного shaderc, хотя пример не вызывает
его функции. Такое различие важно для времени жизни динамических библиотек.

```bash
probe=$(mktemp -d)
for build in plain linked; do
    extra=()
    if [ "$build" = linked ]; then
        extra=(-Wl,--no-as-needed -lshaderc -Wl,--as-needed)
    fi
    g++ -std=c++17 -O1 -g -fno-omit-frame-pointer -fsanitize=address,undefined -no-pie \
        docs/diagnostics/lavapipe_lsan.cpp $(pkg-config --cflags --libs sdl2 vulkan) \
        "${extra[@]}" -o "$probe/$build" || exit 1
    for stage in empty present clear blit; do
        echo "$build/$stage"
        xvfb-run -a env SDL_VIDEODRIVER=x11 \
            VK_DRIVER_FILES=/usr/share/vulkan/icd.d/lvp_icd.json \
            VK_LOADER_LAYERS_DISABLE='~implicit~' \
            ASAN_OPTIONS=detect_leaks=1:fast_unwind_on_malloc=0 "$probe/$build" "$stage"
    done
done
```

`empty` создаёт swapchain и отправляет пустой командный буфер.
`present` получает изображение, меняет layout и показывает его.
`clear` ещё и очищает изображение, а `blit` копирует цвет из RGBA8
в BGRA8 sRGB со сменой формата. Перед уничтожением ресурсов пример
дожидается простаивания устройства и выводит `teardown complete` после
закрытия SDL. Для отдельной проверки корректности команд добавь к
`env` параметр `VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation`.

## Наблюдения по #4390

На Aurora с Mesa 26.x при выгрузке `libvulkan_lvp.so` получены
256 байт уже с пустой отправкой, в том числе при очистке с показом.
Blit добавляет два выделения по 56 байт. Отдельные пробы без SDL
воспроизвели те же 368 байт при blit или отрисовке треугольника.
Вариант без shaderc оставлял драйвер загруженным и отчёта не давал.
Уточнить поведение загрузчика можно, добавив к `env` параметр
`LD_DEBUG=files` и проверив строки о `NODELETE` и
`destroying link map` для `libvulkan_lvp.so`.

На AionShad с Mesa 25.2.8 оба варианта прошли все четыре режима
под ASan/UBSan с включённым LSan. Дополнительный запуск blit с
валидацией прошёл без ошибок. В той же конфигурации оконный тест
движка показал 938 кадров без ошибок валидации.

Эти измерения отделяют конкретные три выделения в драйвере от
завершения работы движка. При другой величине, стеке или конфигурации
снова сравни оба процесса. Отключать LSan или вводить подавления
для неизвестного модуля не требуется.
