# Сборка для Android и Quest

В создании мобильной игры участвуют две машины. На одной запускаются
`termin_builder` и компилятор шейдеров. На другой будут работать
движок и сама игра. Поэтому в одном каталоге `sdk` вполне уместны
`bin/termin_shaderc` для Linux и `android/arm64-v8a/lib/libtermin_engine.so`
для телефона.

В приложении на Quest тоже есть эта библиотека. У него другая точка
входа и особые требования к [начальной сцене](apk.md).
Оба приложения получают сцены из [пакета ресурсов](../engine/package.md)
и используют Vulkan.

При сборке из редактора команда Build сохраняет текущую сцену и
использует каталог открытого проекта. Материалы, которые ещё не
загружались, запрашиваются через этот каталог. Он остаётся доступен
сцене и после ошибки сборки. При отдельном запуске `termin_builder`
загружает ресурсы проекта и освобождает их по завершении.

## Два SDK и один NDK

Под именем «Android SDK» в настройках встречаются два разных каталога.
Отличить их можно по следующему уровню пути.

| Что ищет сборщик | Пример содержимого | Где задаётся |
| --- | --- | --- |
| Android SDK от Google | `platforms/android-35`, `build-tools`, `platform-tools` | `ANDROID_HOME` |
| Android NDK, в том числе компилятор | `build/cmake/android.toolchain.cmake` | `ANDROID_NDK_HOME` |
| Библиотеки Termin для всех установленных ABI | `arm64-v8a/lib`, `x86_64/lib` | `TERMIN_ANDROID_SDK_ROOT`, обычно `sdk/android` |
| Инструменты Termin на машине сборки | `bin/termin_builder`, `bin/termin_shaderc` | `TERMIN_SDK`, обычно `sdk` |

Пути можно хранить и в [пользовательских настройках](https://mirmik.github.io/termin/termin-app/build-checks/).
Переносимая часть [профиля](https://mirmik.github.io/termin/termin-app/build-profiles/) задаёт платформу,
ABI, номер API для NDK и содержание игры. Пути к установленным
компиляторам в проект не входят.

### Как собрать Android-версию библиотек Termin {#откуда-берутся-библиотеки}

`task build` готовит настольный SDK. Отдельная задача `task build:android`
выполняет кросс-компиляцию библиотек движка на Linux. Core собирается
из того же дерева. Отдельный префикс установки и отдельный рабочий каталог
CMake нужны **для каждой ABI**.

```bash
task build:android -- --abi arm64-v8a --platform android-26 \
    --ndk "$ANDROID_HOME/ndk/27.2.12479018"
```

В этой команде `--ndk` указывает корень установленной версии NDK. Без
аргумента задача проверяет `ANDROID_NDK_HOME`, затем `ANDROID_NDK_ROOT`,
затем `Build/androidNdkRoot`. Значения по умолчанию для архитектуры
и платформы — `arm64-v8a` и `android-26` при пустых `ANDROID_ABI` и
`ANDROID_PLATFORM`. Для сборки под [эмулятор](../android-emulator-vulkan.md)
в той же команде меняется `--abi` на `x86_64`.

| Параметр задачи | Назначение |
| --- | --- |
| `--build-dir` | Дерево CMake. По умолчанию `build/android/<ABI>` |
| `--prefix` | Каталог установки **одной** ABI. По умолчанию `sdk/android/<ABI>`. Последнее имя должно совпасть с ABI |
| `--debug`, `--release` | Конфигурация нативных библиотек. По умолчанию `Release` |
| `--no-install` | Закончить после компиляции. Состав установленного SDK не изменится |

Здесь особенно легко ошибиться на один каталог. Для установки ARM64
`--prefix` заканчивается на `android/arm64-v8a`, а для упаковки той же
игры `--android-sdk-root` указывает на `android`. Имя архитектуры добавит
сборщик APK.

Установщик пишет `share/termin/android-capabilities.json` в каталог
архитектуры. Поля `abi`, `vulkan`, `openxr_headers` и `openxr_loader`
описывают результат сборки и наличие загрузчика. В корне SDK появляется
сводный `termin-sdk-capabilities.json`. Отдельная установка Android
может существовать раньше настольной части. В таком случае в сводке
ещё нет `platforms.desktop` и локального компилятора шейдеров.

Если перенести только подкаталог `android/` в готовый настольный SDK,
в сводке останется прежний список платформ. `termin_builder` в таком
случае может отвергнуть уже лежащую на диске ABI. Повторная установка
через `task build:android` в этот SDK обновляет общую сводку.

## Где начинается APK

У [Android Render Showcase](https://github.com/mirmik/termin/blob/master/test-projects/android-render-showcase/project_settings/build_profiles.json)
два профиля одной игры. У [Quest OpenXR Showcase](https://github.com/mirmik/termin/blob/master/test-projects/quest-openxr-showcase/project_settings/build_profiles.json)
один профиль со своей сценой.

| Профиль | `target.kind` | `abi` | Каталог в проекте |
| --- | --- | --- | --- |
| `android-debug` | `android` | `arm64-v8a` | `dist/android` |
| `android-emulator-debug` | `android` | `x86_64` | `dist/android-emulator` |
| `quest-debug` | `quest_openxr` | `arm64-v8a` | `dist/quest` |

Для обоих видов цели `ndk_api` — целое от 26. Для `quest_openxr`
схема профиля допускает только `arm64-v8a`, даже если загрузчик
OpenXR нашёлся и в сборке `x86_64`. Ни поддержка ABI в сводке,
ни номер `ndk_api` в файле проекта не обновляют установленную
копию движка. После изменения библиотек их нужно снова собрать
для нужной архитектуры.

```bash
./sdk/bin/termin_builder capabilities android-debug \
    --project test-projects/android-render-showcase --json
./sdk/bin/termin_builder build android-debug \
    --project test-projects/android-render-showcase
./sdk/bin/termin_builder build quest-debug \
    --project test-projects/quest-openxr-showcase
```

Первая команда проверяет местные инструменты. Вторая и третья
экспортируют сцены, готовят программы для Vulkan, вызывают Gradle
и находят APK по его `output-metadata.json`. Сборщик сверяет
`applicationId` с [настройками приложения](https://mirmik.github.io/termin/termin-app/project-settings/).
Готовый APK лежит в `apk/`, распакованная игра в `package/`,
вывод сборки в `logs/`. Имена файлов и содержимое архивов разобраны
[на трёх собранных приложениях](apk.md).

### Что значит debug

Нативные библиотеки в режиме `Release` вполне могут работать в отладочном
APK. Вариант APK определяет Gradle. Для приведённых профилей это
`assembleDebug`. Оба проекта Gradle задают `minSdk 26`, `targetSdk 35`,
`compileSdk 35`, CMake 3.22.1 и уровень языка Java 17. Сборки здесь
проверены с Gradle 8.10.2, Android Gradle Plugin 8.7.3 и NDK 27.2.12479018.

**Сборка по мобильному профилю пока принимает только `configuration: "debug"`.**
В опыте с теми же двумя проектами и `release` проверка `capabilities`
ответила `buildable: true`, а `build --dry-run` вернул 0. При настоящем
`build` оба профиля остановились с кодом 2 на поле `configuration`,
до запуска Gradle. То же произошло с `dev`. Это граница между
[проверкой инструментов и проверкой запроса](https://mirmik.github.io/termin/termin-app/build-checks/).
У мобильного профиля пока должны быть пустыми и списки проектных
модулей и зависимостей Python. На устройстве нет интерпретатора из SDK.

## Упаковка готового каталога

У задач `task build:android:apk` и `task build:quest` исходной точкой
служит уже подготовленный каталог. Например, после экспорта Quest
следующая команда использует его повторно.

```bash
task build:quest -- \
    --assets-dir test-projects/quest-openxr-showcase/dist/quest/package \
    --application-id org.termin.testprojects.questopenxrshowcase
```

Идентификатор можно передать и через `TERMIN_ANDROID_APPLICATION_ID`,
каталог — через `TERMIN_OPENXR_ASSETS_DIR`. Относительный путь
отсчитывается от рабочего каталога команды. В отличие от профиля,
эта команда не переносит из проекта название приложения и номер
версии. За них отвечают `--app-label`, `--version-code`, `--version-name`.
Результат остаётся в дереве Gradle под `build/android-gradle-openxr`.
Флаг `--install` запрашивает установку на устройство. Аргумент
`--launch` включает установку.

У обычного Android допустимо опустить `--assets-dir`. Тогда в APK
попадёт встроенная сцена `AndroidSmoke` из
[platform/termin-android/assets](https://github.com/mirmik/termin/blob/master/platform/termin-android/assets/manifest.json).
Оболочка делает рабочую копию каталога, при необходимости дополняет
её встроенными шейдерами и проверяет пакет. Для Quest каталог обязателен.
В `AndroidSmoke` нет стереоцели и начала отсчёта гарнитуры.

Обе задачи понимают `--variant debug` и `--variant release`.
Для выпуска действуют отдельные [настройки подписи](../build-system.md).
`--sdk-root` в этих двух командах указывает на **общий каталог всех ABI**
`sdk/android`. Проект Gradle для телефона пишет в `build/android-gradle`.
Пока один такой проект собирается, второй запуск того же проекта в
этом дереве может заменить его промежуточные файлы и метаданные.

[Задачи сборки](https://github.com/mirmik/termin/blob/master/taskfiles/build.yml) ·
[Кросс-компиляция](https://github.com/mirmik/termin/blob/master/scripts/build/android.sh) ·
[Состав SDK](https://github.com/mirmik/termin/blob/master/core/termin-build-tools/termin_build/sdk_capabilities.py) ·
[Проверка профиля](https://github.com/mirmik/termin/blob/master/editor/termin-project-build/python/termin/project_build/profile_requests.py) ·
[Поиск APK](https://github.com/mirmik/termin/blob/master/editor/termin-project-build/python/termin/project_build/android_apk_pipeline.py)
