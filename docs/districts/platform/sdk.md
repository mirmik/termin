# Где собирается приложение

В команде `sdk/bin/termin_builder build android-debug` запускается
программа для компьютера разработчика. В самом APK она окажется
бесполезной. Её работа закончится, когда появятся пакет игры,
скомпилированные шейдеры и журналы сборки, а Gradle выпустит
приложение. На телефоне откроется [Activity](../../platform/android.md).

[Район](../index.md) Platform не совпадает с [профилем SDK](../../build-system.md).
Настольная установка `full` даёт средства работы с проектами.
В неё можно добавить библиотеки для нескольких архитектур Android.
У браузерного плеера собственное дерево сборки.

## Три места, где стоит искать результат

| Продукт | Где он появляется по умолчанию | Для чего нужен |
| --- | --- | --- |
| Настольные инструменты из `task build` | `sdk/bin/termin_builder`, `sdk/bin/termin_shaderc`, `sdk/bin/termin_python` на Linux | Экспорт проекта, подготовка программ для графического устройства |
| [Библиотеки для Android](../../platform/android-build.md) из `task build:android` | `sdk/android/<ABI>/` | Сборка и запуск кода для телефона, эмулятора или Quest |
| [Плеер для страницы](../../platform/web-package.md) из `task build:web` | `build/web-core/bin/` | Модули для браузера, примеры и материалы для автономной страницы |

Для сборки Android нужны ещё SDK от Google, NDK, JDK и Gradle.
При сборке Web в `build/web-core-host-tools` сначала готовятся
инструменты, которые будут работать на машине сборки. Во второй
части [задачи](https://github.com/mirmik/termin/blob/master/scripts/build/web.sh) компилятор Emscripten выдаёт
код для wasm32. Для упаковки *своего проекта* через
`task package:web:project` нужен также настольный SDK с экспортёром.

## Одна установка на архитектуру

У телефона ARM64 и эмулятора x86-64 каталоги установки разные.
В каждой из двух проверенных установок есть `libtermin_android.so`,
`libtermin_openxr.so` и `libopenxr_loader.so`. В `lib/cmake/`
им соответствуют в том числе цели
[`termin_android::termin_android`](https://github.com/mirmik/termin/blob/master/platform/termin-android/CMakeLists.txt)
и [`termin_openxr::termin_openxr`](https://github.com/mirmik/termin/blob/master/platform/termin-openxr/CMakeLists.txt).

Внутри каталога отдельной ABI файл
`share/termin/android-capabilities.json` сообщает версию описания,
`abi`, `vulkan`, `openxr_headers` и `openxr_loader`.
Сводка для сборщика называется `termin-sdk-capabilities.json`
и лежит в корне установки Termin. Даже если все три флага истинны,
профиль `quest_openxr` примет только `arm64-v8a`. На эмулятор
рассчитан другой профиль.

| Что проверяем | Команда из корня проекта Termin на Linux |
| --- | --- |
| Инструменты для профиля | `sdk/bin/termin_builder capabilities android-debug --project test-projects/android-render-showcase --json` |
| Экспорт, компиляцию и упаковку для эмулятора | `sdk/bin/termin_builder build android-emulator-debug --project test-projects/android-render-showcase` |
| Тот же путь для гарнитуры | `sdk/bin/termin_builder build quest-debug --project test-projects/quest-openxr-showcase` |
| Содержимое уже собранного APK | [Сверка файлов, ABI и ресурсов](../../platform/apk.md) с помощью `inspect_apk.py` |

У мобильных профилей сборщика здесь конфигурация `debug`.
Она совместима с установкой нативных библиотек движка в `Release`.
Результат `capabilities` говорит о наличии средств сборки.
Даже [проверка без запуска](https://mirmik.github.io/termin/termin-app/build-checks/) ещё не требует,
чтобы Gradle собрал APK.

## Признаки успешного запуска

У [проверки Web](../../web-runtime-browser-gate.md) есть несколько
масштабов. `task test:web` использует Node. Из неё можно узнать,
сумеет ли модуль загрузиться и закрыть пакет без браузера.
`task test:web:browser` поднимает страницы в Chromium. А
`task test:web:viewer -- build/port-light/lit.html` запускает именно
собранную [страницу с пристанью](signal.md) без внешних ресурсов,
ждёт кадры и снимает холст для каждого способа вывода.

С мобильной частью похожее различие. Все три [образца APK](../../platform/apk.md)
здесь проверялись на Linux по результатам сборки. Проверить приход
касания, потерю поверхности, положение контроллеров и показ слоёв
на гарнитуре можно только с соответствующей средой исполнения.
Для этих проверок есть [разбор касания](../../platform/touch.md),
[диагностика пустой панели](../../platform/xr-blank.md) и
[запись кадра на Quest](../../diagnostics/quest.md).
