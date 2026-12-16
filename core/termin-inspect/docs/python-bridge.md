# Связь с Python

Модуль `termin.inspect` экспортирует `InspectField`, `InspectAttr`,
`inspect`, `InspectRegistry` и `KindRegistry`. После загрузки биндинга
в реестре можно видеть и нативные типы, и опубликованные типы Python.
У каждого типа своя реализация доступа к объекту.

## Публикация полей

Код, регистрирующий тип, вызывает
`tc::build_python_inspect_facet(type_name, fields_dict)`. Из словаря
получается `InspectFacetBuilder`, который присоединяют к общему
описанию до публикации. Сделав в Python `class Dial(...): ...`,
можно подготовить поля класса. Для их появления в реестре нужен ещё
вызов соответствующего механизма публикации.

У полей Python по умолчанию `path` и `label` берутся из ключа в словаре,
`kind` равен `float`. При разрешении пути точки разделяют имена
атрибутов. Явные `getter` и `setter` имеют приоритет. Через
`InspectRegistry.instance()` доступны `get(obj, field)`,
`set(obj, field, value)`, `serialize_all(obj)` и
`deserialize_all(obj, data)`. Последняя операция ожидает словарь
и пропускает поля с `None`. Ошибки записи отдельных полей лучше
диагностировать через `set`.

## Обработчик значения

```python
from termin.inspect import KindRegistry

KindRegistry.register_python(
    "dial-pair",
    serialize=lambda pair: [pair[0], pair[1]],
    deserialize=lambda data: tuple(data),
    owner="clockwork",
)
try:
    assert KindRegistry.serialize("dial-pair", (7, 5)) == [7, 5]
    assert KindRegistry.deserialize("dial-pair", [7, 5]) == (7, 5)
finally:
    KindRegistry.unregister_python("dial-pair")
```

Для `list[T]` биндинг может создать обработчик при первом обращении,
если известен элемент `T`. При чтении списка каждый элемент получает
тот же контекст десериализации, что и поле целиком. Это позволяет
разрешать ссылки на объекты внутри списка. Каждая сторона перехода должна понимать
результат преобразования. В частности, тип Python у элемента может
быть сложнее, чем его представление в `tc_value`.

[Функции доступа](https://github.com/mirmik/termin/blob/master/core/termin-inspect/src/tc_inspect_python.cpp) ·
[Обработчики списков](https://github.com/mirmik/termin/blob/master/core/termin-inspect/python/bindings/inspect_module.cpp) ·
[Объявление полей и метаданные](https://mirmik.github.io/termin/core/inspection/)
