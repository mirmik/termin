# Lifecycle

Порядок вызовов для object-компонентов (`tc_component`) в сцене.

## Активность и исполнение

| Режим | Активна | Исполняет игру | Работа в кадре |
|---|---|---|---|
| `INACTIVE` | Нет | Нет | Можно собирать, загружать, проверять и сохранять граф сцены. |
| `STOP` | Да | Нет | Доступны сервисы активной сцены и редакторский цикл для `active_in_editor`. В этом режиме также находится поставленная на паузу игра. |
| `PLAY` | Да | Да | Выполняется полный цикл симуляции. |

Новая сцена создаётся в `INACTIVE`. В тот же режим можно вернуть уже
работавшую сцену. Обе сохраняют сущности, идентификаторы, ссылки и настройки.
Состояния активности и исполнения вычисляются из одного `SceneMode`. В C это
`tc_scene_is_active` и `tc_scene_is_playing`, в Python — свойства
`scene.is_active` и `scene.is_playing`, в C# — `Scene.IsActive` и
`Scene.IsPlaying`. Роль экземпляра в `SceneManager`
(`AUTHORING` или `RUNTIME`) и подключение к рендеру задаются отдельно.

### Сборка сцены из кода

Примеры записи сцены и префаба из одного графа и загрузки экземпляров есть
в [справочнике по генерации](https://mirmik.github.io/termin/scene-generation/).

Генератор создаёт обычную `TcScene`, сущности и компоненты, задаёт поля и
вызывает обычный `serialize()`. В конструкторе, сеттерах сериализуемых полей,
`on_added_to_entity` и `on_added` компонент устанавливает данные модели
и локальные связи. Например, кинематическое звено сохраняет исходную позу
из трансформа сущности. Ссылке на меш достаточно UUID, чтобы пройти цикл
загрузки и сохранения. Создание окна, запуск аудио, чтение геометрии и
регистрация физической формы происходят при активации соответствующей
подсистемы или при явном запросе данных.

Генератор может запросить геометрию в любом режиме. Raycast по файловому
мешу загружает его вершины при первом обращении. Для луча через примитивный
box-коллайдер визуальный меш сущности не нужен. Если исходную геометрию
должен вычислить скрипт, генератор может явно вызвать `generate()` или
`regenerate()` перед запросом. При обычном открытии сцены автоматическую
генерацию запускает активация. Возврат в `INACTIVE` завершает участие в
активных сервисах. Уже загруженные данные ресурсов могут оставаться в кэше.

Для генератора на штатных нативных компонентах достаточно `bootstrap_runtime()`
и импорта используемых типов. `bootstrap_player()` дополнительно регистрирует
Python-компоненты и render passes. Загрузка проектных модулей, регистрация
каталога ассетов и явный импорт исходных файлов — отдельные операции.

Пример генератора сохраняет обычный файл сцены через `SceneManager`.
UUID меша известен из проекта, а его файл понадобится при чтении геометрии.

```python
from termin.bootstrap import bootstrap_runtime
from termin.engine import SceneKey, SceneManager, SceneRole
from termin.mesh import tc_mesh_declare
from termin.mesh.components import MeshComponent

bootstrap_runtime()
manager = SceneManager()
key = SceneKey("bridge", SceneRole.AUTHORING)
scene = manager.create_scene(key)
try:
    deck = scene.create_entity("Deck")
    geometry = MeshComponent()
    geometry.mesh = tc_mesh_declare("a5dc60bb-84f4-4f48-8653-a98029741329", "Bridge deck")
    deck.add_component(geometry)
    if not manager.save_scene(key, "Bridge.scene"):
        raise OSError("Could not save Bridge.scene")
finally:
    manager.close_all_scenes()
```

Для запроса `CollisionWorld.raycast` в неактивной сцене подготавливаются
коллайдеры слоёв, попадающих в маску запроса. Для выпуклой оболочки может
понадобиться исходный меш. Если он входит в GLB, существующий импортёр
читает контейнер целиком и заполняет его дочерние ресурсы.

## Добавление компонента

При `tc_entity_pool_add_component(pool, entity, c)`:

1. Устанавливается `c->owner`.
2. Вызывается `retain`, если `factory_retained == false`.
3. Компонент регистрируется в scene-списках (`pending_start`, `update`, `fixed_update`, `late_update`) и capability-индексах.
4. Вызывается `on_added_to_entity`.
5. Вызывается `on_added`.
6. Если компонент оказался в активной сцене, вызывается `on_scene_active`.

Тот же хук приходит присоединённым компонентам при переходе из `INACTIVE` в
`STOP` или `PLAY`. Событие означает, что **этот компонент оказался в активной
сцене**. Оно доставляется один раз за период участия независимо от `enabled`
и `active_in_editor`. Прямое переключение `STOP ↔ PLAY` сохраняет участие.
Подсистемы, которым важен именно запуск игры или пауза, могут подписаться
на событие сцены `tc.scene.mode_changed` с полями `previous_mode` и `mode`.

Набор scheduler-фаз изменяется через
`tc_component_set_lifecycle_capabilities`. Для уже добавленного компонента
операция синхронно обновляет три scene index (`update`, `fixed_update`,
`late_update`). Прямое изменение флагов после регистрации не является частью
публичного контракта.

Каждый `tc_component` независимо хранит три числовых scheduler priority:
`update_priority`, `fixed_update_priority` и `late_update_priority`. Это
свойства компонента, а не владеющей `Entity`:
компоненты на одной entity могут исполняться в разном порядке. Внутри каждой
фазы большее значение исполняется раньше, default равен `0`, а равные значения
сохраняют детерминированный порядок регистрации. Setter выполняет live reindex
только соответствующего scene index. Изменение priority одной фазы не влияет на
остальные.

Константы `EARLY = 100`, `DEFAULT = 0`, `LATE = -100` являются именованными
точками числового порядка, но не создают дополнительных lifecycle-фаз.
Подсистемы могут давать им более предметные имена, например `FixedControl`,
`FixedPhysics` и `FixedPostPhysics`.

В C++ этот базовый fixed-step контракт доступен как
`fixed_update_priority::control`, `fixed_update_priority::physics` и
`fixed_update_priority::post_physics`. Это лишь удобные точки на числовой
шкале: компоненты могут выбирать любые целочисленные значения между ними и за
их пределами.

Период fixed-цикла хранится в сериализуемом свойстве сцены
`fixed_timestep`. Редактор показывает обратную величину как `Fixed Update, Hz`
в `Scene → Scene Properties`. Таким образом, частота относится к конкретной
сцене, а не к отдельному physics-компоненту.

Сериализуемое свойство `time_scale` масштабирует runtime-время всей сцены до
накопления fixed-шагов. Значение `0` приостанавливает simulation time, а
положительные дробные значения растягивают симуляцию по wall time, не меняя
сам `fixed_timestep`: каждый `fixed_update` по-прежнему получает полный
фиксированный шаг. Тем же масштабированным `dt` пользуются runtime `update`,
scene extensions и `late_update`. Служебный `tc_scene_editor_update` намеренно
остаётся на немасштабированном wall time, чтобы time scale сцены не замедлял
редакторские инструменты.

## Основной update-цикл

`tc_scene_update(scene, wall_dt)` работает в `PLAY`. Сначала он вычисляет
`dt = wall_dt * time_scale`, после чего исполняет:

1. **start** — для компонентов из `pending_start` (с учётом `enabled`).
2. **fixed_update** — в цикле по `accumulated_time` и `fixed_timestep`.
3. **update** — обычный кадровый update.
4. **extensions** — `tc_scene_ext_on_scene_update`.
5. **late_update** — зависимые кадровые вычисления после всех обычных
   component/extension updates.

Компонент обновляется только если:

- `component.enabled == true`
- владеющая сущность либо невалидна, либо `entity.enabled == true`

При включённом hierarchical profiling scheduler создаёт устойчивое дерево
`Start / Fixed Update / Update / Extensions / Late Update`. В component-фазах каждый
вызванный экземпляр компонента получает дочернюю секцию вида
`TypeName @ EntityName [source]`. Повторные вызовы того же экземпляра в
`fixed_update` объединяются профайлером и отражаются в `call_count`.

Длина имён ограничена `TC_PROFILER_MAX_NAME_LEN`. Для числа секций на кадр
заданного потолка нет: рабочий буфер native-профайлера растёт по необходимости
и переиспользуется между кадрами. При выключенном
profiling scheduler не строит имена секций и не выделяет для них память.

## Editor update-цикл

`tc_scene_editor_update(scene, dt)` работает в `STOP` и отбирает компоненты
с `active_in_editor == true` для `start`, `fixed_update`, `update` и
`late_update`. В `INACTIVE` оба публичных метода обновления пропускают тик.
Для ручных шагов симуляции хост сначала переводит сцену в `PLAY`.

Очередь `pending_start` не сканируется повторно в steady state. Регистрация
компонента и переходы через `tc_component_set_enabled` /
`tc_component_set_active_in_editor` увеличивают scheduler revision; editor и
runtime проходы независимо обрабатывают только новые revision. Поэтому
изменение этих полей напрямую после регистрации не поддерживается: runtime
переходы должны идти через setter API.

`start` исполняется по снимку очереди. Регистрация или удаление компонентов из
callback безопасны и будят следующий проход, не расширяя текущую итерацию.

## Render lifecycle

`late_update` является частью simulation update и выполняется даже в headless
режиме или когда кадр не будет отрисован. Авторитетное состояние сцены и
зависимые вычисления, нужные игровому коду, должны завершаться здесь.

Render lifecycle не является частью `termin-scene`. Его предоставляет
`termin-render` через capability `render_lifecycle`, а runtime хранится в уже
существующем scene extension `render_mount`.

Контракт участника состоит из `on_render_attach`, `prepare_render` и
`on_render_detach`. `attach` приходит после создания live topology,
`prepare_render` — один раз перед первой фактической render job этой сцены в
кадре, `detach` — до уничтожения pipelines и targets. Добавленный в уже
подключённую сцену участник сразу получает `attach`; удаляемый сначала получает
`detach`. Disabled component/entity не получает attach/prepare, но уже
подключённый участник всегда получает балансирующий detach.

В C++ контракт объявляется через `RenderLifecycle`, в Python — через
`RenderLifecycleComponent`. Порядок `prepare_render` задаётся capability
priority и не расширяет simulation scheduler.

`PythonComponent` участвует только в тех scheduler-фазах, методы которых
переопределены. После замены Python-класса вызывается
`refresh_lifecycle_capabilities()`, чтобы повторно вычислить override-набор и
переиндексировать attached-компонент.

## Удаление компонента

При `tc_entity_pool_remove_component(pool, entity, c)`:

1. Если компонент участвовал в активной сцене, вызывается `on_scene_inactive`. Владелец и сервисы сцены ещё доступны.
2. Компонент удаляется из scene-списков и type/capability индексов.
3. Вызывается `on_removed`, затем `on_removed_from_entity`.
4. `owner` сбрасывается в `TC_ENTITY_HANDLE_INVALID`, и вызывается `release`.

## Массовые нотификации

Сцена поддерживает массовые проходы по компонентам:

| Нотификация | Когда |
|------------|-------|
| `on_editor_start` | Запрошенная редактором подготовка. При чтении authoring-файла откладывается до входа в `STOP`. Runtime-загрузчик её не запрашивает. |
| `on_scene_active` | Вход компонента в активную сцену, включая добавление и замену компонента в уже активной сцене. |
| `on_scene_inactive` | Выход из активной сцены при её деактивации, уничтожении, перемещении или снятии компонента. |
