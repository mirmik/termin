# Кинематические пары

[`RotatorComponent`](../components/rotator_component.cpp) поворачивает
сущность вокруг локальной оси, [`ActuatorComponent`](../components/actuator_component.cpp)
сдвигает вдоль неё. У обоих компонентов есть нулевая поза и одна
числовая координата. [`ArticulationComponent`](../components/articulation_component.cpp)
собирает из них расчётное дерево. Его модель определена в
[`termin-robotics`](../../../../physics/termin-robotics/README.md).

* [Поза, ось, единицы и время жизни модели](https://mirmik.github.io/termin/models/frames/).
  В частности, при добавлении узла берётся текущая поза, а после
  загрузки сцены восстанавливается ранее сохранённое начало отсчёта.
* [Обобщённые координаты и движение точки](https://mirmik.github.io/termin/models/articulation/).
  Порядок индексов, пробная конфигурация и свободное основание.
* [Слежение за точкой](https://mirmik.github.io/termin/models/tracking/).
  Кому принадлежат расчёт, интегрирование и изменение сущностей.
* [Самостоятельная цепь Python](https://mirmik.github.io/termin/models/chain/).
  У `KinematicChain3` путь идёт от наконечника к основанию.
  Собственная матрица чувствительности использует угловые строки
  перед линейными.

[Решение о подвижных системах координат](../../../../docs/architecture/2026-08-04-articulation3d-moving-frame-chain.md) ·
[Тест модели сцены](../tests/test_articulation_component.cpp) ·
[Проверки цепей и ветвлений](../tests/kinematic_chain_test.py)
