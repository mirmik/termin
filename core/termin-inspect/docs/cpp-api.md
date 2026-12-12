# Описание полей в C++

Для типа `Dial` функции, работающие с его часовой стрелкой, можно
связать с полем `hours` двумя способами. `InspectFacetBuilder::add`
принимает указатель на член `&Dial::hours`. Для вычисляемого значения
или проверки диапазона существуют `add_with_callbacks` и
`add_with_accessors`. Ручное описание `InspectFieldInfo` передаётся
в `add_field`. Отсутствие функции записи позволяет оставить только
чтение.

## Подготовка

В конструктор `tc::InspectFacetBuilder` передают имя типа. При
добавлении полей проверяются их описание и отсутствие повторов
`path` внутри одного набора. При отказе `error()` хранит первое
сообщение. В [программе с часами](getting-started.md) показаны
обе границы владения — до `attach_to` и после присоединения к
`tc_runtime_type_descriptor`. Проверять нужно и саму публикацию.

Макросы в `<tc_inspect_cpp.hpp>` создают функции, которым владелец
типа передаёт построитель полей. Например,
`INSPECT_FIELD(Dial, hours, "Hours", "int")` объявляет
`_register_inspect_hours(tc::InspectFacetBuilder&)`. Одного объявления
в классе недостаточно для появления типа в реестре.

| Макрос | Какую часть описания добавляет |
| --- | --- |
| `INSPECT_FIELD`, `INSPECT_FIELD_NAMED` | Доступ через указатель на член, во втором случае с явным путём |
| `INSPECT_FIELD_RANGE`, `INSPECT_FIELD_CHOICES` | Диапазон или варианты выбора |
| `INSPECT_FIELD_CALLBACK`, `INSPECT_FIELD_ACCESSORS` | Функции доступа |
| `INSPECT_BUTTON` | Действие |
| `SERIALIZABLE_FIELD` | Поле для записи и чтения |
| `INSPECT_TYPE_METADATA` | Метаданные типа |

## После публикации

`tc::InspectRegistry::instance()` предоставляет `fields`, `all_fields`,
`find_field`, `get_tc_value`, `set_tc_value`, `action_field`,
`serialize_all` и `deserialize_all`. Полученные `tc_value` принадлежат
вызывающему. Результат `set_tc_value` нужно проверять.
`deserialize_all` пропускает поля без функции записи и не даёт
сводного отчёта. Для восстановления с проверкой каждой записи
предусмотрен [C API](inspect-dispatcher.md).

[Полные перегрузки](https://github.com/mirmik/termin/blob/master/core/termin-inspect/include/tc_inspect_cpp.hpp) ·
[Ошибки преобразования и доступа](https://github.com/mirmik/termin/blob/master/core/termin-inspect/tests/test_cpp_inspect.cpp)
