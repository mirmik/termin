# Игра без изображения

У [пристани](https://mirmik.github.io/termin/termin-app/orientation-cube/) на высоте 1,45 м горит
фонарь. Если запустить ту же сцену через `termin play --headless`,
сущность `Beacon5` по-прежнему окажется в точке `(1.05, 0.95, 1.45)`.
У неё останется система координат. К ней можно привязать колокол
или измерить расстояние от катера. А узнать цвет фонаря через
`MeshRenderer` уже не получится. Плеер даже не создаст этот компонент.

`HeadlessRuntime` из `termin.player` запускает расчёт по исходному
проекту. Ему не нужны окно и графическое устройство. У него есть
движок, [сеанс игры](world.md), загрузчик модулей, часы и [мир
столкновений](https://mirmik.github.io/termin/termin-collision/collision-world/). Режим подходит для испытания
игровой логики и длительных расчётов, например для [сравнения
траекторий маятника](../models/pendulum.md).

## Состав сцены

При загрузке плеер сначала собирает все сохранённые слои
[производной сцены](../architecture/2026-12-16-scene-overrides.md).
Фильтр графики применяется к результату. Например, добавленный в верхнем
слое свет отбрасывается наравне с унаследованным, а новая позиция фонаря
сохраняется. Исходные файлы остаются прежними. Действие фильтра видно на
[файле пристани](https://mirmik.github.io/termin/termin-app/compass/Port.scene), запустив две копии
с разными значениями параметра `include_render_resources`.

| Что осталось в памяти | `False` по умолчанию | `True` |
| --- | ---: | ---: |
| Сущности | 45 | 45 |
| `CameraComponent` | 0 | 1 |
| `LightComponent` | 0 | 1 |
| `MeshComponent` | 0 | 43 |
| `MeshRenderer` | 0 | 43 |
| Области вывода на экран | 0 | 0 |

Ещё два имени в фильтре — `SpriteRenderer2D` и `SpriteAnimator2D`.
Список закрытый. Свой тип компонента, который при старте обращается
к экрану, плеер самостоятельно распознать и исключить не сможет.
Если `ColliderComponent` строит `ConvexHull` по мешу той же сущности,
её `MeshComponent` сохраняется для расчёта столкновений.

Из сохранённых расширений при обоих запусках убираются `render_mount`
и `render_state`. После активации у пристани снова есть `render_mount`.
Его создаёт сама [служба вывода](../render/viewports.md) при
подключении основной сцены. Он пуст. Вместе с ним в списке живых
расширений видны `collision_world` и `world_context`.

Получить PNG в таком режиме нельзя. Для этого есть [предпросмотр
сцены](../render/editor-camera.md) и [редактор с выводом в текстуру](https://mirmik.github.io/termin/termin-app/getting-started/).
В последнем случае одноимённый ключ `--headless` включает графическое
устройство без окна.

## Два способа вести расчёт

При запуске из корня проекта эта команда отведёт миру две секунды
с шагом в одну сотую.

```bash
termin play Scenes/Port.scene --headless --frames 200 --dt 0.01
```

`--frames` принимает неотрицательное целое число. При нуле произойдёт
[активация](clock.md), при отсутствии параметра цикл продолжится
до выхода. Шаг `--dt` задаётся в секундах, по умолчанию `1/60`.
Плеер принимает конечные значения от нуля. Длинный интервал означает
много [фиксированных обновлений](https://mirmik.github.io/termin/termin-scene/architecture/) за один
вызов. После 1024 шагов он может оставить сцене [целые шаги на
следующий кадр](../districts/engine/cutters.md). Для ускорения расчёта
можно убрать ожидание между кадрами и сохранить выбранный шаг.

В Python можно исследовать состояние между вызовами. `root` здесь —
каталог проекта. Имя сцены передаётся в виде [ключа от корня](https://mirmik.github.io/termin/termin-app/scene-paths/).

```python
from termin.player import HeadlessRuntime

run = HeadlessRuntime(root, "Scenes/Port.scene")
try:
    run.initialize()
    lamp = run.scene.find_entity_by_name("Beacon5")
    print(lamp.transform.global_position)
    print(run.run_frames(200, dt=0.01))
finally:
    run.shutdown()
```

| Вызов | Результат |
| --- | --- |
| `initialize()` | Открывает проект и активирует сцену через `EngineCore.tick(0)`. Повторный вызов в том же сеансе ничего не делает |
| `step(dt)` | Один вызов `tick`. Если нужно, прежде инициализирует сеанс. Время и счётчик обновляются после вызова |
| `run_frames(n, dt)` | До `n` дополнительных шагов подряд без ожидания. Возвращает `HeadlessRunStats` |
| `run_forever(dt, realtime=True)` | После каждого шага ждёт оставшуюся часть интервала. Если расчёт занял дольше, следующий начинается сразу. С `realtime=False` ожидания нет |
| `request_quit(exit_code=0)` | Сохраняет код выхода и просит завершить текущий цикл. Уже исполняющийся шаг заканчивается |
| `shutdown()` | Завершает сеанс, закрывает игровые сцены и движок, освобождает модули, снимает принадлежащую плееру инициализацию |

У статистики три поля. `frames` считает завершённые вызовы `step`,
`simulated_time` суммирует переданные им интервалы до умножения на
`scene.time_scale`, `exit_code` хранит код выхода. Это накопленные
показания экземпляра. Они сохраняются и после `shutdown()`.
Для независимого опыта удобнее создать новый `HeadlessRuntime`.
Ссылки на сущности закрытых сцен утрачивают силу.

Функция `run_headless_project(root, identity, frames=200, dt=0.01)`
создаёт экземпляр, выполняет расчёт и закрывает его в `finally`.
Наружу выходит только статистика. Вариант `frames=None` соответствует
`run_forever` с ожиданием.

## Перемена места

После каждого шага `run.scene` и `run.scene_name` указывают на текущую
главную сцену. Начальный экземпляр остаётся в каталоге сеанса.

```python
from termin.engine import require_world_context

world = require_world_context(run.scene, "journey")
if world.transition_to("Scenes/Spare.scene"):
    run.step(0.0)
    print(run.scene.name, world.primary_scene.name)
```

Когда обе сцены существуют и переход удаётся, строка содержит
`Scenes/Spare.scene Scenes/Spare.scene`. Нулевой шаг обработал запрос.
Он прибавил единицу к `frames`, оставив `simulated_time` прежним.
У [оконного плеера](https://mirmik.github.io/termin/termin-app/source-player/) после обновления есть
дополнительная стадия, на которой он переключает собственное поле `scene`
и переподключает ввод.

## Границы загрузки

| Параметр конструктора | Что меняется |
| --- | --- |
| `load_assets=False` или `--no-assets` | Плеер пропускает обход исходных ресурсов. Явно выбранная сцена читается с диска как обычно |
| `load_modules=False` или `--no-modules` | Пропускается загрузка модулей проекта. Требование создать выбранный в проекте контроллер мира остаётся |
| `include_render_resources=True` | Сохраняются перечисленные выше компоненты, разрешается импорт графических ресурсов и регистрация стандартных шейдеров, текстур, материалов и конвейеров |
| `register_builtin_resources=False` | Плеер пропускает регистрацию встроенных ресурсов. Это не очищает уже заполненные реестры процесса |
| `scene_extensions=...` | Своя последовательность идентификаторов расширений вместо стандартного мира столкновений. Явный запрос `render_mount` или `render_state` даёт `HeadlessRuntimeError` |
| `manage_bootstrap=False` | `bootstrap_player()` всё равно вызывается. За парный `shutdown_player()` отвечает владелец процесса |

По умолчанию при сканировании пропускаются типы ресурсов `material`,
`pipeline`, `shader`, `sprite_asset`, `sprite_animation_clip`,
`texture`, `tile_map_asset` и `tile_set_asset`. Остаются, в частности,
меши, префабы, документы интерфейсов и контейнеры GLB с анимациями. Ошибка загрузки
модуля останавливает запуск. Ошибка при импорте одного файла может
попасть только в лог. Успешный прогон без графики мало что говорит
о том, разрешатся ли ссылки на материалы в готовом приложении.

При запуске из CLI [синхронизация стандартной библиотеки](https://mirmik.github.io/termin/termin-app/termin-cli/)
происходит до создания `HeadlessRuntime`. Её отключает отдельный
ключ `--no-stdlib-sync`. Прямой вызов класса из Python эту операцию
не выполняет.

[Выполнение и фильтр сцены](https://github.com/mirmik/termin/blob/master/editor/termin-player/termin/player/headless.py) ·
[Ресурсы и модули](https://github.com/mirmik/termin/blob/master/editor/termin-player/termin/player/project_runtime_support.py) ·
[Аргументы плеера](https://github.com/mirmik/termin/blob/master/editor/termin-player/termin/player/__main__.py) ·
[Испытания](https://github.com/mirmik/termin/blob/master/editor/termin-player/tests/test_headless_runtime.py)
