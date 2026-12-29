# Генератор меша в сцене

У процедурной стены в файле сцены есть чертёж, но список треугольников
может быть пуст. После загрузки Termin заново строит геометрию по
чертежу. Камера, коллайдер и другие потребители находят готовый меш
в обычном [MeshComponent](../assets/meshes.md).

За чертёж отвечает `ProceduralMeshComponent`. У `ScriptMeshComponent`
вместо чертежа хранится программа. Оба компонента требуют
`MeshComponent` на той же сущности. При добавлении генератора
недостающий компонент появляется автоматически. Для вывода на экран
отдельно нужен [MeshRenderer](../render/items.md).

## Когда появляется геометрия

В этом примере `scene` — только что созданная сцена `TcScene`.
Стенка расположена в плоскости XZ, в порядке обхода точек первая
сторона направлена вправо, вторая вверх.

```python
from termin.engine import SceneMode
from termin.mesh.components import MeshComponent, ProceduralMeshComponent

entity = scene.create_entity("Стенка")
model = ProceduralMeshComponent(document_name="Стенка")
entity.add_component(model)
model.add_contour_from_points([(0, 0, 0), (4, 0, 0), (4, 0, 3), (0, 0, 3)])
if not model.add_extrude_operation(height=0.25):
    raise ValueError("Не удалось выбрать эскиз")
output = entity.get_component(MeshComponent)
print(output.mesh.is_valid)
scene.set_mode(SceneMode.PLAY)
print(output.mesh_is_generated, output.mesh.triangle_count)
```

До включения сцены выводится `False`. Чертёж уже можно сохранить.
При активации генерируется прямоугольная призма. Вторая строка —
`True 12`. После записи сцены и загрузки в новый экземпляр повторяется
тот же переход. В данных `MeshComponent` выставлено `mesh_generated`,
а вместо UUID временного ресурса записано `{"type": "none"}`.

У компонента `add_contour_from_points` и `add_extrude_operation`
возвращают признак успеха правки. У самого [документа](document.md)
одноимённые вызовы возвращают созданные объекты. Если в чертеже две
плоскости с контурами, нужную указывают через
`model.add_extrude_operation_for_sketch(sketch_id, height=…)`.
Для прямой работы со связями и параметрами доступен `model.document`.

| Операция | Как влияет на построение |
| --- | --- |
| `model.mark_dirty()` | Отмечает необходимость пересчёта |
| `model.regenerate_if_needed()` | Проверяет признак изменения, имя, содержимое документа и наличие живого сгенерированного меша |
| `model.regenerate()` | Безусловно пробует построить меш. Возвращает `True` при успешной публикации |
| `model.auto_regenerate` | По умолчанию включено. Пересчёт запрашивается при активации и после правок через методы компонента в активной сцене |

Если правки вносятся напрямую в `model.document`, генератор не получает
уведомления о каждой точке. После серии изменений его можно пометить
через `mark_dirty()` и вызвать `regenerate_if_needed()`. Особенно это
удобно при построении в уже работающей сцене. Пустой чертёж и эскизы
без объёмных операций не дают меша. После удаления последней операции
`regenerate()` убирает ранее сгенерированный меш и возвращает `True`.
Меш, назначенный вручную, при этом остаётся на месте.

`document_to_mesh3` собирает в один массив геометрию непустых
[корневых тел](procedural.md). Если две детали пересекаются,
внутри сохранятся поверхности обеих. Для удаления внутренних граней
нужно объединить тела операцией `union` до преобразования в меш.
Если построение по операциям не удалось, `regenerate()`
вернёт `False` до публикации. На экране может остаться прежняя
стена. При успешной правке уже сгенерированный `TcMesh` обновляется
на месте, а `notify_mesh_changed()` сообщает о новой ревизии.

## Программа вместо чертежа

```python
from termin.mesh.components import ScriptMeshComponent

frame = ScriptMeshComponent(
    script=(
        "plate = rect(6, 3)\n"
        "window = rect(2, 1.5)\n"
        "result = plate - window"
    ),
    contour_height=0.4,
    mesh_name="Рама",
)
```

После добавления `frame` к сущности и активации сцены получится
рамка толщиной 0,4. В тексте программы использованы имена из
[интерфейса CSG](solids.md). На выходе здесь `Contour`. Именно
поэтому толщина взята у компонента.

`script` может содержать одно выражение, например `box(2)`, или
несколько инструкций с присваиванием в `result` либо `mesh`.
Если заданы оба имени, выбирается `result`. Допустимы три типа.

| Результат | Действие `generate()` |
| --- | --- |
| `Contour` | Выдавить на `contour_height` и перевести тело в меш |
| `Solid` | Создать `TcMesh` с указанными `mesh_name` и `flat_shading` |
| `TcMesh` | Опубликовать имеющийся ресурс как сгенерированный |

`auto_generate` и `flat_shading` по умолчанию включены,
`contour_height` равен 1. При активации сравниваются программа, имя,
высота и режим нормалей с последней удачной сборкой. Если в работающей
сцене заменить текст, для немедленного пересчёта служит `generate()`.
Он ничего не возвращает. Ошибка исполнения или неподдерживаемый тип
результата попадает в журнал, прежний меш при этом остаётся на месте.

Текст исполняется интерпретатором Python внутри приложения. В его
пространство имён заранее включены примитивы CSG, функции преобразования,
`math` и несколько встроенных функций. С такими сценами следует
обращаться так же, как с кодом проекта.

[Документ на сущности](https://github.com/mirmik/termin/blob/master/engine/termin-components/termin-components-mesh/python/termin/mesh/components/procedural_mesh_component.py) ·
[Скриптовый генератор](https://github.com/mirmik/termin/blob/master/engine/termin-components/termin-components-mesh/python/termin/mesh/components/script_mesh_component.py) ·
[Проверка восстановления](https://github.com/mirmik/termin/blob/master/engine/termin-components/termin-components-mesh/tests/test_procedural_mesh_component.py)
