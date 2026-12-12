# Публичные заголовки

Пути указаны относительно `include` установленного SDK.

| Заголовок | Что в нём искать |
| --- | --- |
| `inspect/tc_runtime_type_registry.h` | Описание типа, владелец, предок, части записи, привязки и учёт живых экземпляров |
| `inspect/tc_inspect.h` | Запросы к полям, `tc_field_info`, получение и запись `tc_value`, применение словаря и статусы отказа |
| `inspect/tc_kind.h` | Проверка `kind`, таблицы языков, преобразование значений |
| `inspect/tc_inspect_init.h` | Базовая инициализация |
| `tc_inspect_cpp.hpp` | Построитель и реестр полей, вспомогательные макросы |
| `inspect/tc_kind_cpp.hpp` | `tc::KindRegistryCpp` и обработчики типов C++ |
| `inspect/tc_inspect_python.hpp`, `inspect/tc_kind_python.hpp` | Подключение обработчиков Python |
| `tcbase/tc_value.h`, `tcbase/tc_trent.hpp` | Владение значениями в C и C++ |

## Граница C API

У `tc_inspect_get`, `tc_inspect_serialize` и функций
`tc_kind_serialize` результат типа `tc_value` нужно освободить
через `tc_value_free`. Внутренние строки `tc_field_info` заимствованы.
`tc_inspect_deserialize_checked` оставляет вызывающей стороне как
входные данные, так и ответственность за время жизни `field_path`.

Два объявления JSON в `tc_inspect.h`, `tc_value_from_json` и
`tc_value_to_json`, сейчас отсутствуют среди экспортов установленного
Linux SDK. Для C++ доступны `tc::json::parse` и `tc::json::dump` из
`<tcbase/tc_trent_json.hpp>`. У этого пути есть
[ограничения точности чисел](https://mirmik.github.io/termin/core/values/).

[Доступ к полям](inspect-dispatcher.md) ·
[Преобразования](kind-system.md) · [Привязка SDK](integration.md)
