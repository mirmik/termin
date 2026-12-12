# EngineCore

[Цикл приложения](../../../docs/engine/loop.md) описывает шаг, запросы
к планировщику, границы кадра и пример запуска в Python.
[Сеанс игры](../../../docs/engine/world.md) определяет время жизни
контроллера мира и связи между игровыми сценами.

## Роль

В [конструкторе](../src/engine_core.cpp) движок связывает
[SceneManager](scene-manager.md) с циклом, обеспечивает регистрацию
контроллеров и контекста мира и устанавливает проверку перед
уничтожением сцены. За общие реестры встроенных типов и расширений
отвечает [termin-bootstrap](../../termin-bootstrap/src/bootstrap_core.cpp).
Заголовок движка расположен в [include](../include/termin/engine/engine_core.hpp),
интерфейс Python — в [bindings](../bindings/engine_core_bindings.cpp).

## Цикл кадра

При работе через `tick_and_render` движок сначала выполняет переход
между сценами и обновление реестра. Если нужна стадия рендеринга,
[RenderingManager](rendering-manager.md) вызывает `prepare_render`
перед первой фактической работой для сцены. После `render_pending`
движок вызывает обработчик `after_render`.

## Интеграция с host

Управляющий цикл может опрашивать приложение каждый кадр или ждать
событий. В [контракте ожидания](event-loop.md) описаны взаимодействие
потоков и условия пробуждения. Правила освобождения ресурсов приведены ниже.

## Завершение runtime

`shutdown()` явно и окончательно освобождает принадлежащие engine сцены и
рендеринг. Вызов идемпотентен, но после него нельзя снова запускать loop,
подключать loop client или выполнять кадры. `shutdown()` нельзя вызывать, пока
`run()` ещё исполняется.

Если `RenderEngine` использует графическое устройство, принадлежащее host,
composition root обязан завершать приложение в таком порядке:

1. `EditorSession.prepare_engine_shutdown()` отключает loop client и снимает
   frontend-интеграции;
2. `EngineCore.shutdown()` разрушает engine-owned потребителей графического
   устройства;
3. `EditorSession.close()` разрушает окна и их per-window presentation
   resources.
4. После того как engine-owned GPU resources и все окна уничтожены,
   `WindowedGraphicsSession.close()` сначала закрывает канонический
   `tgfx::GraphicsHost`, затем platform state оконной системы.

`tgfx::GraphicsHost` является единственным владельцем graphics domain и явно
инжектируется в `RenderEngine`; восстановление второго cache/context из
process-global device запрещено. `BackendWindowSystem` владеет только platform
bootstrap, а `BackendWindow` — только native/presentation state. Session
фиксирует lifetime: окна → GraphicsHost → platform bootstrap.

Деструктор `EngineCore` вызывает `shutdown()` как страховку, но host не должен
полагаться на него при borrowed graphics device: владелец устройства обязан
быть ещё жив во время явного shutdown.

## Профилирование

Когда profiling включен, loop владеет границами profiler frame. UI-work можно
включить или приглушить как единую секцию `UI`; приглушение исключает UI только
из дерева секций, но не из raw `active_ms`. Host может открывать устойчивые
дочерние фазы внутри `UI`. Native editor использует `Events`, `Queued Work`,
`Project Watch`, `Observers & Input`, `Debug Tools`, `UI Schedule` и
`UI Compose`.

Cadence измеряется по `steady_clock` отдельно от времени размеченных секций.
Перед scheduler resync фиксируются фактический start-to-start interval и
опоздание относительно ожидаемого старта. Поэтому кадр, который не уложился в
deadline, остается видимым в истории даже когда loop пропускает попытку
«догнать» старое расписание.

`SceneManager Tick` покрывает полный scene tick, включая служебную работу между
обновлениями отдельных сцен. Внутри `Scene Update` scene scheduler размечает
фазы `Start`, `Fixed Update`, `Update`, `Extensions`, а component-фазы — ещё и
конкретные экземпляры в форме `Type @ Entity [source]`. Устаревших режимов
`profile_components` и `detailed_rendering` нет: детализация задаётся явными
стабильными секциями во владельцах подсистем, чтобы профиль не менял структуру
от скрытого глобального флага.
