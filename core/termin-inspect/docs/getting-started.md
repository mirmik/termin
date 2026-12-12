# Регистрация и загрузка одного поля

Следующая программа связывает целое поле C++ с именем `hours`.
Во входном словаре есть ещё и `minutes`. Программа проверяет место
остановки и значение, успевшее попасть в часы.

```cpp
#include <inspect/tc_inspect_init.h>
#include <tc_inspect_cpp.hpp>
#include <cstdio>

struct Dial {
    int hours = 12;
};

bool publish_dial() {
    tc::InspectFacetBuilder fields("Dial");
    if (!fields.add<Dial, int>("Dial", &Dial::hours, "hours", "Hours", "int"))
        return false;
    auto* description = tc_runtime_type_descriptor_create("Dial", "clockwork", nullptr);
    if (!description)
        return false;
    if (!fields.attach_to(description)) {
        tc_runtime_type_descriptor_destroy(description);
        return false;
    }
    return tc_runtime_type_registry_commit_descriptor(description);
}

int main() {
    tc_inspect_kind_core_init();
    if (!publish_dial()) {
        std::fputs("Could not register Dial\n", stderr);
        return 1;
    }
    Dial dial;
    tc_value data = tc_value_dict_new();
    tc_value_dict_set(&data, "hours", tc_value_int(7));
    tc_value_dict_set(&data, "minutes", tc_value_int(30));
    auto result = tc_inspect_deserialize_checked(&dial, "Dial", &data, nullptr);
    const bool expected = result.status == TC_INSPECT_APPLY_UNKNOWN_FIELD
        && result.applied_fields == 1 && dial.hours == 7;
    std::printf("hours=%d applied=%zu stopped_at=%s\n",
                dial.hours, result.applied_fields, result.field_path ? result.field_path : "-");
    tc_value_free(&data);
    tc_runtime_type_registry_unregister_type("Dial");
    tc_inspect_cleanup();
    return expected ? 0 : 1;
}
```

После [подключения SDK](integration.md) этот файл можно использовать
как `main.cpp`. Ожидается строка `hours=7 applied=1 stopped_at=minutes`
и код завершения 0. Отказ чтения дополнительного поля предусмотрен
самим примером.

В обычном приложении базовые обработчики инициализируются один раз
при запуске. За общую очистку отвечает тот же владелец. Модулю,
добавившему в работающее приложение только часы, достаточно снять
свои регистрации при выгрузке.

[Разница между двумя режимами чтения](inspect-dispatcher.md) ·
[Тесты на наследование, ошибки и выгрузку](https://github.com/mirmik/termin/blob/master/core/termin-inspect/tests/test_cpp_inspect.cpp)
