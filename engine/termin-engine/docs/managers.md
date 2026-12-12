# Управление сценами и выводом

У [SceneManager](scene-manager.md) есть все открытые сцены.
[RenderingManager](rendering-manager.md) знает, какие из них и куда
выводить. У приложения могут быть свои окна и области вывода, живущие
дольше одной сцены. [EngineCore](engine-core.md) согласует обновление
и вывод во времени. Решение о смене текущей сцены принимается
в [сеансе игры](../../../docs/engine/world.md).

## Модель

`SceneManager` хранит реестр, `RenderTopology` — привязки к выводу,
[ViewportRenderState](viewport-render-state.md) — состояние графических
ресурсов. Связь между ними устанавливается при подключении сцены.

## Сводка владения

| Объект | Runtime owner |
|--------|---------------|
| Scene registry | `SceneManager` |
| Scene handle memory | scene pool / scene-core |
| Scene update policy | `SceneManager` |
| Displays | host/editor создает, `RenderingManager` отслеживает |
| Editor displays | `RenderingManager`, but not scene-detached |
| Viewports created from scene configs | `RenderingManager` |
| Managed render targets | `RenderingManager` |
| Compiled scene pipelines | `RenderingManager` |
| Render engine | `RenderingManager` лениво создает сам, если engine не был передан извне |
| Цикл кадра | `EngineCore` |

## Поток кадра

```text
poll UI/input events
EngineCore.tick(dt) -> RuntimeSession, SceneManager.tick(dt)
if render needed:
  RenderingManager.render_pending(render_all_requested_this_tick)
  SceneManager.after_render callback
```

Scene update идет до render и заканчивается стадией `late_update`.
`RenderingManager` вызывает `prepare_render` участников `render_lifecycle`
непосредственно перед первой фактической render job каждой сцены.

## Типовые сценарии

### Открыть сцену в редакторе

```text
SceneManager создает/регистрирует сцену
RenderingManager подключает render topology сцены
editor регистрирует editor displays/panels
SceneManager mode = STOP
UI changes вызывают request_render()
EngineCore frame loop рендерит по запросу
```

### Запустить сцену

```text
SceneManager mode становится PLAY
tick(dt) выполняет full simulation
tick возвращает render-needed каждый кадр
RenderingManager рендерит attached scene outputs
```

### Перезагрузить pipeline asset

```text
asset изменился
RenderingManager находит live managed render targets / attached scene pipelines
old pipeline handles заменяются или scene pipelines компилируются заново
render-request callback просит pull-mode host запланировать еще один кадр
```
