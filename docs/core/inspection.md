# Поля, которые видит движок

Станционные часы знают местное время и величину смещения относительно
городских часов. Художнику в инспекторе нужно видеть, как движется
секундная стрелка. В файле сцены достаточно сохранить смещение.
Это две независимые причины описать поле в системе инспекции Termin.

Описание принадлежит **типу**. Оно доступно, даже если на станции
ещё нет часов. Значение принадлежит **экземпляру**. Чтобы его прочесть,
нужны объект и путь к полю. Как получить значение из объекта и как
представить его в файле, решают разные части системы.

## Что объявляет компонент

В отдельной программе после `bootstrap_player()` достаточно опубликовать
класс вместе с описанием полей. В [модуле проекта](https://mirmik.github.io/termin/termin-modules/descriptors/)
публикацией управляет загрузчик.

```python
from termin.inspect import InspectRegistry, inspect
from termin.scene import PythonComponent, publish_python_component

class Dial(PythonComponent):
    hours = inspect(12, kind="int", label="Часы", min=0, max=23)
    offset = inspect(1, kind="int", is_inspectable=False)

class StationDial(Dial):
    tick = inspect(False, kind="bool", is_serializable=False)
    label = inspect("Hall", kind="string", read_only=True)

publish_python_component(StationDial, owner="clockwork")
reg = InspectRegistry.instance()
clock = StationDial()
```

`inspect` здесь импортирован из `termin.inspect`. Он возвращает
дескриптор `InspectAttr`. При создании класса тот вписывает описание
`InspectField` в собственный словарь `inspect_fields` этого класса.
Обычное значение он хранит в словаре экземпляра. Пока значение
не присвоено, дескриптор возвращает исходный `default`. Если взять
для него изменяемый список, несколько экземпляров могут увидеть
один и тот же список. Отдельные коллекции удобнее создавать
в конструкторе.

Можно [объявить словарь явно](https://mirmik.github.io/termin/termin-scene/components/).
Тогда `InspectField` отвечает за описание, а начальное значение
обеспечивает сам объект. У поля есть несколько имён и признаков.

| Элемент описания | Назначение |
| --- | --- |
| `path` | Адрес для чтения, записи и сериализации. В Python без специальных функций доступа путь с точками проходит по атрибутам объекта |
| `label` | Подпись в интерфейсе. Изменение подписи оставляет прежним ключ в сохранённых данных |
| `kind` | Имя способа представить значение, например `int`, `vec3`, `entity` или `list[entity]`. Определяет также, какой редактор значения подходит |
| `min`, `max`, `step`, `choices` | Диапазон, шаг и варианты выбора. Пары `choices` состоят из значения и подписи |
| `getter`, `setter` | Явные функции чтения и записи, если значение вычисляется или требует проверки |
| `is_inspectable`, `is_serializable` | Показывать поле и включать его в сериализацию. Оба по умолчанию истинны |
| `action` | Действие над объектом. Для кнопки без сохраняемого значения имеет смысл указать `is_serializable=False` |
| `read_only`, `metadata` | Свойства Python-описания для потребителя. Общая структура `tc_field_info` этих двух полей не содержит |

Теперь `reg.get(clock, "hours")` вернёт 12. У
`reg.serialize_all(clock)` есть ключи `hours`, `offset` и `label`,
а также сериализуемые поля предков. Ключа `tick` нет. При этом
изменение `clock.tick` видно в самом объекте. Модель инспектора
[собирает видимые поля](https://github.com/mirmik/termin/blob/master/editor/termin-app/termin/editor_core/inspector_fields_model.py)
по `is_inspectable`. Для экземпляра Python она может взять описания
из словарей классов по всей цепочке наследования.

Тип поля также позволяет [собрать ссылки на ресурсы](#scene-resources).
Видимость в инспекторе и сохранение в файл на этот обход не влияют.

При чтении через `get` и при выгрузке словаря через `serialize_all`
значение `double` превращается в Python `float`. Это относится и
к элементам `list[double]`. Например, отличие `1.0000000000000002`
от единицы сохраняется в обоих случаях. За представление поля в файле
отвечает ещё и [кодек значений](values.md).

### Где заканчивается обещание интерфейса

`reg.set(clock, "hours", 25)` действительно запишет 25, хотя верхняя
граница в описании равна 23. Аналогично `read_only=True` у `label`
не мешает вызвать `reg.set(clock, "label", "Tower")`. Если ограничение
существенно для самой работы часов, его проверяют при записи в объект.
Собственный `setter` инспекции действует при обращении через инспекцию.
Прямое присваивание атрибуту Python может идти другим путём.

`reg.get` и `reg.set` для отсутствующего пути дают `AttributeError`.
Когда у зарегистрированного поля нет нужной функции доступа, возникает
`TypeError`. Если функция записи отвергла значение, `reg.set` сообщает
`ValueError`. У вызова `reg.deserialize_all(clock, data)` другая задача.
Он перебирает известные сериализуемые поля и пропускает отсутствующие
ключи и `None`. Словарь `{"hours": 7, "tick": False, "extra": 1}`
переведёт часы на семь, сохранив текущее состояние стрелки.
Полного отчёта об отклонённых записях эта операция не возвращает.

## Сбор ресурсов сцены {#scene-resources}

Наполненную сцену можно обследовать до её активации. Например, проекту
нужны все прямые ссылки из сцены, кроме одного материала. Кроме того,
он знает о текстуре, которую выберет во время игры.

```python
from termin.engine import ResourceSet, collect_scene_resources

def select_resources(scene, optional_material, additional_texture):
    resources = collect_scene_resources(scene)
    resources.discard(optional_material)
    resources.add(additional_texture)
    return resources
```

Для собственного списка можно начать с пустого `ResourceSet()`.
Поддерживаются `len(resources)`, проверка `item in resources` и перебор.
Итератор Python получает снимок, поэтому при фильтрации можно менять набор.
Порядок не гарантируется. Набор удерживает записи после удаления сцены.
Ключ включает реестр, индекс и поколение. Две записи одного UUID после
повторной публикации различаются. Версия содержимого при этом не закрепляется.
Освободите набор до остановки реестров.

Движок обходит компоненты всех сущностей, включая выключенные компоненты,
читает поля `tc_mesh`, `tc_material`, `tc_texture` и списки этих типов,
например `list[tc_material]`. В C++ списку соответствует `std::vector`.
Унаследованные поля входят в обход. Если путь повторился, действует
объявление ближайшего к экземпляру класса. Пустые ссылки пропускаются.
Произвольные строки, словари и UUID сами по себе ничего не добавляют.
Поле `SnowFootprints.surface` в ChronoSquad уже удовлетворяет этому контракту.

Для вычисляемых ссылок можно переопределить обход в типе компонента.
Метод возвращает итерируемую коллекцию ресурсов. Чтобы полностью заменить
стандартный обход, достаточно вернуть собственный список. Чтобы дополнить
его, можно вызвать `collect_inspect_resources(self)`.

```python
from termin.engine import collect_inspect_resources
from termin.inspect import inspect
from termin.scene import PythonComponent

class StationDisplay(PythonComponent):
    screen = inspect(None, kind="tc_material")

    def collect_resources(self):
        resources = collect_inspect_resources(self)
        if self.warning_texture is not None:
            resources.add(self.warning_texture)
        return resources

    warning_texture = None
```

В C доступен `<termin/engine/scene_resources.h>`. Результат
`tc_scene_collect_resources(scene)` принадлежит вызывающему. При ошибке
возвращается `NULL`, частичный результат отбрасывается. Пары реестра и
дескриптора выдаёт `tc_resource_set_at`, для изменения служат
`tc_resource_set_add` и `tc_resource_set_remove`, для освобождения
наборов есть `tc_resource_set_free`. В C++ заголовок
`<termin/engine/scene_resources.hpp>` предоставляет
`termin::collect_scene_resources(scene.handle())` и владеющий `termin::ResourceSet`.
Его методы `add`, `remove` и `contains` принимают `TcMesh`, `TcMaterial` и `TcTexture`.

Для переопределения при публикации типа C++ вызовите
`descriptor.runtime_binding(TC_COMPONENT_RESOURCE_BINDING, &binding)`.
Структура `tc_component_resource_binding` должна жить до отзыва типа.
Её функция получает компонент и заимствованный набор. Она может вызвать
`tc_component_collect_inspect_resources(component, set)`, добавить свои
ссылки и вернуть `true`. Возврат `false` прерывает весь сбор.

Сбор использует `InspectFieldInfo::raw_getter` до кодека сериализации.
Обычные поля и функции доступа получают его автоматически. Для полей
со своим форматом сохранения можно передать в `add_serializable` два
дополнительных аргумента, как у `MeshRenderer.materials` —
`"list[tc_material]", &MeshRenderer::materials`. Если ресурсное поле
описано вручную без чтения исходного значения, сбор завершается с ошибкой.
Получатели значений и переопределения должны обходиться без загрузки,
обращений к устройству и изменения графа сцены. Если обычный getter имеет
побочные эффекты, перечислите безопасные ссылки в переопределении.

Сбор не запускает поставщиков и не раскрывает зависимости. Например,
текстуры внутри материала может обнаружить его поставщик при чтении.
Собранный набор можно [загрузить самостоятельно](../engine/world.md#resource-preload).
Включение этой работы в готовность сцены описано в
[решении о предзагрузке](../architecture-council/2026-12-14-scene-resource-preload.md).

## Что именно унаследовано

`reg.fields("StationDial")` содержит два собственных описания,
`tick` и `label`. `reg.all_fields("StationDial")` проходит цепочку
от основания к производному типу. У каждой записи есть `type_name`,
по которому видно, на каком уровне появилось поле. Список составляется
конкатенацией. Путь может встретиться дважды. Так происходит,
например, с `enabled` на уровнях `Component` и `PythonComponent`
в текущем SDK.

Поиск по конкретному пути в `InspectRegistry` идёт в обратную сторону.
Сначала проверяются собственные поля, затем предки. Если для таблицы
свойств нужна одна строка на путь, удобно идти по `all_fields`
в обычном порядке и заменять запись с тем же `path` следующей.
При разборе причин повторной сериализации полезно, напротив, оставить
все описания.

| Запрос к `InspectRegistry.instance()` | Ответ |
| --- | --- |
| `types()`, `has_type(name)` | Имена типов с описанием инспекции и проверка наличия |
| `get_type_parent(name)` | Имя непосредственного родителя, у `StationDial` это `Dial` |
| `get_type_backend(name)` | Реализация доступа, в примере `TypeBackend.Python` |
| `owner_of(name)` | Владелец регистрации. В примере для обоих классов это `clockwork` |
| `get_type_metadata(name)` | Свободные метаданные типа. Их смысл устанавливает подсистема, опубликовавшая тип |
| `fields(name)`, `all_fields(name)` | Описания `InspectFieldInfo`. Варианты перечисления имеют `value` и `label`. У действий есть `invoke_action(obj)` |

## Из атрибута в дерево значений

Для часа достаточно числа. Для ссылки на дверь требуется договориться,
какое значение хранится на диске и где при чтении искать соответствующую
сущность. Поле определяет, **что** читать, а обработчик `kind` —
**как** перевести прочитанное в [дерево значений](values.md) и обратно.
По этой причине два поля с одинаковой строкой могут по-разному вести
себя при [создании экземпляра префаба](../assets/prefabs.md).

У Python-полей обработчик чтения обращается к `getter` или к атрибуту,
при наличии обработчика `kind` применяет его сериализатор и переводит
результат в `tc_value`. Запись проходит обратный путь. В частности,
`reg.get` может вернуть сериализованное представление объекта.
Для чтения самого объекта Python есть его обычный атрибут.

```python
from termin.inspect import KindRegistry

KindRegistry.register_python(
    "dial-pair",
    serialize=lambda pair: [pair[0], pair[1]],
    deserialize=lambda data: tuple(data),
    owner="clockwork",
)
```

У `KindRegistry.serialize("dial-pair", (7, 5))` результат `[7, 5]`,
а `deserialize("dial-pair", [7, 5])` возвращает кортеж. Два обработчика
здесь нужны явно. Без переданной функции в соответствующем направлении
`register_python` подставляет функцию, возвращающую `None`.
`list_owned("clockwork")` перечисляет имена зарегистрированных
Python-обработчиков владельца. Снять один можно через
`unregister_python(name)`, все его обработчики — через
`unregister_owner("clockwork")`.

Не всякий объект Python имеет представление в `tc_value`. Для сложного
поля особенно важна проверка полного пути записи и чтения. Например,
различие между списком и кортежем в примере восстановил сам обработчик.
У [переопределений префаба](../assets/overrides.md) для сохранения
такого различия есть специальный формат.

[Реестр и строгая загрузка в C/C++](registry.md) ·
[Объявление поля](https://github.com/mirmik/termin/blob/master/core/termin-inspect/python/termin/inspect/inspect_field.py) ·
[Обработчики Python](https://github.com/mirmik/termin/blob/master/core/termin-inspect/python/termin/inspect/kind.py) ·
[Преобразование значений](https://github.com/mirmik/termin/blob/master/core/termin-inspect/src/tc_inspect_python.cpp) ·
[Интерфейс реестра](https://github.com/mirmik/termin/blob/master/core/termin-inspect/python/bindings/inspect_module.cpp)
