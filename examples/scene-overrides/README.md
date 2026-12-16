# Фонарь и балкон

В квартале стоят три дома, дерево `tree-west` и фонарь `lamp-east`.
Генератор строит весь квартал в `Scenes/City.generated.scene`.
Производная `Scenes/City.scene` хранит позицию фонаря у стыка мятного
и жёлтого домов и балкон с цветочным ящиком у мятного дома.
От города отходят две цепочки примеров для проверки подавления и переноса.

Запусти редактор из корня репозитория с SDK, поддерживающим наследование сцен.

```bash
./sdk/bin/termin_editor examples/scene-overrides/SceneOverrides.terminproj
```

Открой `Scenes/City.scene`, если выбрана другая сцена. В режиме Play камера
показывает квартал целиком. Для правок вернись в режим редактирования.

## Как проверить слои из командной строки

Выполни команды из корня репозитория. Первая покажет содержимое
зимнего слоя и файл, в котором подавили дерево. Поиск зимой даст
ноль совпадений, а весной покажет дерево на X = −3,75 без кроны.

```bash
sdk/bin/termin inspect examples/scene-overrides/Scenes/Winter.scene --document
sdk/bin/termin inspect examples/scene-overrides/Scenes/Winter.scene --search tree-west
sdk/bin/termin inspect examples/scene-overrides/Scenes/Spring.scene --catalog --search tree-west
sdk/bin/termin validate examples/scene-overrides/Scenes/Winter.scene
sdk/bin/termin preview examples/scene-overrides/Scenes/Winter.scene --view top -o /tmp/winter.png
```

Для сравнения с превью добавляй к инспекции `--catalog`. Это подключит
типы проекта и текущие префабы. Команды читают сохранённые сцены без
запуска генератора.

## Унаследованный фонарь

Выдели в дереве корень `lamp-east`. У него X = 1,45 и масштаб 1.

В отдельном терминале из корня репозитория измени проект фонаря.

```bash
sdk/bin/termin_python examples/scene-overrides/generate_city.py --tall
```

Выбери **File → Reload Base…**. Фонарь вырастет на 40 %, а X останется
равен 1,45. Перезагрузка сохраняет несохранённые правки в памяти и
начинает новую историю Undo. В инспекторе под позой нажми **Reset**
у Position. Фонарь переместится на X = 4,9, к правому краю тротуара.
Отмени сброс через Undo, чтобы вернуть ручную позицию.

Попробуй передвинуть фонарь и нажать Ctrl+S. Открой `Scenes/City.scene`
как текст. В `overrides.entities` хранится позиция фонаря. Чтобы закрепить
и текущий масштаб, нажми **Pin** у Scale.

## Правки из Python

Открой **Python Console** при активной `City.scene`. У следующей команды
нет записи в истории редактора.

```python
scene.get_entity("f6d95de8-759f-5d58-8714-0699b1dc90d6").get_tc_component("LightComponent").set_field_checked("intensity", 6.45)
```

Нажми Ctrl+S. В **Unrecorded Scene Changes** найди строку
`LightComponent.intensity`. Нажми **Cancel** и снова Ctrl+S. Правка
осталась в памяти. Выбери **Record Changes**, проверь Undo и Redo.
После повторного открытия города интенсивность света останется равной 6,45.

Теперь выполни в консоли `scene.create_entity("Temporary")` и нажми Ctrl+S.
У новой сущности появится пометка **Cannot record**. **Discard All**
уберёт её, сохранит уже записанную интенсивность и очистит историю Undo.

## Локальный балкон

В дереве раскрой `house-mint` и выдели `balcony-mint`. Измени его локальную
координату X с −0,6 на 0,6. Балкон вместе с перилами и ящиком переместится
под соседнее окно. Нажми Ctrl+S. У балкона собственная запись
в `overrides.added_entities`. Новую позицию можно увидеть в её `entity.pose`.
У каждой детали своя запись, а поле `parent` связывает её с балконом.

Убери из базы дом, к которому прикреплён балкон.

```bash
sdk/bin/termin_python examples/scene-overrides/generate_city.py --without-mint
```

Выбери **File → Reload Base…**. Средний дом и балкон исчезнут из вида.
Правка фонаря останется на месте. В `City.scene` по-прежнему хранится вся
ветвь балкона, включая новую позицию.

Открой **File → Unapplied Overrides…**. Выбери строку `balcony-mint` и нажми
**Inspect**. У поля `parent` показан UUID отсутствующего дома. Через
**Rebind…** выбери **Parent · house-coral** и нажми **Rebind**. Балкон
вместе с перилами и ящиком появится у кораллового дома. Проверь Undo
и Redo, затем ещё раз сделай Undo, чтобы вернуть исходную привязку.
Можно также проверить **Remove** и отменить удаление всей ветви.

Сохрани город с нерешённой правкой. Верни дом той же командой без параметров.

```bash
sdk/bin/termin_python examples/scene-overrides/generate_city.py
```

Снова выбери **File → Reload Base…**. У `house-mint` прежний UUID,
поэтому балкон снова появится под выбранным окном.

## Как передвинуть дерево, пока его нет

Эти файлы уже сохранены в `Scenes/`. Каждый наследует предыдущий.

| Сцена | Дерево `tree-west` | `LightComponent` у `lamp/light` |
| --- | --- | --- |
| `City.scene` | X = −4,9 | Яркость 2,2 |
| `Autumn.scene` | X = −4,55, подавлено | Подавлен |
| `Winter.scene` | X = −3,75, крона подавлена отдельно | Яркость 5,5, всё ещё подавлен |
| `Spring.scene` | Дерево вернулось без кроны на X = −3,75 | Снова светит с яркостью 5,5 |

1. Открой `Winter.scene`. Выбери в дереве `tree-west`. Инспектор показывает,
   в каком файле задано подавление. Измени Position X и сохрани. Гизмо
   отсутствует, поскольку в сцене сейчас нет экземпляра дерева.
2. У `lamp/light` выбери в списке компонентов `LightComponent`, измени
   Intensity и снова сохрани.
3. Открой `Spring.scene` и проверь оба значения. В контекстном меню
   `tree-west` выбери **Reset Suppression**. Дерево исчезнет, потому что
   снова действует подавление из `Autumn.scene`. Верни его через Undo.
4. Раскрой дерево. Выбери **Restore** у `tree/crown`, чтобы вернуть крону.
   Те же команды работают в контекстном меню компонента в инспекторе.

**Suppress** устанавливает собственное подавление, **Restore** явно снимает
его, а **Reset Suppression** убирает решение текущего слоя. Если скрыт сам
родитель, снятие подавления у ребёнка не вернёт всю ветвь.

## Как вынести фонарь из скрытого дома

1. Открой `Scenes/Courtyard.scene`. В дереве раскрой подавленный
   `house-mint`. Фонарь `lamp-east` стоит сразу после `balcony-mint`.
   Он скрыт вместе с домом. Собственного подавления у фонаря нет.
2. Открой `Scenes/Festival.scene`. Тот же фонарь появился на улице.
   В дереве он стал корневым объектом сразу за скрытым домом.
   В файле у фонаря записаны `placement.parent: null`, UUID дома
   в `placement.after` и позиция в координатах улицы.
3. Выбери **Restore** у `house-mint`. Дом появится перед фонарём.
   Нажми Undo. Дом снова исчезнет, фонарь останется на улице.
4. Выдели `lamp/base`. В инспекторе первым стоит `MeshRenderer`.
   В `Festival.scene` его `after` равен `null`. При загрузке движок
   по-прежнему создаёт нужный ему `MeshComponent` первым.

Перетащи фонарь обратно в скрытый дом. Он исчезнет из вида и останется
в дереве. Перетащи его за дом в список корней. Фонарь появится в той же
точке улицы. Проверь Undo и Redo, сохрани сцену и открой её снова.
Для перестановки компонентов у `lamp/base` выбери **Move Up** или
**Move Down** в контекстном меню компонента.

Чтобы проверить удаление смешанной ветви, открой `City.scene`. Добавь
к дому дочернюю сущность через **Add Child Entity** и перенеси под неё
`lamp-east`. Выбери **Delete Local Entity** у новой сущности. Перед
удалением редактор покажет, кого удалит и кого подавит. Подтверди
операцию и отмени её через Undo. Фонарь вернётся под нового родителя.

## Ещё один слой

Открой `City.scene`, сохрани изменения и выбери **File → Create Derived Scene…**. Задай новое
имя, например `Scenes/CityNight.scene`. Передвинь тот же `balcony-mint`.
Теперь **Reset** у Position вернёт позицию из `City.scene`. После сохранения
в новом файле будет только правка позиции, без копии балкона.

Чтобы добавить свою деталь, выбери **Add Child Entity** в контекстном меню
дома и добавь компонент в инспекторе. Проверь Undo и Redo, сохрани сцену
и посмотри на запись новой сущности в `overrides.added_entities`.

## Сравнение Play и отдельного Player

Открой исходную `City.scene`, передвинь `lamp-east` по X с 1,45 на 2,75
и нажми Play до сохранения. В игровой копии фонарь уже на новой позиции.
Из корня репозитория запусти тот же город с диска.

```bash
sdk/bin/termin play --project examples/scene-overrides --scene Scenes/City.scene
```

Отдельный Player покажет сохранённую позицию 1,45. Нажми Stop в редакторе,
проверь Undo и Redo, сохрани сцену и запусти Player заново. Теперь в обоих
случаях X = 2,75. Проверить загрузку зимнего слоя без окна можно так.

```bash
sdk/bin/termin play --project examples/scene-overrides --scene Scenes/Winter.scene --headless --frames 4
```

## Зимний квартал в собранной игре

Профиль `winter-linux` выбирает только `Scenes/Winter.scene`. На Linux
x86-64 с Vulkan выполни из корня репозитория следующие команды.

```bash
sdk/bin/termin build winter-linux --project examples/scene-overrides/SceneOverrides.terminproj
examples/scene-overrides/dist/winter-linux/SceneOverrides --backend vulkan --windowed
```

Для переноса скопируй весь каталог `dist/winter-linux`. В
`package/manifest.json` будет одна сцена. Открой
`package/scenes/Scenes/Winter.scene.json` и сравни её UUID с
`derived_scene.uuid` зимнего файла. В исходном примере у `lamp-east`
координата X равна 1,45. Дерево `tree-west` и подавленный компонент
света отсутствуют. Исходные слои и `generate_city.py` игре не нужны.

## Повторная генерация

Скрипт каждый раз заменяет только `City.generated.scene`. В исходной базе
X = 3. Устойчивый ключ `lamp-east` даёт один и тот же UUID
`2b0a8012-70f6-559c-bae9-d05dfcbf18ce` при обеих расстановках.
