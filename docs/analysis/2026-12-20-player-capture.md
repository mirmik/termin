# Когда Player готов к снимку

В проверке `DeferredPrototype` на 32-м шаге Player уже показывал небо,
но RGB базового цвета во всём G-buffer был нулевым. На 60-м шаге
геометрия появилась, а к 96-му содержимое буфера снова изменилось.
Во всех трёх точках запрос сцены имел состояние `READY`, переход —
`SUCCEEDED`. Сохранение PNG само по себе прошло бы успешно в любой
из них.

## Два способа начать съёмку

20 декабря 2026 года, Termin `b9a8dc183`, Linux, Xvfb, Vulkan lavapipe.
В копии `test-projects/deferred-prototype-showcase` синхронизировал
`stdlib` и открыл `Scenes/Main.scene` через `PlayerRuntime.initialize()`.
Окно 320 × 200, игровая камера `Main Camera`, режим `PLAY`. После
стартовой активации вызывал `EngineCore.tick_and_render(1 / 60)`.
Перед четвёртым шагом подключил пять наблюдателей графа и оставил их
до конца серии. На выбранных шагах считал первые десять знаков SHA-256
от байтов RGBA float32 выхода `base_ao_res`.

| Шаг после активации | Обычная загрузка, один прогон | С предзагрузкой, два прогона |
| --- | --- | --- |
| 4, 8, 16, 32 | `7b331c02e3` | `0d1193e852` |
| 60, 64 | `c58d90e894` | `0d1193e852` |
| 96, 128 | `0d1193e852` | `0d1193e852` |

При активации входной сцены `PlayerSession` использует
`SceneResourcePolicy::skip()`. Во второй серии сразу после инициализации
дождался `LOADED` у `preload_resources(collect_scene_resources(player.scene))`.
В наборе было четыре корневых ресурса. [Выбор ресурсов](../engine/world.md#scene-resource-policy)
ограничивает гарантию. У появившейся позднее мини-карты, например,
есть собственное условие готовности. Номер шага, на котором закончится
фоновая работа, зависит от скорости загрузки и отрисовки.

## Пять выходов за одну отрисовку

В SDK этот приём доступен через
[`player.capture_stages()`](../diagnostics/graph.md#player-stages).
Ниже приведена исходная проверка механизма на уровне отладчика.

В отдельном запуске после той же предзагрузки вызвал функцию ниже.
Она рассчитана на единственную цель примера и имена проходов
[`DeferredPrototype`](../render/deferred.md). У каждого выхода свой
[наблюдатель](../diagnostics/graph.md). Все запросы выставлены до начала
одного исполнения графа. Так можно получить промежуточный цвет, даже
если следующий проход перезапишет ту же текстуру.

```python
from contextlib import ExitStack

import numpy as np
from termin.engine import FrameGraphDebugger


def capture_stages(player):
    manager = player.rendering_manager
    pipeline = player.viewport.render_target.pipeline
    outputs = {
        "Standard G-buffer": "base_ao_res",
        "Deferred Lighting": "output_res",
        "Bloom": "output_res",
        "ColorGrading": "output_res",
        "UIWidgets": "output_res",
    }
    with ExitStack() as stack:
        models = {}
        for name, field in outputs.items():
            resource = pipeline.get_pass(name).get_field(field)
            model = FrameGraphDebugger(manager)
            stack.callback(model.close)
            model.refresh()
            if len(model.targets) != 1 or resource not in model.resources():
                raise RuntimeError(f"Cannot select a unique target for {name} / {resource}")
            model.request_resource(resource)
            models[name] = model

        manager.render_pending(force=True)
        device = manager.render_engine.tgfx2_device
        images = {}
        for name, model in models.items():
            cap = model.capture
            if not cap.has_capture() or cap.is_depth:
                raise RuntimeError(f"{name} capture failed ({cap.error or model.state})")
            rgba = np.empty((cap.height, cap.width, 4), dtype=np.float32)
            if not device.read_texture_rgba_float(cap.capture_tex, rgba):
                raise RuntimeError(f"{name} readback failed")
            images[name] = rgba
        return images
```

Максимум RGB после `Bloom` составил 2,765625, после `ColorGrading` —
около 0,947. При [записи обычного PNG](../diagnostics/screenshot.md)
все значения выше единицы обрезались бы. В примере нет видимых виджетов.
При съёмке HUD нужно выбрать границу конкретного конвейера. Например,
в ChronoSquad между `ColorGrading` и `UIWidgets` есть `InteractionHints`.
Окончательную композицию всех областей можно прочитать через
`capture_player_screenshot(player, output_path=...)` после той же отрисовки.

## Какие часы идут

`render_pending(force=True)` [пересобирает изображение](../render/frame.md)
без обновления сцен. Этот приём использует `xvfb-run -a task smoke:scaled-normals`.
Проверка ждёт объявленные ресурсы с тайм-аутом, меняет геометрию
и сравнивает [освещение](../render/normals.md) на неподвижной сцене.

`tick_and_render(0)` вызывает `update` и `late_update`. В ChronoSquad
даже при нулевом интервале `Chronosphere::update` может приблизить время
к цели перемотки и изменить множитель скорости. Один шаг движка также
может включать разное число игровых тиков. Для кадра с заданным номером
тика игры сценарий должен проверять часы самой игры.

Прямой вызов `EngineCore` в первом опыте обходит
[оконный цикл Player](../architecture/2026-07-15-player-and-runtime-boundary.md).
После трёх шагов по 1/60 `active_runtime()` возвращал `None`, а
`player.delta_time` оставался нулевым. Для сценария с переходами между
сценами хосту нужно ещё опубликовать актуальные сцену, камеру и область
вывода и перенаправить ввод.
