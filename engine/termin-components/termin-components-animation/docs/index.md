# termin-components-animation

[AnimationPlayer](../../../../docs/animation/player.md) выбирает клип
по имени и связывает его данные с сущностями. Дорожки импортированной
модели обращаются к `node_targets` по индексу исходного узла. Старые
каналы ищут имя сначала в скелете, затем в этой таблице.

| Интерфейс | Назначение |
| --- | --- |
| [C++](../include/termin/animation/animation_player.hpp) | `termin::AnimationPlayer`. При изменении привязок работающего компонента нужны `add_clip`, `set_clips`, `set_node_targets` |
| [Python](../cpp/bindings/animation_component_module.cpp) | `from termin.animation_components import AnimationPlayer`. Установка свойств и запись из инспектора обновляют привязки через тот же интерфейс |
| [Данные клипа](../../../../graphics/termin-animation/docs/index.md) | Независимая от сущностей библиотека `termin-animation` |
| [Контроллер](../../termin-components-skeleton/docs/index.md) | Связывает кости с сущностями, чьи преобразования получает проигрыватель |

Кэш соответствия дорожек и каналов зависит от версии содержимого клипа.
При новой версии, другой цели, замене набора или смене клипа соответствие
нужно построить заново. Вызов загрузчика и даже запись в журнал могут
передать управление прикладному коду. Поэтому
[реализация](../src/animation_player.cpp) повторно разрешает дескриптор
и отказывается от частичного результата при смене версии.

[Проверки адресации, ленивой загрузки и замены](../tests/test_animation_player_node_targets.py)
