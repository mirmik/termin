# Экран и области вывода

`termin-display` связывает поверхность для рисования, список областей
и обработку ввода. Экран можно использовать и без окна операционной
системы. За собственно [окно и показ на мониторе](https://mirmik.github.io/termin/render/windows/)
отвечает [`termin-window`](../../../graphics/termin-window/docs/index.md).
Поэтому для окна в Python подходят прямые импорты `WindowManager`
и `WindowedGraphicsSession` из `termin.window`. Сохраняется также
[явный импорт через `termin.display.window`](../python/termin/display/window.py).

## Поверхность и вывод

В C успешная установка `tc_render_surface` передаёт исключительное
владение дисплею. При отказе оно остаётся у вызывающей стороны.
У поверхности есть операция уничтожения её ресурсов и отдельная
функция освобождения хранения самой структуры. Границы заданы в
[интерфейсе поверхности](../include/render/tc_render_surface.h).

`Display.offscreen(device, width, height)` создаёт в Python дисплей
с собственной текстурой. `get_size()` возвращает размеры в пикселях,
`resize` изменяет их, `color_tex` даёт ссылку на результат.
[Реализация без окна](../src/platform/offscreen_render_surface.cpp)
хранит линейный цвет в `RGBA16F`. Преобразование в sRGB и округление
до восьми бит происходят при выводе в соответствующий формат.

Связи камеры, цели и экрана, расчёт прямоугольников и освобождение
областей разобраны в [описании вывода кадра](https://mirmik.github.io/termin/render/viewports/).
Уровень ниже — [графическое устройство](https://mirmik.github.io/termin/render/devices/).

## Ввод

[Маршрутизатор дисплея](../src/tc_display_input_router.c) выбирает
область по положению указателя, захвату и фокусу. Дальше
[игровой менеджер области](../src/tc_viewport_input_manager.c) передаёт
событие по цепочке [обработчиков](../../termin-input/docs/index.md).
У рабочего вида редактора свой менеджер.

[Координаты и правила доставки](https://mirmik.github.io/termin/interface/routing/) ·
[Сборка событий окна](../src/platform/window_input_bridge.cpp) ·
[Проверки захвата и фокуса](../tests/test_display_input_router.cpp) ·
[Требования к поверхности](../../../docs/architecture/2026-07-19-display-render-surface-contract.md)
