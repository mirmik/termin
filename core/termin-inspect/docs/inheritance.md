# Наследование полей

Описание типа хранит только его собственные поля. Их можно запросить
через `fields(type_name)`. Связь с предком реестр читает из того же
описания типа, которое содержит владельца и поколение. Имя родителя
задают в `tc_runtime_type_descriptor_create` при подготовке типа.
К моменту публикации производного типа родитель уже должен существовать.

## Два направления обхода

Пусть у типа `Dial` одно поле `hours`, а у его потомка `MinuteDial`
одно поле `minutes`. Для этой пары без других предков результаты
`tc::InspectRegistry` будут следующими.

| Запрос | Результат |
| --- | --- |
| `fields("MinuteDial")` | Только `minutes` |
| `all_fields("MinuteDial")` | `hours`, затем `minutes` |
| `all_fields_count("MinuteDial")` | 2 |
| `get_field_by_index("MinuteDial", 0)` | Описание `hours` |
| `find_field("MinuteDial", "hours")` | Описание из `Dial` |
| `get_type_parent("MinuteDial")` | `Dial` |

В C тому же обходу соответствуют `tc_inspect_field_count`,
`tc_inspect_get_field_info`, `tc_inspect_find_field_info` и
`tc_inspect_get_base_type`. Перечисление начинается со старшего предка.
Поиск по пути начинается с самого интересующего типа. Эти правила
дают разные результаты при повторе пути на разных уровнях.

Построитель полей отвергает два одинаковых пути **внутри своего
описания**. При перечислении всей цепочки совпадающие пути сохраняются.
У словаря сериализованных данных на один ключ всё равно приходится
одно значение. При чтении через `deserialize_all` могут быть вызваны
несколько функций записи. Для поля с побочными эффектами это важно.

## Классы Python

У [компонентов Python](https://mirmik.github.io/termin/termin-scene/components/) собственное объявление
берётся из словаря класса. Поиск родителя выполняется при публикации.
Прикладной класс может воспользоваться дескриптором `inspect` или
объявить словарь с объектами `InspectField`. Подробный
[пример с двумя поколениями классов](https://mirmik.github.io/termin/core/inspection/) показывает
также, какие поля добавляет базовый компонент.

[Реализация обходов](https://github.com/mirmik/termin/blob/master/core/termin-inspect/include/tc_inspect_cpp.hpp) ·
[Тесты наследования](https://github.com/mirmik/termin/blob/master/core/termin-inspect/tests/test_cpp_inspect.cpp)
