# Доступ к полям через C

API из `<inspect/tc_inspect.h>` разделяет описание типа и содержимое
объекта. Для запроса метаданных достаточно имени.

```c
size_t count = tc_inspect_field_count("Dial");
tc_field_info info = {0};
bool found = tc_inspect_find_field_info("Dial", "hours", &info);
```

`count` учитывает предков. `tc_inspect_get_field_info` принимает
индекс от нуля. При успехе доступны `path`, `label`, `kind`,
`min`, `max`, `step`, `is_serializable`, `is_inspectable`, `choices`
и `choice_count`. Указатели принадлежат реализации языка. У
`tc_enum_choice` значение — `int`, подпись — строка. У представления
C++ возможны также строковые ключи вариантов.

## Доступ к экземпляру

Для `obj`, указывающего на зарегистрированный экземпляр `Dial`,
и необязательного указателя `context` действуют такие правила.

```c
tc_value old = tc_inspect_get(obj, "Dial", "hours");
bool accepted = tc_inspect_set_checked(obj, "Dial", "hours", tc_value_int(7), context);
tc_value_free(&old);
```

`tc_inspect_get` передаёт владение результатом вызывающему коду.
`tc_inspect_set_checked` использует переданное значение на время
вызова. В случае строк и контейнеров за его освобождение по-прежнему
отвечает вызывающая сторона. `false` сообщает о неудачной записи.
Простой `tc_inspect_set` возвращает `void`.

## Данные объекта

```c
tc_value data = tc_inspect_serialize(obj, "Dial");
tc_inspect_apply_result result =
    tc_inspect_deserialize_checked(obj, "Dial", &data, context);
/* Прочитать result.field_path до освобождения данных. */
tc_value_free(&data);
```

При сериализации выбираются доступные сериализуемые поля и пропускается
`TC_VALUE_NIL`. Если обработчик `kind` не выдал сериализованное
значение, диспетчер оставляет исходное значение поля.

`tc_inspect_deserialize` идёт по известным полям. Незнакомые ключи
и пустые значения пропускаются. `tc_inspect_deserialize_checked`
идёт по входным данным, передаёт явный `NIL` функции записи и
останавливается на первой ошибке. Ранее принятые значения остаются
в объекте. Восстановление с возможностью отказаться от всего
результата стоит выполнять на отдельном экземпляре.

[Статусы и условия отказа](https://mirmik.github.io/termin/core/registry/) ·
[Исполняемый пример](getting-started.md) ·
[Заголовок C](https://github.com/mirmik/termin/blob/master/core/termin-inspect/include/inspect/tc_inspect.h)
