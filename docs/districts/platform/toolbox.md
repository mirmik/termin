# Три пакета Platform

Одни и те же 120 544 байта описания пристани приехали на телефон
внутри APK, на настольную машину в каталоге `package`, а на страницу
внутри HTML вместе с браузерным плеером. Между чтением этих байтов
и первым кадром у приложений разная работа.

| Пакет | Назначение |
| --- | --- |
| [`termin-android`](https://github.com/mirmik/termin/tree/master/platform/termin-android) | [`TerminActivity`](https://github.com/mirmik/termin/blob/master/platform/termin-android/platform/app/src/main/java/org/termin/android/TerminActivity.java), переход через JNI, [`termin_android_initialize` и `termin_android_render_frame`](https://github.com/mirmik/termin/blob/master/platform/termin-android/include/termin/android/bootstrap.h). Поверхность Android, кадр Vulkan, плотность и [касания](../../platform/android-input.md) |
| [`termin-openxr`](https://github.com/mirmik/termin/tree/master/platform/termin-openxr) | [`ANativeActivity_onCreate`](https://github.com/mirmik/termin/blob/master/platform/termin-openxr/platform/app/src/main/cpp/termin_openxr_native_activity.cpp), [`termin::openxr`](https://github.com/mirmik/termin/blob/master/platform/termin-openxr/include/termin/openxr/openxr_runtime.hpp), сеанс гарнитуры, две проекции, [пространства отсчёта](../../platform/xr-space.md) и контроллеры |
| [`termin-web-core`](https://github.com/mirmik/termin/tree/master/platform/termin-web-core) | [Код Wasm](https://github.com/mirmik/termin/blob/master/platform/termin-web-core/src/web_core.cpp), [`TerminWebHost`](../../platform/web-host.md), события DOM, WebGPU и WebGL2, [графики](../../platform/web-charts.md) и сборка автономного HTML |

Слово `smoke` в имени метода OpenXR легко сбивает с толку.
В этой версии [`start_android_scene_smoke`](../../platform/quest.md)
запускает поток исполнения сцены, а `stop_android_color_smoke()`
останавливает и его. В Web тоже есть несколько похожих имён.
`termin-web-core.mjs` — оболочка, написанная для страницы.
`termin_web_core.mjs` с подчёркиваниями — работа загрузчика Emscripten.
Этот файл идёт с `termin_web_core.wasm`.

## Что совпало в трёх поставках

У [настольной открытки](../../engine/reader.md) 132 записи.
В `assets/` телефонного APK оказалось тоже 132 файла. При сравнении
путей и содержимого сошлись **130**. Файл `modules/modules.json`
есть только в настольной поставке, `fonts/DroidSans.ttf` — только
в APK. Два `manifest.json` носят одно имя, а содержимое разное.
В том числе запись требований к платформе. Скомпилированные программы
Vulkan совпали.

В [пакете браузера](../../platform/web-package.md) 187 записей.
При сравнении всех трёх поставок остались **26 общих файлов**
на 172 331 байт. Среди них `scenes/Scenes/Port.scene.json`,
сетка куба и исходные тексты встроенных шейдеров. Программные
интерфейсы графики у браузера другие. В том месте, где Android
и Linux получили SPIR-V, для страницы подготовлены WGSL и GLSL.

[Программа сравнения](compare.py) читает каталог, контейнер,
встроенный в HTML пакет и содержимое `assets/` в APK. В HTML
она не учитывает плеер, в APK — библиотеки `lib/`. Сравнение
идёт по байтам после распаковки. Скрипту из корня репозитория
нужны стандартный Python и сами файлы доверенных сборок.

```bash
python3 -I docs/districts/platform/compare.py \
    docs/engine/postcard/port.trpkg build/port-light/lit.html
```

Первые два файла можно взять из [примера для Linux](../../engine/postcard.md)
и [опыта со светом](signal.md). Для третьего к тому же проекту
добавлен [профиль Android](https://github.com/mirmik/termin/blob/master/test-projects/android-render-showcase/project_settings/build_profiles.json)
с заменой обоих путей `Scenes/Main.scene` на `Scenes/Port.scene` в
`android-debug`. Полученный `dist/android/apk/Port-debug.apk` можно
передать третьим аргументом. Числа относятся к этим сборкам.
Для поиска причины расхождения в своей игре начинать удобнее с первой
выводимой контрольной суммы. Она относится к файлу входной сцены.
