# Генерация сцен, префабов и ресурсов

Скрипту на `sdk/bin/termin_python` доступны те же `TcScene`, сущности
и компоненты, с которыми работает редактор. `SceneManager.create_scene()`
создаёт сцену в режиме `INACTIVE`. В ней можно собрать уровень, сделать
raycast и сохранить как всю сцену, так и отдельную ветвь иерархии.

Для [игрового скриншота с HUD](diagnostics/player-series.md) используйте
`termin preview Scenes/Main.scene --play --frames 60 -o game.png`.
Без `--play` [статический просмотр](#визуальная-проверка) берёт собственную камеру.

## Быстрый старт

Из корня репозитория с собранным SDK можно одной командой получить сцену,
префаб, проверку и два PNG. Путь вывода должен указывать на новый или пустой
каталог. Для работы без графического устройства добавь `--no-preview`.

```bash
python3 plugins/termin/scripts/termin_agent.py example /tmp/termin-bridge \
  --project test-projects/kinematic-point-tracking
sdk/bin/termin inspect /tmp/termin-bridge/Bridge.scene --search Deck
sdk/bin/termin inspect /tmp/termin-bridge/Span.prefab
```

[Генератор моста](https://github.com/mirmik/termin/blob/master/plugins/termin/skills/termin-scene-authoring/scripts/generate_bridge.py)
собирает пролёт в отдельном графе в памяти. Три экземпляра префаба получают
собственные ключи размещения. В сцене есть коллайдеры, солнце и камера для Play.
Кадры лежат в `views/perspective.png` и `views/top.png`.
Команда `python3 plugins/termin/scripts/termin_agent.py doctor --project <путь>`
покажет абсолютные пути к SDK, генератору и справочникам.

Дальше команды приведены для каталога проекта с `sdk/bin` в `PATH`.
Для другого рабочего каталога укажи `--project /path/to/Game.terminproj`.

| Что нужно узнать | Команда |
|---|---|
| Сцены, число ресурсов по типам, имена слоёв, флагов и фаз | `termin inspect` |
| Типы компонентов проекта и движка | `termin inspect --components --search light` |
| Зависимости, поля, диапазоны и допустимые значения | `termin inspect --component MeshRenderer --component LightComponent` |
| Только поля для настройки теней | `termin inspect --component LightComponent --search shadow` |
| Имена, UUID и пути к ресурсам | `termin inspect --assets material` или `termin inspect --assets --search stone` |
| Иерархия, локальные трансформации и связь камеры с целью рендера | `termin inspect Scenes/Main.scene` |
| Сохранённые поля компонента на конкретных объектах | `termin inspect Scenes/Main.scene --search ColliderComponent --details --limit 3` |
| Собственные правки файла, подавления и потерянные цели | `termin inspect Scenes/City.scene --document` |
| Итоговая сцена с проектными типами и текущими префабами | `termin inspect Scenes/City.scene --catalog --details` |

В `stdout` приходит один JSON, в `stderr` — диагностика. Поиск по подстроке
не зависит от регистра. `matched` показывает число совпадений до `--limit`.
По умолчанию файлы `.scene` и `.prefab` читаются без запуска кода проекта. Запросы к каталогу
загружают проектные модули, поэтому запускай их в доверенном проекте.

Если файл есть на диске, а ресурса в списке нет, проверь `diagnostics`
в обзоре проекта или в `--assets`. К примеру, `missing_asset_uuid` для
`Tower.obj` укажет на `Tower.obj.meta`. Для уже существующей модели восстанови
её прежний UUID, чтобы сохранить ссылки. Для **новой** модели можно один раз
создать метаданные до открытия проекта в генераторе.

```python
from termin_assets import ensure_uuid_in_spec

if ensure_uuid_in_spec("Models/Tower.obj") is None:
    raise RuntimeError("Не удалось подготовить Models/Tower.obj.meta")
```

`inspect` сам не присваивает UUID файлам. В Python сведения о сбоях импорта
доступны в `project.asset_issues`. О том, что попадает в результат
поиска и когда загружаются модули проекта, см. [«Файл и каталог проекта»](https://mirmik.github.io/termin/termin-app/inspect/).

## Новая сцена за один скрипт

Сохрани пример как `generate.py`. Выбери для своей сцены один постоянный UUID.
При повторной генерации сохраняй ключи сущностей, даже если меняются имена,
порядок создания и позиции. Тогда UUID сущностей и идентификаторы компонентов
останутся прежними.

```python
import sys
from termin.player import GenerationSession, open_authoring_project
from termin.player.scene_builder import SceneBuilder

with open_authoring_project(sys.argv[1]) as project, GenerationSession(project, "demo") as gen:
    b = SceneBuilder(project, gen.output("Scenes/Demo.scene"), scene_uuid="368f61b0-22ce-4b9d-ada1-55302db758ba")
    deck = b.mesh("deck", name="Deck", position=(0, 0, 0.1), scale=(4, 2, 0.2), color=(0.2, 0.5, 0.6))
    b.component(deck, "ColliderComponent", collider_type="Box", box_size=[1, 1, 1])
    b.mesh("marker", "Sphere", position=(0, 0, 0.7), color=(1, 0.4, 0.1))
    b.sun()
    b.camera("Camera", eye=(4, -6, 4), target=(0, 0, 0.4))
    b.save()
    print(gen.commit())
```

```bash
termin_python generate.py Game.terminproj
termin validate Scenes/Demo.scene
termin preview Scenes/Demo.scene --output-dir /tmp/demo-views
termin play Scenes/Demo.scene
```

- `SceneBuilder` создаёт пустой граф. Здесь `save()` пишет во временный файл,
  а `gen.commit()` обновляет проект. При прямой записи без сессии `save()` откажется
  заменить существующий файл, а `save(overwrite=True)` заменит его целиком.
  Для правок существующей сцены
  используй [загрузку через SceneManager](#загрузка-сцены-и-размещение-префаба).
  Пробную сцену можно сохранить по абсолютному пути за пределами проекта.
- `b.entity("group")` создаёт узел. Координаты `position`, поворот `rotation`
  типа `Quat` и `scale` задаются относительно `parent`. Ось X направлена
  вправо, Y вперёд, Z вверх. В файле порядок компонент кватерниона — x, y, z, w.
- `b.mesh(key, mesh="Cube", material="CookTorrancePBR")` принимает UUID или
  точное уникальное имя. `color` задаёт цвет sRGB в диапазоне от 0 до 1
  только этому экземпляру. Через `b.asset("mesh", selector)` можно получить
  сам ресурс. Единичный куб и его единичный коллайдер наследуют масштаб узла.
- У `Sphere` диаметр 1, `Plane` занимает квадрат 1×1 в XY.
  У `Cylinder` высота и диаметр равны 1, **ось идёт вдоль локальной Y**.
  Для вертикальной стойки передай `scale=(диаметр, высота, диаметр)` и
  `rotation=Quat.from_axis_angle(Vec3(1, 0, 0), pi / 2)`.
  Импортируй `Quat` и `Vec3` из `termin.geombase`, `pi` из `math`.
- `b.component` проверяет зависимости и значения через `set_field_checked`.
  При ошибке записи он убирает только что добавленный компонент.
  Для второго компонента того же типа создай дочернюю сущность со своим
  стабильным ключом. Для дополнительных камер доступны `b.scene` и `scene_render_mount`.
- Для префаба создай `source = SceneBuilder(project, scene_uuid=prefab_uuid)`
  без пути. Собери ветвь в `source`, задай `path = gen.output("Prefabs/Span.prefab")`,
  сохрани `PrefabPersistence().save(root, path, uuid=prefab_uuid)`
  и размещай её экземпляры с разными `placement_key` в `b.scene`. Так исходный
  объект останется вне уровня. Для размещения до `commit()` прочитай
  `PrefabAsset.from_file(path)` из того же временного каталога.

## Правки поверх генератора в редакторе {#derived-scene}

Для каждой сущности генератор должен повторно выдавать один и тот же
UUID по устойчивому ключу. Для редактируемого компонента нужен стабильный
`source_id`. Файл базы тоже должен иметь собственный постоянный UUID.
Генератор пишет только базу. Производный файл можно создать командой
**File → Create Derived Scene…** от уже сохранённой сцены.

Готовый проект запускается из корня репозитория.

```bash
./sdk/bin/termin_editor examples/scene-overrides/SceneOverrides.terminproj
```

1. Открой `Scenes/City.scene`. У фонаря `lamp-east` исходная координата
   X равна 3, в открытом слое она равна 1,45. В инспекторе под позой
   показаны базовые значения и имя файла, где они заданы.
2. Передвинь фонарь и нажми Ctrl+S. В `City.scene` изменилась только
   запись позиции. **Pin** закрепляет унаследованное значение, даже
   если оно сейчас совпадает с базой. **Reset** удаляет запись слоя.
3. В другом терминале запусти
   `sdk/bin/termin_python examples/scene-overrides/generate_city.py --tall`.
   В редакторе выбери **File → Reload Base…**. Ручная позиция сохранится,
   а масштаб вырастет с 1 до 1,4. Команда сохраняет и несохранённые
   правки в памяти. После успешного обновления история Undo начинается заново.
4. Нажми **Reset** у Position. Фонарь переместится на X = 4,9.
   Undo вернёт ручную позицию. Повторный запуск скрипта без `--tall`
   возвращает исходную базу.

В прототипе можно менять три части позы, имя, слой, флаги, видимость,
простые поля компонентов с ключом в сериализованных данных, частоту
фиксированного обновления и масштаб времени.

В контекстном меню сущности или компонента **Suppress** записывает
`"suppressed": true`. Объект остаётся в дереве документа и исчезает из
игровой сцены. **Restore** записывает явное `false`, **Reset Suppression**
удаляет ключ и возвращает наследование. Собственное подавление потомка
сохраняется, когда восстанавливают родителя.

Открой `Scenes/Winter.scene`, выбери скрытый `tree-west`, передвинь его
в инспекторе и сохрани. Затем открой `Scenes/Spring.scene`. Ствол и кадка
появятся на новой позиции. У кроны собственное подавление в зимнем слое.
Чтобы вернуть её, нажми **Restore** на `tree/crown`. В зимней сцене можно
также отредактировать Intensity подавленного `LightComponent` у `lamp/light`
и проверить результат весной.

Можно добавить дочернюю сущность, дублировать ветвь или добавить компонент.
Новые сущности попадают в `overrides.added_entities`. У каждой есть `parent`
с UUID родителя или `null` для корня. Компоненты локальной сущности хранятся
в самой записи. Компоненты, добавленные к унаследованной сущности, попадают
в её `added_components`. Правки локальных данных сохраняются в этих записях.
В следующем слое для тех же полей уже доступны **Pin** и **Reset**.

**Duplicate** копирует видимую часть ветви. Копии получают новые UUID.
Ссылки `entity` и `list[entity]` внутри ветви переключаются на копии,
а ссылки на внешние сущности сохраняют свои цели.

Клавиша Delete у унаследованной сущности вызывает **Suppress**.
Для локальной сущности **Delete Local Entity** убирает запись добавления.
Перед удалением ветви редактор перечислит локальные узлы, которые исчезнут,
и унаследованных потомков, которые будут подавлены. Унаследованные узлы
теряют привязку к удалённым родителям. Если на локальный узел ссылается
оставшийся компонент, редактор отклонит удаление. В инспекторе локальный
компонент можно удалить через **Remove Local Component**.

Попробуй сдвинуть `balcony-mint` под соседнее окно и сохранить город.
Запусти генератор с `--without-mint` и нажми **File → Reload Base…**.
Балкон исчезнет вместе с домом. В строке состояния появится число
неприменённых правок. Сохрани файл, запусти генератор без параметров
и обнови базу. Дом вернётся вместе с балконом на выбранной тобой позиции.

### Неприменённые правки

Открой **File → Unapplied Overrides…**. Выбери строку и нажми **Inspect**.
В списке указаны файл-владелец, адрес и причина. Например, у балкона
увидишь его UUID, поле `parent` и UUID пропавшего дома. Сохранение оставляет
нерешённые записи на месте. Для исправления унаследованной записи открой
файл, указанный в её описании.

* **Rebind…** позволяет выбрать новую цель. Перепривязка балкона переносит
  всю ветвь с её локальной позой. В корень сцены её можно перенести,
  выбрав **Scene root**.
* Для поля компонента проверь предлагаемые тип, имя поля и `source_id`.
  Редактор предлагает сериализуемые скалярные поля того же типа компонента
  с совпадающим `kind`. Пока исходное поле есть в схеме, сохраняется
  его имя. Если оно исчезло, можно явно выбрать другое поле того же
  `kind`. Если несколько полей делят один заменённый
  `source_id`, список явно отмечает совместную перепривязку. Выбрать её
  можно только при совместимости всех этих полей.
* **Remove** убирает запись из открытого слоя. Для локальной ветви
  с утраченным родителем это удаление всей ветви. Диалог показывает число
  затронутых сущностей. Перепривязку и удаление можно отменить через Undo.

Подавленные цели остаются в документе и помечены в списке целей.
Если генератор удалил подавленный объект, его правило подавления
сохраняется без предупреждения. При возврате UUID оно снова сработает.

### Родитель и порядок в производном файле

В `Scenes/Courtyard.scene` фонарь `lamp-east` скрыт вместе с родительским
домом `house-mint`. Открой `Scenes/Festival.scene`. Фонарь снова виден,
дом по-прежнему подавлен. В записи фонаря в `overrides.entities` есть
перенос в корень сразу за этим домом и новая локальная позиция.

```json
{
  "placement": {
    "parent": null,
    "after": "e3667a3e-3d6d-53d2-9f68-105cad64c521"
  },
  "fields": {"transform.position": [1.45, -0.9, 0]}
}
```

* Пропусти `parent`, чтобы сохранить родителя из базы. Значение `null`
  означает корень, строка задаёт UUID нового родителя.
* В `after` укажи UUID соседа в итоговом списке или `null` для начала.
  Подавленный сосед тоже подходит. Без `after` новый объект и объект,
  сменивший родителя, встают в конец. У локальной сущности `after`
  хранится рядом с обязательным `parent` в элементе `added_entities`.
* Для компонента запиши `after` рядом с его `source_id`. Ориентиром
  служит `source_id` другого компонента той же сущности. Так в
  `Festival.scene` у `lamp/base` первым показан `MeshRenderer`.
* Чтобы поставить несколько объектов после одного соседа, задай цепочку.
  При пропаже ориентира сборщик сообщит об этом и сохранит исходную
  запись для следующей загрузки. Циклы и две вставки в одну позицию
  останавливают загрузку.

Перетащи фонарь в дереве. Редактор пересчитает локальную позу так,
чтобы в мире фонарь остался на месте. Перенос в подавленную ветвь
скроет его вместе с ней. Цикл, вырожденный родитель или необходимость
скоса отменяют весь перенос. Undo возвращает прежнее размещение и позу.
**Reset Placement and Pose** у унаследованной сущности сбрасывает
родителя, порядок и все правки позы текущего слоя. Если менялся только
порядок, доступна команда **Reset Order**. В контекстном меню компонента
используй **Move Up** и **Move Down**. Скрытые строки тоже участвуют
в перестановке.

Если скрипт менял живую сцену в обход команд, при **Save**, **Save As**
или **Reload Base** откроется **Unrecorded Scene Changes**. Найди объект
по имени и UUID и проверь старое и новое значения.

* **Cancel** оставляет правки в памяти. Enter и Escape тоже отменяют операцию.
* **Record Changes** регистрирует поддержанные поля. При сохранении их
  можно отменить одной командой Undo.
* **Discard All** возвращает значения открытого документа. Ранее сделанные
  команды и закрепления остаются в слое.
* Если скрипт поменял ещё и структуру, **Keep Fields Only** запишет только
  поля с пометкой **Can record**. Остальные расхождения будут отброшены.
  Если записать нечего, доступны только отмена и сброс.

Для сброса изменений структуры редактор пересобирает сцену и очищает
историю Undo. При сохранении он использует базу, с которой сцена была
открыта. **Reload Base** читает новую базу с диска и тоже очищает историю.

### Обновление префаба в производной сцене

Если генератор расставляет два одинаковых дома, задай каждому постоянный
`placement_key`. Для правки окна используй UUID окна в нужном доме.
Исходный UUID из `House.prefab` у обоих окон одинаков.

При открытии сцены и перезагрузке `.prefab` редактор обновляет экземпляры
и заново накладывает правки. Если фонарь в префабе изменился с 10 на 11,
второй дом получит 11. У первого останутся 15 в экземпляре, 20 в городе
и 50 в ночной сцене. **Reset** в ночной сцене покажет 20. Открой город
и повтори **Reset**, чтобы увидеть 15. Подавленная дверь останется скрытой.
После успешной замены сцены несохранённые правки сохранятся, история
Undo очистится. Подробнее в [справочнике о префабах](assets/overrides.md).

### Проверка сохранённых слоёв

В каталоге проекта `examples/scene-overrides` можно сверить правки
с результатом сборки и получить снимок без запуска генератора.

```bash
termin inspect Scenes/Winter.scene --document
termin inspect Scenes/Winter.scene --catalog --details
termin validate Scenes/Winter.scene
termin preview Scenes/Winter.scene --view top -o /tmp/winter.png
```

В первом отчёте `document` показывает содержимое зимнего файла,
`suppressed` указывает, где подавлено дерево. Во втором отчёте дерево
исключено из `entities`. В `chain` перечислены четыре файла от
`City.generated.scene` до `Winter.scene`. В `Spring.scene` дерево вернётся
с зимней позицией. Без `--catalog` инспекция использует сохранённые
экземпляры префабов и встроенные типы. Статус `checks.project_types`
будет `unverified`. Если вид поля неизвестен, его правка останется
непроверенной. Для сравнения с превью используй `--catalog`.

Чтобы запустить этот же квартал в игре, вызови `termin play Scenes/Winter.scene`.
Для проверки без окна добавь `--headless --frames 4`. Отдельный Player
читает сохранённые файлы, а Play в редакторе начинает с копии открытой
сцены, включая несохранённые правки.

Чтобы собрать игру для Linux x86-64 с Vulkan, запусти из корня репозитория
`sdk/bin/termin build winter-linux --project examples/scene-overrides/SceneOverrides.terminproj`.
Профиль упакует одну зимнюю сцену с её UUID. Для запуска на другой машине
перенеси весь каталог `examples/scene-overrides/dist/winter-linux`.
[Экспорт в игровой пакет](architecture/2026-12-16-scene-overrides.md#экспорт-в-игровой-пакет)
учитывает сохранённые правки и останавливается, если потеряна активная
правка или обязательная ссылка.

### От генератора до ночного квартала {#city-workflow}

В `examples/scene-overrides` уже сохранены три этапа работы. Можно
проверить всю цепочку на копии проекта. Команды рассчитаны на Bash
и запускаются из корня репозитория в одном терминале.

| Файл в `Scenes/` | Что записано в нём |
|---|---|
| `City.generated.scene` | Квартал, дерево, фонарь на X = 3 и две витрины из `ShopLight.prefab` |
| `City.scene` | Позиция фонаря с X = 1,45 и 11 сущностей балкона у `house-mint` |
| `CityNight.scene` | Подавление `tree-west` и яркость трёх источников света |

```bash
city=$(mktemp -d)
cp -R examples/scene-overrides/. "$city/"
sdk/bin/termin_editor "$city/SceneOverrides.terminproj" &
sdk/bin/termin bake-lighting "$city/Scenes/CityNight.scene" --quality preview --spacing 1
```

1. Открой `City.scene`. Передвинь `lamp-east` на X = 2,75 и пока оставь
   правку в памяти. В терминале выполни
   `sdk/bin/termin_python "$city/generate_city.py" --tall`.
2. Выбери **File → Reload Base…**. Дома в дереве теперь идут от жёлтого
   к коралловому. Балкон остался у мятного дома. У фонаря масштаб 1,4
   и X = 2,75. **Reset** у Position вернёт X = 4,9. Проверь Undo и Redo.
   Чтобы продолжить с исходной ручной позицией, верни X = 1,45 и сохрани.
3. Открой `CityNight.scene`. У скрытого `tree-west` выбери **Reset Suppression**.
   Дерево вернётся. Отмени сброс, сохрани сцену и открой её снова.
4. В копии `Prefabs/ShopLight.prefab` измени `intensity` с 1 на 2.
   После обновления ресурса у `shop-gold` будет 2, а у `shop-coral`
   останется 3. Яркость `lamp/light` равна 5,5, у `Sun` она равна 0,1.

При ошибочном UUID базы **Reload Base…** покажет путь и несовпадающие
идентификаторы. Открытая сцена, несохранённые правки и история Undo
останутся на месте. Верни исходный UUID перед повторной загрузкой.

```bash
night="$city/Scenes/CityNight.scene"
sdk/bin/termin inspect "$night" --document
sdk/bin/termin inspect "$night" --catalog --details
sdk/bin/termin validate "$night"
sdk/bin/termin bake-lighting "$night" --check
sdk/bin/termin bake-lighting "$night" --quality preview --spacing 1
sdk/bin/termin play --project "$city" --scene Scenes/CityNight.scene --headless --frames 4
```

В отчёте с `--catalog` будет 56 сущностей. Проверь родителя балкона,
порядок домов и свет витрин. Проверка освещения после `--tall` вернёт
`stale` и код 1 из-за изменения `lamp/pole`. Повторное запекание учтёт
пять статических мешей. Ствол подавленного дерева в их число не входит.

Для проверки игры на Linux x86-64 с Vulkan закрой редактор и перенеси
собранный каталог целиком.

```bash
sdk/bin/termin build night-linux --project "$city/SceneOverrides.terminproj"
game=$(mktemp -d)
mv "$city/dist/night-linux" "$game/"
"$game/night-linux/SceneOverrides" --backend vulkan --windowed
```

В `package/scenes/Scenes/CityNight.scene.json` лежит готовая сцена
с UUID ночного слоя. В тесте `editor/termin-app/tests/test_city_scene_workflow.py`
после переноса пакета удаляется временная копия исходников и весь граф
сравнивается с результатом редактора.

## Повторная генерация и локальный реестр

`GenerationSession` принимает открытый проект или путь к его корневому каталогу.
Второй аргумент — постоянное имя генератора, общее для всех агентов, которые
запускают этот скрипт. Передавай в `gen.output()` пути относительно проекта.
Можно записывать любые файлы, в том числе двоичные. Например, для генератора
без открытой сцены достаточно такого кода.

```python
from termin.player import GenerationSession

with GenerationSession(".", "terrain") as gen:
    gen.output("Data/heights.bin").write_bytes(bytes([0, 1, 2, 1]))
    gen.output("Data/size.txt").write_text("2 2", encoding="utf-8")
    changed = gen.commit()
```

Сессия собирает файлы во временном каталоге, включая созданные рядом `.meta`.
`commit()` проверяет весь набор и возвращает список изменённых путей в проекте.
Выход из блока без `commit()` удаляет временные результаты. Файлы, которые
скрипт перестал создавать, остаются в проекте.

В `.termin/generated/registry.json` для каждого пути записаны имя генератора
и SHA-256 последних опубликованных байтов. В каталоге есть собственный
`.gitignore`. Сохранение сцены редактором и прямые записи мимо сессии
не меняют реестр.

| Состояние файла | Что сделает сессия |
|---|---|
| Путь принадлежит другому генератору | Сообщит о конфликте даже при совпадении байтов |
| Файла нет | Создаст файл |
| Файл совпадает с новым результатом | Оставит файл и метку времени, при необходимости восстановит запись в реестре |
| Файл совпадает с последней генерацией | Заменит его новым результатом |
| Файл отличается, прошлый хеш неизвестен или не совпадает | Остановит публикацию всего набора |

`GenerationConflict.conflicts` перечисляет пути и причины отказа. Сначала
проверь изменения. Перенеси нужные правки в исходники генератора или сохрани
отдельную копию файла и освободи путь перед повторным запуском.
Для размещений, которые постоянно правят вручную, используй [рецепт](assets/recipes.md).

В разных рабочих копиях реестры независимы. После слияния исходников запусти
объединённый генератор, даже если Git не показал конфликтов. Сессия не меняет
правила Git для самих результатов. В свежей копии существующий файл можно
автоматически зарегистрировать только при точном совпадении с новой сборкой.

В одной рабочей копии сессии блокируют друг друга только на время проверки
и публикации. Если другая сессия успела обновить тот же путь, устаревший
результат с другими байтами будет отклонён. Блокировку учитывают только
генераторы с `GenerationSession`. Каждый файл заменяется отдельно, поэтому
сбой диска в середине записи может оставить часть набора обновлённой.

## Базовые API

| Что можно создать | Средства Termin |
|---|---|
| Уровень целиком | `SceneManager.save_scene(key, path)` записывает граф в `.scene`, `load_scene(key, path)` загружает его. |
| Префаб | `PrefabPersistence().save(root, path)` записывает сущность вместе с потомками в `.prefab`. `PrefabAsset.instantiate()` размещает экземпляр в выбранной сцене. |
| Параметрический объект | Проектный `PythonComponent` может описывать параметры через `inspect_fields` и строить дочерние сущности через `entity.create_child()`. Например, из длин звеньев можно собрать ногу робота. |
| Расстановку префабов в открытой сцене | `termin.scene_recipe` сопоставляет размещения из рецепта с текущей сценой и учитывает ручные правки. |

## Открытие проекта из генератора

В скрипте на `termin_python` вызови `open_authoring_project()` с путём к
исходному `.terminproj`. Контекст загружает модули, индексирует ресурсы проекта
и stdlib, применяет проектные имена слоёв, флагов и фаз рендера. Он
предоставляет `project.scene_manager` и `project.resource_manager`.
Рабочий каталог скрипта может находиться вне проекта.

Этот пример использует проектный компонент и материал из
`test-projects/kinematic-point-tracking`.

```python
from pathlib import Path

from termin.engine import SceneKey, SceneRole
from termin.kinematic import ArticulationComponent
from termin.mesh.components import MeshComponent
from termin.player import open_authoring_project
from termin.render_components import MeshRenderer
from termin.scene import ComponentRegistry

project_file = Path("/path/to/KinematicPointTracking.terminproj")
with open_authoring_project(project_file) as project:
    manager = project.scene_manager
    tracking_type = ComponentRegistry.instance().get_class("PointTrackingControllerComponent")
    material = project.resource_manager.get_material_asset("ArmA")
    if tracking_type is None or material is None:
        raise RuntimeError("В проекте отсутствует компонент трекинга или материал ArmA")

    key = SceneKey("Scenes/Generated.scene", SceneRole.AUTHORING)
    scene = manager.create_scene(key)
    arm = scene.create_entity("Arm")
    arm.add_component(ArticulationComponent())
    tracking = tracking_type()
    tracking.target = scene.create_entity("Target")
    arm.add_component(tracking)
    arm.add_component(MeshComponent())
    arm.add_component(MeshRenderer(material=material.declare_runtime_material()))
    path = project.project_root / key.identity
    path.parent.mkdir(parents=True, exist_ok=True)
    if not manager.save_scene(key, str(path)):
        raise OSError(f"Не удалось сохранить {path}")
```

Сцена остаётся в режиме `INACTIVE`. При выходе из `with`, в том числе при
исключении, контекст закрывает сцены до выгрузки модулей и освобождения
ресурсов. Запускай генератор в собственном процессе `termin_python`. В нём
может быть открыт один проект за раз.
Загрузчик модулей использует штатное окружение проекта и при необходимости
подготавливает его `.venv`.

Проверь сохранённый результат командой
`termin validate Scenes/Generated.scene --project /path/to/Game.terminproj`.
JSON-отчёт укажет неизвестные компоненты и неразрешимые ссылки на меши и
материалы с путём сущности. При повторном UUID `duplicate_entity_uuid`
показывает UUID и индексированные пути к обоим объявлениям.
Загрузчик отклоняет такую сцену целиком. Для полной сцены во временном
каталоге передай её абсолютный путь и исходный `.terminproj`. Производная
сцена и её базы должны лежать в проекте. В этом случае проверяются также
неприменённые правки, обязательные компоненты и ссылки на сущности
в итоговом графе. Диагностика указывает файл, где задано значение.
В [описании проверки](https://mirmik.github.io/termin/termin-app/validation/) есть отдельный пример
для ссылок от области вывода к камере. Сама `validate` их не проверяет.
[Сравнение высот](districts/editor/sdk.md) помогает найти [зазор под
объектом](districts/editor/gap.md) по вершинам его меша. Для скрипта
нужны файлы проекта и сцены, окно открывать не требуется.

## Один граф, два файла

Следующий низкоуровневый пример `generate_section.py` строит одну секцию моста из встроенного меша `Cube`.
Из одного графа получаются `Scenes/Bridge.scene` и `Prefabs/Section.prefab`.
Аргумент команды — каталог проекта.

```bash
sdk/bin/termin_python /path/to/project/tools/generate_section.py /path/to/project
```

Когда генератор состоит из нескольких модулей, передай их каталог опцией
`--termin-site` перед именем скрипта. Тогда, например, `from geometry import deck`
в файле `tools/generate_section.py` найдёт соседний `tools/geometry.py` при
запуске из любого рабочего каталога.

```bash
sdk/bin/termin_python --termin-site /path/to/project/tools \
  /path/to/project/tools/generate_section.py /path/to/project
```

```python
import sys
from pathlib import Path
from uuid import UUID, uuid5

from termin.bootstrap import bootstrap_runtime
from termin.default_assets.builtin_uuids import BUILTIN_UUIDS
from termin.engine import SceneKey, SceneManager, SceneRole
from termin.materials import TcMaterial
from termin.mesh import tc_mesh_declare
from termin.mesh.components import MeshComponent
from termin.prefab.persistence import PrefabPersistence
from termin.render_components import MeshRenderer
from termin.scene import Entity


NAMESPACE = UUID("81bd9b3b-e7da-4970-9722-14b671d2d796")


def uid(key):
    return str(uuid5(NAMESPACE, key))


def generate(project):
    bootstrap_runtime()
    manager = SceneManager()
    try:
        key = SceneKey("Bridge", SceneRole.AUTHORING)
        scene = manager.create_scene(key)
        scene.uuid = uid("scene/bridge")
        section = scene.add(Entity("Section", uuid=uid("bridge/section")))
        deck = scene.add(Entity("Deck", uuid=uid("bridge/deck")))
        deck.set_parent(section)
        deck.transform.set_local_scale(6.0, 2.0, 0.25)

        mesh = MeshComponent()
        mesh.mesh = tc_mesh_declare(BUILTIN_UUIDS["Cube"], "Cube")
        deck.add_component(mesh).source_id = uid("bridge/deck/mesh")
        material = TcMaterial.declare("00000000-0001-0000-0001-000000000003", "NormalizedPBR")
        deck.add_component(MeshRenderer(material=material)).source_id = uid("bridge/deck/renderer")

        scene_path = project / "Scenes" / "Bridge.scene"
        scene_path.parent.mkdir(parents=True, exist_ok=True)
        if not manager.save_scene(key, str(scene_path)):
            raise OSError(f"Не удалось сохранить {scene_path}")
        prefab_path = project / "Prefabs" / "Section.prefab"
        PrefabPersistence().save(section, prefab_path, uuid=uid("prefab/section"))
    finally:
        manager.close_all_scenes()


if __name__ == "__main__":
    generate(Path(sys.argv[1]))
```

`scene.serialize()` возвращает данные графа в памяти. Для записи `.scene`
используй `save_scene()`. Он помещает граф в поле `scene` и добавляет версию
файла. SDK, редактор, preview, player и упаковщик читают граф из `scene`,
из первого элемента исторического массива `scenes` или из корня документа
с полем `entities`, как в результате `scene.serialize()`. Иерархия и UUID
сохраняются во всех трёх представлениях. Пустая сцена записывается с
`"entities": []`. Исторические объекты внутри `scene` или `scenes[0]`
также могут опускать это поле. При ошибке JSON или структуры
`SceneManager.load_scene()` выдаёт `ValueError` с путём к файлу до
регистрации сцены. Ракурс редактора и
состояние его интерфейса хранятся отдельно в
`project_settings/.scene_editor_state/<путь сцены>.json`. Если скрипт
пересобирает сцену по тому же пути, редактор восстанавливает рабочий ракурс
из этого файла.

`scene.create_entity(name)` и `parent.create_child(name)` создают сущности
с новыми UUID. Вариант `scene.add(Entity(name, uuid=...))` принимает заданный
UUID и возвращает сущность в сцене. У компонента можно задать `source_id`
через ссылку, которую возвращает `add_component()`. В примере `uuid5` даёт
одни и те же идентификаторы при повторной сборке моста.

## Загрузка сцены и размещение префаба

[Как вычисляются UUID экземпляра](assets/prefabs.md) · [Что сохранится при обновлении](assets/overrides.md)

Этот пример открывает сохранённый мост и добавляет вторую секцию в шести
единицах от начала координат. У экземпляра свои UUID сущностей и ссылки на
те же меш и материал. Ключ `placement_key="east"` сохраняет UUID экземпляра
при повторной генерации. Для этого у сцены должен быть постоянный `scene.uuid`.
Ключ уникален в пределах сцены для всех префабов. Для западной секции задай
`placement_key="west"`. При повторном использовании занятого ключа
`instantiate()` выдаёт ошибку до создания сущностей. Вызов без ключа
создаёт экземпляр с новыми UUID.

```python
import sys
from pathlib import Path

from termin.bootstrap import bootstrap_runtime
from termin.engine import SceneKey, SceneManager, SceneRole
from termin.mesh import tc_mesh_is_loaded
from termin.mesh.components import MeshComponent
from termin.prefab.asset import PrefabAsset
from termin.render_components import MeshRenderer

project = Path(sys.argv[1])
bootstrap_runtime()
manager = SceneManager()
try:
    scene_path = project / "Scenes" / "Bridge.scene"
    scene = manager.load_scene(SceneKey("Bridge", SceneRole.AUTHORING), str(scene_path))
    if scene is None:
        raise OSError(f"Не удалось загрузить {scene_path}")
    prefab = PrefabAsset.from_file(project / "Prefabs" / "Section.prefab")
    section = prefab.instantiate(
        scene=scene,
        name="East section",
        position=(6, 0, 0),
        placement_key="east",
    )
    deck = section.children()[0]
    mesh = deck.get_component(MeshComponent).mesh
    material = deck.get_component(MeshRenderer).material
    print(mesh.uuid, tc_mesh_is_loaded(mesh))
    print(material.uuid, material.is_loaded)
finally:
    manager.close_all_scenes()
```

`PrefabPersistence().load(path, scene)` позволяет редактировать исходный
префаб в отдельной сцене. Метод возвращает корень с исходными UUID сущностей
и `source_id` компонентов. При записи в тот же файл `save(root, path)`
сохраняет UUID префаба. Для уже размещённого экземпляра доступен
`prefab.apply_to_instance(instance)` — он применяет изменения исходной
иерархии с учётом переопределений экземпляра. [Устройство префабов](https://github.com/mirmik/termin/blob/master/engine/termin-prefab/docs/index.md)

## Запекание света

Отметь неподвижные непрозрачные меши через `builder.mesh(..., bake_static=True)`.
Для крыши, которая продолжает затенять комнату при обзоре сверху, добавь
`visible_in_camera=False` и оставь сущность видимой. Сохрани сцену и вызови
`termin bake-lighting Scenes/Demo.scene --quality preview --spacing 0.5`.
Добавь `--bounces 2` для направленного рассеянного света от неба,
светящихся материалов и выбранных источников. У всех статических участников нужен `CookTorrancePBR` или
другой непрозрачный `@surface` с контрактом стандартного PBR.

```python
builder.sun(direction=(1, -0.34, -0.54), intensity=3.6, bake_mode="mixed")
builder.light("Lamp", position=(1.65, 1.50, 1.59), color=(1.0, 0.62, 0.30),
              intensity=8.5, attenuation=(1, 0, 1), range=5.5, bake_mode="baked")
```

`builder.light` создаёт точечный источник. Для прожектора передай
`light_type="spot"`, направление `direction` и полууглы `inner_angle`,
`outer_angle` в радианах. Цвет источника линейный. По умолчанию свет
динамический. В режиме `mixed` в пробы попадут отражения, в `baked`
добавится прямой рассеянный свет. Для численной проверки двух сторон
объекта используй `--check --probe X Y Z --normal -1 0 0 --normal 1 0 0`.
Примеры с навесом, галереей и комнатой есть в
[руководстве по запеканию](render/bake-lighting.md).

Для тени от мелких деталей на статических поверхностях добавь
`--lightmap-density 16` к команде запекания. На неподвижных мешах
достаточно `bake_static=True` и стандартного PBR. У движущихся объектов
остаются объёмные пробы. Развёртка строится отдельно для каждого
экземпляра. [Пример с комнатой](render/lightmaps.md) показывает,
как проверить RGB на конкретном треугольнике.

Для большой сцены можно задать базовый шаг 3 м и плотность 2 текселя/м,
а внутри здания выделить пробы через 25 см и 16 текселей/м для пола.

```python
builder.mesh("Floor", position=(0, 0, -0.1), scale=(12, 8, 0.2),
             bake_static=True, lightmap_scale=8)
builder.mesh("Roof", position=(0, 0, 4), scale=(12, 8, 0.2),
             bake_static=True, visible_in_camera=False, lightmap_scale=0)
builder.light_probe_volume("Interior", position=(0, 0, 2), size=(12, 8, 4),
                           spacing=0.25, blend_distance=0.75)
```

Крыша остаётся препятствием для света. Плотность 0 у получателя освобождает
его место на карте. Параметры запекания для примера —
`--spacing 3 --lightmap-density 2 --bounces 2`.
[Проверка границы и бюджета](render/bake-lighting.md#local-probes).

## Визуальная проверка

По умолчанию `termin preview` показывает сохранённую сцену в окне или рендерит
её в sRGB PNG без дисплея. Для статической проверки используется собственная
камера. Из каталога проекта можно указать относительный путь к сцене.

```bash
termin preview Scenes/Bridge.scene --window --view perspective --debug physics.colliders
termin preview Scenes/Bridge.scene --output-dir /tmp/bridge-views
termin preview Scenes/Bridge.scene --output-dir /tmp/bridge-views --view front --view side
termin preview Scenes/Bridge.scene --view top --size 960x540 -o /tmp/bridge-top.png
termin preview Scenes/Bridge.scene --eye 4 -7 4 --target 0.7 0 0.45 \
  --debug physics.colliders -o /tmp/bridge-colliders.png
termin preview Scenes/Bridge.scene --list-debug
termin preview /tmp/scene-trial/Bridge.scene --project /path/Game.terminproj \
  --view top --debug navigation.navmesh -o /tmp/bridge-trial.png
```

С `--output-dir` одна загрузка сцены даёт несколько PNG, по умолчанию
`perspective.png` и `top.png`. Повтори `--view` для нужных ракурсов.

В режиме PNG команда выводит в `stdout` по одному пути на строку. В режиме `--list-debug`
она выводит идентификатор и название каждого слоя через табуляцию. Диагностика
идёт в `stderr`.

Для `--window` нужна графическая сессия. Окно показывает выбранный ракурс,
а команда завершается после его закрытия. Для того же режима из Python
вызови `termin.scene_preview.show_preview(project, scene, camera="perspective")`.

Для запуска из другого каталога укажи `--project /path/to/Project.terminproj`
или абсолютный путь к сцене. Для пробной сцены вне проекта укажи оба пути.
Preview возьмёт настройки, модули и ресурсы из выбранного проекта. Пробные
`.navmesh` вместе с их `.navmesh.meta` положи рядом со сценой или в её
подкаталог `navmeshes/`. При совпадении UUID preview загрузит пробную сетку.
При статическом просмотре файлы сцен и метаданные ресурсов останутся без изменений.

Пресеты `perspective`, `top`, `front` и `side`
кадрируют геометрию мешей и спрайтов. Точную позу задают `--eye`, `--target`
и `--up` в мировых координатах. У ортографической камеры `--ortho-size` задаёт
половину высоты кадра в мировых единицах. Слои отладочной геометрии включаются
отдельно для каждого кадра и по умолчанию выключены. `--debug ID=on` и
`--debug ID=off` задают состояние явно, а `--debug ID` сокращает форму включения.

Для серии кадров вызови `render_frames` из bundled Python. Рабочий процесс
загружает сцену один раз и применяет свои настройки к каждому кадру.

```python
from termin.scene_preview import PreviewCamera, PreviewFrame, render_frames

camera = PreviewCamera(eye=(4, -7, 4), target=(0.7, 0, 0.45), fov_y=45)
paths = render_frames(
    "/path/to/Project.terminproj",
    "Scenes/Bridge.scene",
    [
        PreviewFrame("/tmp/bridge.png", camera=camera),
        PreviewFrame(
            "/tmp/bridge-colliders.png",
            camera=camera,
            debug_geometry={"physics.colliders": True},
        ),
        PreviewFrame("/tmp/bridge-top.png", camera="top", size=(960, 540)),
    ],
)
```

`list_debug_geometry(project, scene)` перечисляет слои, доступные после
загрузки проекта. Слой `physics.colliders` рисует контуры компонентов
`ColliderComponent`. Для снимка уровня с коллайдером сцена должна содержать
такой компонент.

### Снимок из игры

`--play` запускает оконный Player с игровой камерой, компонентами,
конвейером сцены и HUD. Укажи сцену внутри проекта и один выходной PNG.
На машине без графической сессии под Linux запусти команду через Xvfb.

```bash
termin preview Scenes/Bridge.scene --play --frames 0 -o /tmp/start.png
xvfb-run -a -s "-screen 0 2048x1152x24" termin preview Scenes/Bridge.scene \
  --play --frames 60 --dt 0.0166667 --size 1920x1080 -o /tmp/bridge-game.png
```

Как и при `termin play`, плеер синхронизирует `stdlib` и выполняет код
проекта. При активации он делает нулевой шаг. Затем ждёт объявленные
графические ресурсы сцены до `--timeout` секунд (по умолчанию 30).
`--frames` задаёт число следующих шагов с отрисовкой, по умолчанию один.
`--dt` задаёт время каждого шага в секундах, по умолчанию 1/60.
При `--frames 0` плеер перерисует подготовленную сцену без нового обновления.
При ошибке или преждевременном выходе игры команда вернёт ненулевой код
и сохранит прежний файл, если он существовал.

Параметры камеры, `--debug`, `--window`, `--list-debug` и `--output-dir`
доступны только для статической проверки. Для ввода, ожидания конкретного
состояния HUD или [серии снимков в одной игровой сессии](diagnostics/player-series.md) используй
[управляемый Player из Python](https://mirmik.github.io/termin/termin-app/source-player/#controlled-player).
Фиксированный шаг не синхронизирует внешние часы, счётчик FPS
и фоновые задачи игры.

### Снимок из открытого редактора

Открой сгенерированный `.scene` в редакторе своего проекта. Из
`execute_python_script` это можно сделать через
`scene_file_controller.load_scene_from_file(absolute_path)`. На машине без
дисплея запусти отдельный редактор с `--headless --offscreen-size 1280x720` и
явным файлом MCP-сессии. Укажи `--frames 1000000`, чтобы редактор оставался
доступен для запросов после первого кадра. Для завершения вызови
`request_editor_close()`. [Выбор сеанса](https://mirmik.github.io/termin/termin-app/editor-mcp/)
и [окружение Python](https://mirmik.github.io/termin/termin-app/editor-python/)
описаны в справочнике редактора.

Следующий скрипт для `execute_python_script` ставит камеру редактора у моста.
`eye` и `target` заданы в мировых координатах, `up` определяет ориентацию кадра.

```python
from termin.geombase import Quat, Vec3

eye = Vec3(4.0, -7.0, 4.0)
target = Vec3(0.7, 0.0, 0.45)
direction = target - eye
rotation = Quat.look_rotation(direction, up=Vec3(0, 0, 1))

camera_manager = native_viewport.attachment.camera_manager
camera_manager.set_camera_data({
    "position": [eye.x, eye.y, eye.z],
    "rotation": [rotation.x, rotation.y, rotation.z, rotation.w],
    "radius": direction.norm(),
})
camera = camera_manager.camera
camera.projection_type = "perspective"
camera.fov_mode = "FixVertical"
camera.fov_y_degrees = 45.0
request_render_update()
```

Для ортографического кадра задай `camera.projection_type = "orthographic"`
и `camera.ortho_size`. Для серии кадров меняй позу и параметры камеры в одной
сессии и сохраняй каждый снимок в свой файл.

Вызови `capture_framegraph_resource` с ресурсом `color_tonemapped` и
индексом цели `Editor` из `inspect_framegraph`. Так получится PNG сцены без
панелей редактора. Диагностический захват сохраняет линейные значения цвета.
Для проверки отображаемых цветов используй `capture_editor_screenshot`,
который захватывает интерфейс целиком. У обоих инструментов
`include_image=true` возвращает изображение прямо в MCP-ответе.
Подробности — в [разборе ресурсов кадра](diagnostics/graph.md).
Если нужно проверить ввод, выбери игровой экран и используй координаты
из его [снимка](https://mirmik.github.io/termin/termin-app/editor-input/).

### Отладочная геометрия

Управляй слоями по `stable_id` из реестра отладочной геометрии. Например,
`physics.colliders` рисует контуры компонентов `ColliderComponent`.

```python
from termin.render import debug_geometry_types, scene_render_mount

for layer in debug_geometry_types():
    print(layer["stable_id"], layer["display_name"])

mount = scene_render_mount(scene)
mount.set_debug_geometry_enabled("physics.colliders", True)
request_render_update()
```

Этот слой попадёт в следующий захват `color_tonemapped`. Чтобы сравнить кадры
с одинаковой камерой, сделай второй захват после установки флага в `False`.
Флаги действуют на открытую сцену и записываются при её сохранении в редакторе.

## Режимы сцены, ресурсы и raycast

В `INACTIVE` доступны иерархия, трансформации и поля компонентов. В `STOP`
работают сервисы активной сцены и редакторский цикл. В `PLAY` исполняется симуляция.
Компонент получает `on_added` при присоединении, `on_scene_active` при
активации сцены или при добавлении в уже активную сцену, `on_scene_inactive`
при деактивации сцены или удалении компонента из активной сцены. [Жизненный цикл компонентов](https://mirmik.github.io/termin/termin-scene/lifecycle/)

`bootstrap_runtime()` и импорты в примере дают доступ к нативным типам.
`bootstrap_player()` дополнительно регистрирует штатные Python-компоненты.
Типы из модулей проекта доступны после загрузки этих модулей. Если при чтении
сцены тип неизвестен, его данные сохраняет `UnknownComponent`. [Загрузка модулей проекта](https://mirmik.github.io/termin/termin-modules/python-api/)

Имена доступных компонентов и поля, которые они публикуют для инспектора,
можно узнать прямо в SDK. Следующий скрипт ищет типы освещения и показывает
пути и типы полей `MeshRenderer`, включая унаследованные.

```python
from termin.bootstrap import bootstrap_player, shutdown_player
from termin.inspect import InspectRegistry
from termin.scene import ComponentRegistry

bootstrap_player()
try:
    names = ComponentRegistry.instance().list_all()
    print(sorted(name for name in names if "Light" in name))
    for field in InspectRegistry.instance().all_fields("MeshRenderer"):
        print(field.path, field.kind)
finally:
    shutdown_player()
```

Для записи поля через `TcComponentRef` используй `set_field_checked()`.
Например, `entity.get_tc_component("WorldTextComponent").set_field_checked("text", "Мост")`.
При отказе сеттера Python получает `ValueError` с именем поля и типом компонента.
Ссылки на сущности разрешаются в сцене компонента. При необходимости сцену
можно передать явно аргументом `scene`.

### Как сослаться на новый OBJ

Для записи ссылки на меш или материал в сцене достаточно UUID. Файлы,
которые уже были в каталоге при входе в `open_authoring_project`, ищи у
`project.resource_manager`. Если скрипт сам создал `Ship.obj` **после**
открытия проекта, у нового файла ещё нет ни записи в каталоге, ни UUID.

У штатного импортёра `mesh` метод `preload` читает имеющиеся метаданные.
[Постоянный UUID](assets/import.md#от-суффикса-до-регистрации)
новому файлу назначает `PluginPreLoader`. Он запишет его рядом в
`Ship.obj.meta`. При повреждении существующего файла метаданных
вызов завершится ошибкой, исходный файл останется на месте.

```python
from termin_assets import PluginPreLoader


def register_obj(project, path):
    manager = project.resource_manager
    plugin = manager.asset_type_plugins.get_import("mesh")
    if plugin is None:
        raise RuntimeError("В проекте нет импортёра мешей")
    result = PluginPreLoader(plugin, manager).preload(str(path))
    if result is None:
        raise ValueError(f"Не удалось прочитать метаданные {path}")
    registration = manager.register_file(result)
    if registration is None:
        raise RuntimeError(f"Не удалось зарегистрировать {path}")
    return registration.uuid
```

Внутри `with` вызови `uid = register_obj(project, project.project_root / "Ship.obj")`.
Сохрани `uid`. Даже если заново открыть проект, для поиска достаточно
`project.resource_manager.get_mesh_asset_by_uuid(uid)`. Получится
`MeshAsset` или `None`, если запись с таким UUID отсутствует.

Регистрация OBJ ещё не требует [чтения геометрии](assets/index.md).
Запрос вершин загружает меш, обращение к фазам материала может загрузить
его зависимости. Ради одного меша из [GLB](assets/glb.md) импортёр
может прочесть весь контейнер.

### Какая геометрия доступна в неактивной сцене

`CollisionWorld.from_scene(scene).raycast_closest(ray)` работает и в `INACTIVE`.
Для коробки достаточно размеров коллайдера. Луч по выпуклой оболочке, построенной
из меша, запрашивает его вершины. Процедурную геометрию можно получить до
активации вызовом `ScriptMeshComponent.generate()` или
`ProceduralMeshComponent.regenerate()`. Меш, опубликованный через
`MeshComponent.set_generated_mesh()`, живёт в памяти. После загрузки сцены его может
построить заново компонент по сохранённым параметрам. [Контракт MeshComponent](https://github.com/mirmik/termin/blob/master/engine/termin-components/termin-components-mesh/docs/index.md)
и [пример raycast в неактивной сцене](https://github.com/mirmik/termin/blob/master/engine/termin-components/termin-components-collision/tests/test_script_mesh_collider_lifecycle.py)

## Размещения рядом с ручными правками

`termin.scene_recipe` работает с проектом, открытым в редакторе с MCP.
Сцена поддерживает один `namespace` для размещений в корне иерархии. У каждого
размещения есть `id`, UUID префаба и трансформация.

```bash
sdk/bin/termin_python -m termin.scene_recipe plan recipe.json --session /path/to/session.json --project /path/to/project
sdk/bin/termin_python -m termin.scene_recipe sync recipe.json --session /path/to/session.json --project /path/to/project
```

`plan` показывает различия между предыдущим рецептом, новым рецептом и сценой.
`sync` применяет изменения одной операцией Undo. Если одно поле по-разному
изменилось в сцене и рецепте, `sync` сообщает о конфликте до применения правок.
Повторная чистая сборка из той же базовой сцены и рецепта сохраняет UUID
контейнера, корня префаба и вложенных сущностей.
Через `--resolutions resolutions.json` можно выбрать значение `scene` или
`recipe` для этого поля. Результат остаётся в открытой сцене, а команда
редактора Save записывает его в `.scene`.
[Формат рецепта и разрешение конфликтов](assets/recipes.md)

## Что ещё можно генерировать

### Запекание Detour NavMesh

`RecastNavMeshBuilderComponent.bake_detour_asset()` принимает путь к
`.navmesh` и стабильный UUID. Он записывает Detour-тайл и соседний
`.navmesh.meta`, затем возвращает UUID. Для геометрии сущности вызови
`builder.bake_detour_asset(path, uuid)` на прикреплённом компоненте.
Геометрия собирается в локальной системе запекания. В инспекторе `Source Scope`
(`mesh_source`) выбирает текущую сущность или её вместе с потомками.
`Walkable Layers` (`walkable_layer_mask`) выбирает слои опорной геометрии,
а `Obstacle Layers` (`obstacle_layer_mask`) выбирает слои с коллайдерами,
объёмы которых вырезают проходимую область. По умолчанию опорная маска
включает все слои, а маска препятствий пуста.

Например, для земли на слое 0 и выделенного коллайдера склада на слое 5
задай `builder.walkable_layer_mask = 1 << 0` и
`builder.obstacle_layer_mask = 1 << 5`. Пол внутри коллайдера исключается
даже на общем меше земли. Под навесом проход сохранится, если коллайдер
крыши оставляет достаточно места по высоте. Для запекания по маскам
используется слой сущности, на которой расположен компонент-источник.

Для входа из массивов передай непрерывные массивы `float32` и `int32`.
Вершины задаются в координатах Recast с осью Y вверх.

```python
from pathlib import Path

import numpy as np
from termin.navmesh import RecastNavMeshBuilderComponent

builder = RecastNavMeshBuilderComponent()
vertices = np.array([[-2, 0, -2], [2, 0, -2], [2, 0, 2], [-2, 0, 2]], dtype=np.float32)
triangles = np.array([[0, 2, 1], [0, 3, 2]], dtype=np.int32)
navmesh_uuid = builder.bake_detour_asset(
    Path("navmeshes/Floor.navmesh"),
    "75293970-9ea1-46c0-a57f-74c864193c93",
    vertices,
    triangles,
)
```

Для зон навигации можно передать массив `triangle_area_ids` типа `uint8`
с одним элементом на треугольник. После записи бейкер объявляет ресурс по UUID,
и сцену можно сразу сохранить со ссылками `DetourPathfindingWorldComponent.navmesh_uuid`
и `NavMeshKeeperComponent.navmesh_uuid`. При следующем открытии проекта сканер
находит файл по sidecar, а первый запрос пути загружает тайл. При ошибке
геометрии запекание завершается до записи. Подробно об [устройстве
файла Detour](navigation/asset.md) и [проверке пути](navigation/path.md).

### Другие форматы

| Результат | Средства записи и чтения |
|---|---|
| Проект со стартовой сценой | `termin init` создаёт проект с камерой, светом, плоскостью и кубом. [Первые шаги](getting-started.md) |
| Геометрия модели `.obj` | Импортёр читает файл OBJ, а проектный UUID меша хранится в соседнем `.obj.meta`. По этому UUID сцены находят и новую версию геометрии. У [куба](https://github.com/mirmik/termin/blob/master/test-projects/android-render-showcase/Models/Cube.obj) это `android-showcase-cube-mesh` из [Cube.obj.meta](https://github.com/mirmik/termin/blob/master/test-projects/android-render-showcase/Models/Cube.obj.meta) |
| Материал `.material` | `MaterialAsset.from_material(material).save_to_file(path)` записывает материал с UUID и возвращает `True` при успехе. [MaterialAsset](https://github.com/mirmik/termin/blob/master/engine/termin-default-assets/python/termin/default_assets/render/material_asset.py) |
| Анимация `.tanim` | `termin.animation.save_animation_clip(clip, path)` сохраняет треки и ключи, `load_animation_clip(path)` читает их. При импорте проектный UUID берётся из `.meta`. [Формат клипа](https://github.com/mirmik/termin/blob/master/graphics/termin-animation/docs/index.md) |
| Воксельная сетка `.voxels` | `VoxelPersistence.save(grid, path)` записывает сетку в локальных координатах с нулевым началом, `load(path)` возвращает `VoxelGrid`. [VoxelPersistence](https://github.com/mirmik/termin/blob/master/engine/termin-voxels/python/termin/voxels/persistence.py) |
| [Сетка полигонов Python](navigation/python.md) `.navmesh` | `NavMeshPersistence.save(navmesh, path)` записывает полигоны и связи соседства, `load(path)` восстанавливает их. [NavMeshPersistence](https://github.com/mirmik/termin/blob/master/physics/termin-navmesh/python/termin/navmesh/persistence.py) |
| Интерфейс `.uiscript` | Дерево виджетов можно описать в тексте. `termin.gui_native.UiScriptParser().parse(source)` разбирает описание, а `UIComponent.ui_layout` связывает сущность с этим ресурсом. [Пример HUD](https://github.com/mirmik/termin/blob/master/test-projects/fem-servo-load/UI/servo_hud.uiscript) |
