# Какая сцена откроется

Назавтра автор возвращается в южный порт. Игрок всякий раз прибывает
в северный. Это два осмысленных ответа на вопрос о первой сцене в одном
и том же проекте. Редактор помнит, на чём остановилась работа. Для
запуска игры проект может назначить точку входа.

Пусть в проекте есть два файла, `North/Port.scene` и `South/Port.scene`.
В `project_settings/project.json` указана `entry_scene` со значением
`"North/Port.scene"`. В `project_settings/.editor_state.json` осталось
`{"last_scene": "South/Port.scene"}`.

| Действие | Что произойдёт |
| --- | --- |
| Открыть проект в редакторе | Будет восстановлена `South/Port.scene` |
| `termin play` | Плееру передадут `North/Port.scene` |
| `termin play South/Port.scene` | Явно запрошена `South/Port.scene` |
| `termin play --scene South/Port.scene` | Другая запись того же запроса |
| `termin play --dry-run` | В выводе появится строка `Entry scene: North/Port.scene`, плеер не запустится |

Две формы явного указания взаимоисключающие. Если одновременно передать
имя позиционно и через `--scene`, команда вернёт 2 ещё при разборе
аргументов. Во всех примерах текущим каталогом служит корень проекта.

## Когда одного порта больше нет

Предположим, что файл на севере удалили. Без аргументов `termin play`
теперь сообщит об ошибке `entry_scene`. Поскольку разработчик прямо
назвал точку входа, подмена её другой сценой скрыла бы поломку.
Явная команда `termin play South/Port.scene` по-прежнему работает.
Путь, переданный команде, проверяется раньше настройки.

Без `entry_scene` или с `null` команда обращается к `last_scene`.
Устаревший путь здесь вполне обычен. Если редактор последним открывал
уже удалённый уровень, команда выдаст сообщение и продолжит поиск.
Редактор же при восстановлении последней сцены открывает файл только
при его наличии. Собственного обхода каталогов в этом месте у него нет.

Последний способ выбора у `termin play` — собрать доступные файлы
`.scene`, отсортировать относительные пути и взять первый.
При обходе пропускаются каталоги `project_settings`, а также каталоги
с именами, начинающимися на точку или два подчёркивания. Если подходящих
файлов совсем нет, команда завершится с ошибкой.

Есть практическое следствие. В этом обходе не учитываются
[исключения сканера ресурсов](project-settings.md). Мы добавили
`Cache/Out.scene` и указали `Cache` в `ignored_resource_paths`.
Без обеих подсказок плеер выбрал копию из `Cache`. После появления
`Build/Out.scene` выбор перешёл к ней, хотя каталог `Build` был указан
в `build_output_dir`. Для регулярного запуска стоит задать `entry_scene`.

[Профиль сборки](https://github.com/mirmik/termin/blob/master/editor/termin-project-build/python/termin/project_build/profiles.py) хранит ещё одно
решение. В нём `content.entry_scene` обязательна и должна входить
в `content.scenes`. Так можно оставить в проекте демонстрационную сцену
и собирать две версии приложения с разными точками входа.

## Путь как ключ

Оба порта в интерфейсе могут называться `Port`. Краткое имя теряет
сведения о каталоге и годится только для показа. Для программ,
работающих с файлами, `termin.project` предлагает пару функций.

```python
from termin.project import project_scene_identity, scene_display_label

north = project_scene_identity(root, "North/Port.scene")
south = project_scene_identity(root, "South/Port.scene")
assert north != south
assert scene_display_label(north) == scene_display_label(south) == "Port"
```

`root` — каталог проекта. Функция `project_scene_identity` принимает
путь от него или абсолютный путь. Она разрешает ссылки файловой системы,
проверяет принадлежность корню и расширение `.scene` и возвращает
строку с разделителями `/`. Нарушение контракта даёт `ValueError`.
Самого файла ещё может не быть. Так можно вычислить ключ будущего
документа при первом сохранении. При запуске `termin play` уже требуется
существующий файл.

`scene_editor_state_path(root, identity)` из `termin.project.scene_paths`
принимает готовый ключ. Он даёт два самостоятельных адреса.

```text
project_settings/.scene_editor_state/North/Port.scene.json
project_settings/.scene_editor_state/South/Port.scene.json
```

Расширение `.scene` сохраняется. При переносе проекта целиком оба адреса
переезжают вместе с файлами. При переименовании каталога вручную старое
состояние камеры останется по прежнему адресу. А у уже открытой сцены
помимо пути есть ещё [роль экземпляра](https://mirmik.github.io/termin/engine/scene-manager/).

## Старый абсолютный путь

`ProjectSettingsManager.set_last_scene(path)` сохраняет путь от корня.
`None` снимает выбор. Обратная операция `get_last_scene()` возвращает
полный путь либо `None`. Если в старом состоянии оказался абсолютный путь
за пределами проекта, менеджер пробует найти под новым корнем сначала
весь путь без префикса диска, затем его всё более короткие окончания.

При переносе с Windows запись `C:\foreign\project\South\Port.scene`
на нашей машине разрешилась в `South/Port.scene`. Менеджер тут же
записал относительный путь в `.editor_state.json`. Если файлы переехали
между каталогами и совпадает лишь последнее имя, такое восстановление
не знает намерений автора. Результат стоит проверить. У `termin play`
этой процедуры переноса нет.

[Выбор плеера](https://github.com/mirmik/termin/blob/master/editor/termin-cli/src/termin_runner.cpp) ·
[Последняя сцена редактора](https://github.com/mirmik/termin/blob/master/editor/termin-app/termin/editor_core/scene_file_controller.py) ·
[Пути](https://github.com/mirmik/termin/blob/master/editor/termin-project/python/termin/project/scene_paths.py) ·
[Миграция пути](https://github.com/mirmik/termin/blob/master/editor/termin-project/python/termin/project/settings.py)
