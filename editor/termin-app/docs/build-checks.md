# Что проверяет сборщик

Отчёт `buildable: true` говорит о готовности инструментов на этой
машине. Его можно получить и для проекта, у которого нет первого
уровня. Существование файла сцены проверяется позже, перед началом
сборки. Содержимое станет известно ещё позже, при экспорте.

## Как собрать проект из командной строки {#пять-запросов-об-одном-профиле}

Сборка проекта через `termin build` использует [профиль](build-profiles.md).
Чтобы сначала проверить параметры и инструменты, пройдите путь от
списка профилей до пробного запуска с `--dry-run`.

```bash
termin profiles
termin profile linux-dev
termin builder capabilities linux-dev --json
termin build linux-dev --dry-run
termin build linux-dev
```

Первые две команды читают [файл профилей](build-profiles.md).
Первая печатает имена и типы целей. Вторая показывает, например,
во что превратились относительные пути к сцене и каталогу сборки.
Третья проверяет окружение. Четвёртая сводит сведения о запросе
и машине в один отчёт. Только пятая создаёт приложение. Если в проекте
настроен [генератор ресурсов](source-player.md#prepare-resources),
эта команда выполнит его до проверки файлов сцен. Ошибка генератора
останавливает сборку до очистки предыдущей поставки.

Команды ищут ближайший каталог с `.terminproj`, поднимаясь от
текущего места или от пути `--project`. Есть тонкость у `--profiles`.
Без него сборщик открывает `project_settings/build_profiles.json`
в корне найденного проекта. Явный относительный путь к файлу
профилей отсчитывается от **текущего каталога процесса**. Сцены
внутри найденного файла по-прежнему указаны от корня проекта.

## Когда проверка проходит

В опыте с [портом](orientation-cube.md) каждый раз менялось одно
условие. На Linux с установленным SDK и рабочим `termin_shaderc`
получились следующие ответы. В последних двух столбцах приведён код
завершения процесса.

| Изменение | `capabilities` | `build --dry-run` | `build` |
| --- | --- | --- | --- |
| Исходный профиль | `true` | 0 | 0 |
| Удалён файл первой сцены | `true` | 0 | 2 |
| К списку сцен добавлен отсутствующий файл | `true` | 0 | 2 |
| В `resources.include` записана строка `*.png` | `true` | 0 | 2 |
| В `--shader-compiler` указан несуществующий файл | `false` | 0 | 2 |
| Выбрана настольная сборка для Windows с D3D11 | `false` | 0 | 2 |
| У одного куба указан отсутствующий меш при `strict` | `true` | 0 | 1 |

Когда `entry_scene` вообще не входит в `scenes`, ошибку выдаёт
уже загрузчик профиля. До проверки инструментов дело не доходит.
Другой важный случай — последняя строка. Экспортёр начал работу
и успел очистить каталог предыдущей сборки. После неудачного
обновления в нём может остаться часть **новой** поставки.

У `--dry-run` существенна строка `Local capabilities`. Код 0 означает,
что удалось подготовить и напечатать запрос. Слова `unavailable`
и список причин вполне совместимы с нулевым кодом.

## Машиночитаемый отчёт

У `termin builder capabilities NAME --json` другая договорённость.
После успешного чтения профиля ответ идёт в стандартный вывод.
При `buildable: true` код равен 0, при `false` — 2. Поэтому при
автоматической проверке полезен и вывод процесса, вернувшего 2.

| Поле | Смысл |
| --- | --- |
| `profile`, `target` | Имя профиля и вид цели |
| `context` | Разрешённые пути к инструментам, включая `null` у неизвестных значений |
| `buildable` | Удовлетворены требования этой цели |
| `diagnostics` | Массив причин отказа. У каждой есть `code`, `path` и `message` |

Например, для явно заданного отсутствующего компилятора код причины —
`capability.shader_compiler.invalid`, а путь — `toolchain.shader_compiler`.
Для профиля Windows на машине из опыта было сразу три причины.
Не подошли ОС машины и цель SDK, среди доступных программ не оказалось
FXC. Для сборки Linux отсутствие FXC не имело значения.

Ошибки разбора аргументов и [самого документа](build-profiles.md)
могут прервать команду **до** формирования JSON. Диагностика в этом
случае идёт в `stderr`. У неподдерживаемого типа цели даже свой код
выхода 3. Содержимое `context` может раскрывать пути на машине сборки,
что стоит учесть при публикации отчёта.

## Где задано местонахождение инструментов

Каждый путь выбирается отдельно. Выше всего приоритет явного параметра
команды, затем переменной окружения, затем сохранённого выбора
пользователя. Начальные значения определяются по установке SDK.
Для оставшихся пробелов сборщик ищет программы в известных каталогах
и в `PATH`.

| Назначение | Параметр `build` и `capabilities` | Переменная окружения в порядке поиска |
| --- | --- | --- |
| Установка Termin | `--sdk-root` | `TERMIN_SDK` |
| Дерево исходников Termin | `--termin-root` | `TERMIN_ROOT` |
| Библиотеки Termin для Android | `--android-sdk-root` | `TERMIN_ANDROID_SDK_ROOT` |
| Android SDK | `--android-home` | `ANDROID_HOME`, `ANDROID_SDK_ROOT` |
| Android NDK | `--android-ndk-root` | `ANDROID_NDK_HOME`, `ANDROID_NDK_ROOT` |
| JDK | `--java-home` | `JAVA_HOME` |
| Компилятор шейдеров Termin | `--shader-compiler` | `TERMIN_SHADERC` |
| Компилятор D3D11 | `--fxc` | `TERMIN_FXC` |
| Сборка APK для Android | `--android-build-script` | `TERMIN_ANDROID_BUILD_SCRIPT` |
| Сборка APK для Quest | `--quest-openxr-build-script` | `TERMIN_QUEST_OPENXR_BUILD_SCRIPT` |
| Программа Gradle | `--gradle` | `GRADLE_BIN` |
| Связь с устройством | `--adb` | `ADB` |

Пользовательские настройки доступны в редакторе через **Edit → Settings…
→ Build Toolchain**. Они хранятся вместе с остальными предпочтениями
в `termin/settings.json` в каталоге `XDG_CONFIG_HOME` (обычно
`$HOME/.config`) или `APPDATA` в Windows. Имена ключей начинаются
с `Build/`. Благодаря этому выбор NDK можно поменять для всех
местных проектов одним действием. В файле профилей пути с этой
машины не появятся.

[Обработка команд](https://github.com/mirmik/termin/blob/master/editor/termin-cli/src/termin_builder.cpp) ·
[Порядок проверок](https://github.com/mirmik/termin/blob/master/editor/termin-project-build/python/termin/project_build/profile_build.py) ·
[Требования к содержимому](https://github.com/mirmik/termin/blob/master/editor/termin-project-build/python/termin/project_build/profile_requests.py) ·
[Отчёт](https://github.com/mirmik/termin/blob/master/editor/termin-project-build/python/termin/project_build/capability_reports.py) ·
[Поиск инструментов](https://github.com/mirmik/termin/blob/master/editor/termin-project-build/python/termin/project_build/toolchains.py) ·
[Ключи настроек](https://github.com/mirmik/termin/blob/master/editor/termin-project-build/python/termin/project_build/user_settings.py) ·
[Сборка из редактора](build-editor.md)
