# Обработчики и устройства ввода

`termin-input` определяет возможность компонента `input`, таблицу
[`tc_input_vtable`](../include/core/tc_input_component.h) и маску источников.
Выбрать получателя на экране помогает [`termin-display`](../../termin-display/docs/index.md).
Связь с дисплеем — причина, по которой в Python классы событий доступны из
`termin.input`, а регистрирует их модуль `termin.display._display_native`.
В каждом таком событии есть дескриптор области вывода. Перечисления
`Key`, `Action`, `MouseButton` и `Mods` предоставляет `termin.base`.

Для собственного обработчика в C++ есть
[`InputHandler`](../include/termin/entity/input_handler.hpp), в Python —
[`InputComponent`](../python/termin/input/input_component.py). При подписке
по умолчанию принимается `INPUT_SOURCE_RUNTIME`. Рабочий вид редактора
требует бита `INPUT_SOURCE_EDITOR`. Приоритет, обход и различия языков
описаны в [справочнике по событиям](https://mirmik.github.io/termin/interface/handlers/).

## Устройства и пространственный ввод

[`InputDeviceRegistry`](../include/termin/input/input_device_registry.hpp)
связывает строковое имя с физическим устройством. Жизнью состояния
управляет поставщик, в таблице хранится указатель. Запись об устройстве
обновляется отдельно от содержимого этого состояния.

В C++ `termin::xr::XrInput::get_state("xr")` даёт состояние комплекта.
В `XrRigInputState` есть голова и обе руки, у каждой руки — отклонение
рукоятки, скаляр `select`, позы `aim_pose` и `grip_pose`. За перевод
из осей OpenXR отвечают средства запуска XR. В пространстве `XrOrigin`
направо идёт +X, вперёд +Y, вверх +Z. Продолжение до мировой позы и
выбор цели относятся к [компонентам сцены](../../termin-components/termin-components-render/docs/index.md).

[Возможность `world_pointer_surface`](../include/termin/input/tc_world_pointer_surface.h)
описывает две операции. По лучу можно найти точку на поверхности, затем
передать ей событие с нормированными координатами. Часть протокола,
описывающая поверхность, независима от устройства и способа рисования.
