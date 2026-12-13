# Плавные переходы

`termin.tween` предоставляет `TweenManager`, состояние `TweenState`,
кривые `Ease` и три перехода для положения, поворота и масштаба.
Менеджер получает время снаружи через `update(dt)`. Для нового вида
перехода у наследника `Tween` определяется метод `_apply(t)`.

Пакету достаточно `Vec3` и `Quat` из `termin.geombase`. Объект,
чьей позой управляет переход, предоставляет `local_pose()` и `relocate(pose)`.
Обычный импорт `termin.tween` оставляет модуль сцены незагруженным.
[Компонент игрового кадра](../../../engine/termin-components/termin-components-tween/docs/index.md)
поставляется отдельно в полном SDK. Его точка входа —
`from termin.tween_components import TweenManagerComponent`.
В `termin.tween.__all__` входят только семь имён самого пакета.
[Пример с флагом](../../../docs/districts/graphics/boundaries.md)
работает и в отдельной установке Graphics.

[Начальная поза, время и интерфейс менеджера](https://mirmik.github.io/termin/animation/tween/) ·
[Проверки на собственной реализации трансформации](../tests/test_tween_core.py)
