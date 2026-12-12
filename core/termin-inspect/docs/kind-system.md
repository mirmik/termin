# Преобразование значений

Имя `kind` выбирает соглашение о представлении одного значения.
На уровне C++ `int` означает, в частности, что преобразователь ожидает
соответствующий числовой тип внутри `std::any`. При передаче между
языками носителем данных служит `tc_value`.

## Через C

Объявления находятся в `<inspect/tc_kind.h>`.
`tc_kind_exists("int")` опрашивает все зарегистрированные реализации.
`tc_kind_has_lang("int", TC_KIND_LANG_CPP)` проверяет одну.
Например, после `tc_inspect_kind_core_init()` число можно передать
обработчику так.

```c
tc_value number = tc_value_int(7);
tc_value copy = tc_kind_serialize("int", TC_KIND_LANG_CPP, &number);
tc_value_free(&copy);
tc_value_free(&number);
```

`tc_kind_deserialize(name, lang, input, context)` тоже возвращает
`tc_value` по значению. Варианты `tc_kind_serialize_any` и
`tc_kind_deserialize_any` обходят зарегистрированные таблицы в порядке
`tc_kind_lang` и используют первую с нужной функцией и известным именем.
Получив от неё `NIL`, диспетчер завершает вызов.

Обработчик C++ на этой границе обычно копирует вход. Преобразование
из настоящего объекта C++ к этому моменту уже выполнено. На обратном
пути у `vec3` и `quat` дополнительно проверяется, что передан список
хотя бы из трёх и четырёх элементов соответственно.

`tc_kind_list_all(NULL, 0)` возвращает число уникальных имён во всех
зарегистрированных языках. Вызов `tc_kind_list_all(names, capacity)`
возвращает то же полное число и записывает до `capacity` имён в порядке
`strcmp`. Если буфер мал, в него попадает начало списка. При нулевой
вместимости или `NULL` функция только считает имена.

Строки принадлежат реестрам. Используйте их в потоке владельца и
скопируйте нужные имена до изменения или очистки любого реестра.
При ошибке перечисления функция пишет сообщение в журнал и возвращает 0.
Для получения имён внутри языка доступны
`tc::KindRegistryCpp::instance().kinds()` и
`termin.inspect.KindRegistry.kinds()` в соответствующих языках.

## Внутри языка

`tc::KindRegistryCpp::register_kind` получает имя и две функции.

```cpp
std::function<tc_value(const std::any&)> serialize;
std::function<std::any(const tc_value*, void*)> deserialize;
```

Есть встроенные обработчики `bool`, `int`, `uint32`, `float`,
`double`, `string`, `vec3`, `quat`, `list[string]`, `list[vec3]`
и других типов. Состав зависит от уже запущенных подсистем.
Слово `list` в имени само по себе ещё не регистрирует преобразование.
`tc_kind_parse` только разбирает имя вида `list[T]` на две части.

[Встроенные типы C++](https://github.com/mirmik/termin/blob/master/core/termin-inspect/include/inspect/tc_kind_cpp.hpp) ·
[Обработчики Python](python-bridge.md) ·
[Выбор таблицы](https://github.com/mirmik/termin/blob/master/core/termin-inspect/src/tc_kind.c)
