# termin-skeleton

[Скелет](../../../docs/animation/skeleton.md) можно вычислить без сцены.
Пакет `termin.skeleton` поставляет ресурс `TcSkeleton` и экземпляр
`SkeletonInstance`. Сопоставление сущностей костям выполняет
[адаптер движка](../../../engine/termin-components/termin-components-skeleton/docs/index.md).

## Замена скелета

В Python [`set_bones`](../cpp/bindings/skeleton_module.cpp) принимает
описания костей с `Mat44`, `Vec3`, `Quat` и `Vec3`. Для чисел, записанных
по столбцам, есть `Mat44.from_column_major`.
[Реестр](../src/tc_skeleton_registry.c) проверяет все индексы, отсутствие
циклов, матрицы и локальные позы. До замены целиком подготавливает
новые массивы костей и корней. Внешней записи в эти массивы нет.
У `tc_bone` сохранена раскладка в 280 байт, а `tc_skeleton_bone_desc`
хранит типизированные значения преобразований. Потребителям старого API
с изменяемыми костями нужна пересборка.

Обёртка [TcSkeleton](../include/termin/skeleton/tc_skeleton_handle.hpp)
владеет ссылкой на запись с поколением. `tc_skeleton_destroy` откажет,
пока есть удерживающие ссылки. Рост пула может изменить адрес записи.
Указатель из `tc_skeleton_get()` заимствован до следующего изменения
реестра. Долгоживущий объект хранит дескриптор.

## Версия и матрицы

[SkeletonInstance](../src/skeleton_instance.cpp) владеет копией ссылки
на ресурс. Смена `tc_resource_header.version` сбрасывает локальные правки
при следующей синхронизации, даже если число костей не изменилось.
Неудачная замена сохраняет старую версию и старую позу.

`update()` пересчитывает матрицы из локальных поз.
`update_from_world_matrices` строит их из готовых мировых преобразований
относительно заданного корня. В Python `get_bone_matrices()` вызывает
первый из этих путей, поэтому для проверки уже подготовленного рендерером
массива лучше читать копию `SkinnedMeshRenderer.get_bone_matrices_flat()`.

[Проверки C++](../tests/test_skeleton_instance.cpp) ·
[Проверки Python](../tests/test_skeleton_bulk_bones.py)
