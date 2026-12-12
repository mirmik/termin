# Компонент плавных переходов

`TweenManagerComponent` из `termin.tween_components` принадлежит одной
сущности и управляет движениями многих. При обновлении компонент
передаёт время своему `manager`, при снятии очищает его. Удаление
одной из целей отменяет только её движения на ближайшем шаге.

В полном SDK доступен также отложенный импорт `TweenManagerComponent`
из `termin.tween`. В [самом менеджере](../../../../graphics/termin-tween/docs/index.md)
зависимости от подсистемы сцен нет.

[Методы и управление временем](https://mirmik.github.io/termin/animation/tween/) ·
[Проверки удаления и повторного доступа](../tests/test_tween_component_package.py)
