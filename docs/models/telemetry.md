# Что измеряет физическая панель

У [двойного маятника](pendulum.md) два шарнира. В работающем проекте
телеметрия показывает `joint_count = 0`. Оба шарнира учтены,
просто они уже вошли в координаты дерева. Их следует искать
в другой графе, `reduced_dof_count`.

## Снимок мира

В C++ `FEMPhysicsWorldComponent::telemetry()` возвращает значение
`FEMPhysicsTelemetry`. В Python это свойство `world.telemetry`.
Снимок можно сохранить и сравнить со следующим. Показания в нём
не обновляются вслед за сценой.

| Поле | Что сосчитано |
| --- | --- |
| `body_count` | Отдельные тела, звенья деревьев и свободные основания |
| `joint_count` | Явные осевые шарниры к миру и между отдельными телами |
| `articulation_count` | Число расчётных деревьев |
| `reduced_dof_count` | Степени свободы этих деревьев вместе с шестью на каждую подвижную базу |
| `motor_count`, `saturated_motor_count` | Зарегистрированные двигатели и число вышедших на предел |
| `successful_steps`, `simulated_time` | Принятые шаги и сумма их длительностей в секундах |

У [робота на четырёх ногах](https://github.com/mirmik/termin/blob/master/test-projects/fem-standing-robot/Scenes/Main.scene)
по два сустава на ногу. В отчёте девять тел, одно дерево,
четырнадцать степеней свободы и восемь двигателей. Восемь скоростей
в суставах ещё не определяют, стоит ли робот на ногах или летит
вниз вместе с ними. Для этого нужны шесть скоростей основания.

Для отдельного анализа панель не требуется. Функция
принимает уже запущенную сцену, в которой мир назван как в примерах.

```python
from termin.physics_fem import FEMPhysicsWorldComponent

def sample(scene):
    entity = scene.find_entity_by_name("FEM Physics World")
    if entity is None:
        raise LookupError("В сцене нет сущности FEM Physics World")
    world = entity.get_component(FEMPhysicsWorldComponent)
    if world is None:
        raise LookupError("На сущности нет расчётного мира")
    t = world.telemetry
    if not t.initialized:
        raise RuntimeError(f"Мир остановлен после {t.successful_steps} шагов")
    return t.successful_steps, t.total_energy - t.initial_total_energy
```

Счётчик особенно полезен, когда один кадр вмещает несколько
[шагов сцены](https://mirmik.github.io/termin/termin-scene/architecture/). Время на часах
сцены хранится с двойной точностью, но в `fixed_update` длительность
приходит как `float`. Поэтому 2000 шагов по 10 мс дают в
`simulated_time` около 19,99999955 с. Для поиска двух записей одного
шага проще сравнить номера.

## Энергия, работа и реакция

`initial_total_energy` и `total_energy` охватывают движущиеся тела
и механизмы. Разность измеряется в джоулях. Для каждого [двигателя](motor.md)
мощность получается умножением фактического усилия на скорость
после шага. Сумма этих произведений даёт `motor_power` в ваттах.
В `motor_work` накапливается её произведение на длительность каждого
успешного шага. Это численная сумма по конечным скоростям. Даже без
потерь она не обязана сойтись с изменением механической энергии
до последнего знака.

В QOpt у `friction_work` другой интервал. Это суммарная работа трения
**за последний шаг**. Показание `normal_impulse_sum` в Н·с тоже
относится к одному шагу. `normal_reaction_sum` даёт сумму величин
реакций в ньютонах, `normal_reaction_linf` — наибольшую. Сложение
величин не учитывает направления. Сравнение с весом разумно для
покоя на плоском горизонтальном полу, где все нормали смотрят вверх.

Робот начинает падение с высоты основания 3,36 м с небольшим наклоном.
В первом шаге с опорой, на 0,592 с, зарегистрирована одна точка
и около 2242 Н. К пятой секунде точек четыре, реакция близка
к 109,9 Н — весу 11,2 кг. В этом же отсчёте две точки ещё сообщают
скольжение. Совпадение реакции с весом говорит лишь о вертикальной
составляющей движения. Подробности расчёта — в статье
[«Какая точка коснулась пола»](patches.md).

## От снимка к виджету

`FEMPhysicsHudComponent` находится на одной сущности с
[`UIComponent`](../interface/screen.md). Мир выбирается по
`world_entity_name`, по умолчанию `FEM Physics World`. В документе
нужны четыре именованные метки `energy_value`, `energy_change`,
`simulation_value` и `topology_value`. `motor_value`, `contact_value`
и `friction_value` добавляют сводные показания. Для `body_value`
можно указать `tracked_body_entity_name`.

`refresh_interval` по умолчанию равен 0,1 с, нижняя граница — 0,016 с.
Обновление идёт из обычного `update`. За один вызов на панель попадёт
не более одного снимка, даже если мир за это время успел сделать
несколько десятков шагов. Короткий удар между обновлениями может
ни разу не появиться на графике.

В сборке с [tcplot](../interface/plots.md) используются виджеты
`termin.gui.Plot2D`. Стандартные имена `servo_plot`, `servo_effort_plot`,
`contact_gap_plot` и `contact_reaction_plot` можно менять в полях
компонента. Для регулятора выбирают `servo_entity_name`.
`plot_history` задаёт длительность истории в секундах, по умолчанию
30, минимум одна секунда. В отдельном Python-процессе для чтения
такого `.uiscript` загрузчиком сначала импортируют `termin.plot.gui_native`,
чтобы зарегистрировать тип графика.

У панели есть и пишущая сторона. Если задан `servo_group_root_entity_name`,
компонент при обновлении проверяет состояние флажка
`servo_group_checkbox_name` (по умолчанию `servo_group_enabled`)
и при изменении включает или выключает регуляторы в указанной ветви.
Это действие меняет дальнейшую историю движения.

[Снимок состояния](https://github.com/mirmik/termin/blob/master/engine/termin-components/termin-components-physics-fem/src/world_state.cpp) ·
[Обновление панели](https://github.com/mirmik/termin/blob/master/engine/termin-components/termin-components-physics-fem-ui/src/components.cpp) ·
[Документ робота](https://github.com/mirmik/termin/blob/master/test-projects/fem-standing-robot/UI/robot_hud.uiscript)
