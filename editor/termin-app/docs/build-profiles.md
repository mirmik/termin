# Профили сборки

Из одного проекта можно выпустить экскурсию по порту и приложение
для тренировки швартовки. Экскурсия начинается на берегу, тренажёр —
в рубке. Геометрия пристани у них общая. Кабина, органы управления
и код тренажёра нужны только второму приложению.

Профиль сборки задаёт состав одного такого продукта. У него есть
целевая платформа, начальная сцена, набор доступных уровней и условия
исполнения. Несколько профилей живут рядом, по умолчанию в
`project_settings/build_profiles.json`. Для выбора служит ключ внутри
объекта `profiles`, например `linux-dev`.

```json
{
  "version": 2,
  "profiles": {
    "linux-dev": {
      "target": {"kind": "desktop", "os": "linux", "arch": "x86_64"},
      "configuration": "dev",
      "content": {
        "entry_scene": "Scenes/Port.scene",
        "scenes": ["Scenes/Port.scene"],
        "modules": [],
        "python": {"requirements": []},
        "resources": {"policy": "strict", "include": []}
      },
      "runtime": {
        "backends": ["vulkan"],
        "python_package_policy": "minimal_strict"
      },
      "output_dir": "dist/linux"
    }
  }
}
```

[Этот профиль](launch/build_profiles.json) использован для сборки
[пристани](orientation-cube.md) из файла `Scenes/Port.scene`.
Пять [ресурсов в манифесте](project-build-manifest.md) обеспечивают
все сорок три окрашенные детали. В исходном проекте рядом со сценой
остался ещё один уровень. В приложение он не вошёл.

## Что определяет состав

Логика игры может отправить игрока на другой уровень по имени файла,
сконструированному лишь в момент перехода. Собрать все сцены по
ссылкам из первой в этом случае невозможно. Поэтому `content.scenes`
явно задаёт полный список сцен. Он не может быть пустым.

| Поле `content` | Назначение |
| --- | --- |
| `entry_scene` | Путь к первой сцене от корня проекта. Обязателен и должен входить в `scenes` |
| `scenes` | Массив относительных путей. Каждая сцена попадёт в пакет со своим ключом |
| `modules` | Имена модулей проекта для настольной поставки. Зависимости будут включены автоматически |
| `python.requirements` | Дополнительные требования к дистрибутивам Python в настольной поставке |
| `resources.policy` | `strict` по умолчанию либо `dev_smoke` |
| `resources.include` | Для настольной поставки — пути к файлам `*.resources.json` от корня проекта |

Последние четыре поля можно опустить. Все три необязательных списка
тогда пусты. Значения в каждом списке должны быть непустыми
и уникальными. У путей учитывается нормализация. Например,
`Scenes/./Port.scene` и `Scenes/Port.scene` будут повтором.

Например, для [генератора диалога](source-player.md#prepare-resources)
задайте `"resources": {"include": ["story.resources.json"]}` внутри
`content`. В самом `story.resources.json` запишите
`{"json_files": ["story.json"]}`. Сборщик проверит полученный JSON
и сохранит его в [пакете](https://mirmik.github.io/termin/engine/reader/)
под ключом `data/story.json`.

Список модулей содержит **имена из дескрипторов**. Если `keeper`
зависит от `signals`, достаточно указать `["keeper"]`. На настольной
платформе при выборе [контроллера мира](project-settings.md) корнем
загрузки становится ещё и его модуль. Отдельно указывать все сцены,
в которые намерен переходить контроллер, всё равно нужно.

У `strict` и `dev_smoke` есть конкретное различие. Когда экспортёр
не смог получить меш или материал из файлов и реестров, для `strict`
это ошибка. В `dev_smoke` он вправе выпустить подставную геометрию
или материал и записать предупреждение. Этим разрешением не охвачены
произвольные отсутствующие данные и неизвестные компоненты.
И даже `strict` не проверяет все строки, по которым игровой код
когда-нибудь попробует получить ресурс.

## Платформа и графика

У каждого профиля есть поле `configuration`. Схема знает `dev`,
`debug` и `release`. Сборка APK через профиль пока допускает только
`debug`. Настольный упаковщик использует уже собранные библиотеки
и плеер выбранного SDK. Переключение конфигурации профиля само
по себе их не перекомпилирует.

| `target.kind` | Другие поля `target` | Графика |
| --- | --- | --- |
| `desktop` | `os` равна `linux` или `windows`, `arch` равна `x86_64` | Обязательный непустой список `runtime.backends` |
| `android` | `abi` равен `arm64-v8a` или `x86_64`, `ndk_api` — целое от 26 | Vulkan |
| `quest_openxr` | `abi` равен `arm64-v8a`, `ndk_api` — целое от 26 | Vulkan и OpenXR |

Настольная сборка должна соответствовать машине сборки и установленному
SDK. В `runtime.backends` допустимы `vulkan`, `opengl`, `opengl330`,
а для Windows ещё и `d3d11`. Порядок задаёт приоритет при запуске.
Для **каждого** запрошенного варианта сборщик готовит свои
[артефакты шейдеров](https://mirmik.github.io/termin/render/artifacts/). Добавив D3D11 вторым,
разработчик тем самым обязуется предоставить компилятор FXC уже
во время сборки.

Второе поле `runtime` настольного профиля —
`python_package_policy`. Начальное значение `minimal_strict` означает
отбор дистрибутивов для плеера с проверкой зависимостей.
У `sdk_broad_copy` в поставку входит широкий набор пакетов SDK.

Для двух мобильных целей объект `runtime` опускается. Указывать
проектные модули, контроллер мира и дополнительные требования Python
в такой сборке пока нельзя. Например, содержимое `target` для
гарнитуры может выглядеть так.

```json
{"kind": "quest_openxr", "abi": "arm64-v8a", "ndk_api": 29}
```

Выбор установленной ABI, устройство APK и разные варианты запуска
описаны в [разделе об Android и Quest](https://mirmik.github.io/termin/platform/android-build/).

## Куда попадёт приложение

По умолчанию к [`build_output_dir` проекта](project-settings.md)
добавляется имя профиля. При исходных настройках `linux-dev` без
`output_dir` попал бы в `dist/linux-dev`. С настройкой проекта
`"build_output_dir": "Out/Apps"` получится `Out/Apps/linux-dev`.
Папка в профиле, если она задана, отсчитывается **от корня проекта**.
Так, `"output_dir": "Out/Apps/coast"` даст именно `Out/Apps/coast`.
Путь `"coast"` в этом примере лежит вне разрешённого каталога,
и предварительная проверка остановит сборку.

Пути в самом файле профилей относительные, без `..` и без ссылки
на корень проекта как результат. Для переносимых профилей удобно
записывать их с `/`. Имена сцен со вложенными каталогами сохраняют
смысл при переносе приложения.

**Папка результата целиком принадлежит сборщику.** Настольная сборка
очищает её до экспорта. Двум профилям нужны разные каталоги,
если оба результата должны оставаться доступными. При дублировании
профиля явно заданный `output_dir` копируется вместе с остальными
полями. После переименования такого профиля обе версии по-прежнему
могут писать в одно место.

## Что проверяет чтение файла

У документа версия 2. Загрузчик разбирает все профили и отклоняет
неизвестные ключи. Из-за неправильного поля в `quest` может отказать
и команда `termin profile linux-dev`. При этом синтаксически верный
путь к отсутствующей сцене позволяет прочитать профиль и даже получить
положительный [отчёт о наличии инструментов](build-checks.md).

В Python функции и классы доступны из `termin.project_build`.

```python
from pathlib import Path
from termin.project_build import BuildProfileStore, compile_profile_build_request

root = Path.cwd()
profiles = BuildProfileStore.load(root, root / "project_settings/build_profiles.json")
profile = profiles.get_profile("linux-dev")
request = compile_profile_build_request(profile)
print(profile.content.entry_scene)
print(request.context.entry_scene)
print(request.context.dist_dir)
```

У `BuildProfile` путь остался относительным. У `ProfileBuildRequest`
есть `BuildContext` с полными путями и настройками проекта.
`profile_names()` возвращает имена в отсортированном порядке.
`update_profile(name, profile)`, `duplicate_profile(old, new)`
и `delete_profile(name)` меняют коллекцию в памяти. При `save()` она
целиком записывается во временный файл рядом с получателем, затем
заменяет прежний файл. `ProfileBuildError.diagnostics` содержит
описания проблем с полями `code`, `path` и `message`.

[Схема и хранилище](https://github.com/mirmik/termin/blob/master/editor/termin-project-build/python/termin/project_build/profiles.py) ·
[Запрос](https://github.com/mirmik/termin/blob/master/editor/termin-project-build/python/termin/project_build/profile_requests.py) ·
[Каталоги результата](https://github.com/mirmik/termin/blob/master/editor/termin-project-build/python/termin/project_build/build_context.py) ·
[Проверка платформы](https://github.com/mirmik/termin/blob/master/editor/termin-project-build/python/termin/project_build/target_preflight.py) ·
[Проверки перед сборкой](build-checks.md)
