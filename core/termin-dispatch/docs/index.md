# termin-dispatch

Очередь принадлежит приложению. Из любого потока в неё можно
поставить работу. Исполнится она там, где владелец вызовет `drain`
или `run_pending`. Никакого дополнительного потока для обслуживания
очереди в `termin-dispatch` нет.

## C ABI

У [интерфейса C](../include/termin/dispatch/dispatcher.h) два отдельных
аргумента для содержимого задачи. `callback(user_data)` выполняет работу,
`dispose(user_data)` завершает владение данными. Для локального счётчика,
который переживёт весь разбор очереди, вторая функция не нужна.
Так устроен [потребитель на C](../tests/installed_consumer/main.c).

Если `tc_dispatcher_post` вернул `true`, данные перешли очереди.
При наличии `dispose` она вызовет его один раз после исполнения,
отмены, сброса или уничтожения. При отказе за данные отвечает
отправитель. В `out_ticket` при отказе попадёт недействительный билет,
если передан адрес для его записи.

У билета есть номер слота и поколение. У двух разных очередей
эти числа могут совпасть. Хранить нужно и `tc_dispatcher*`, и выданный
им `tc_dispatch_ticket`. Проверка `tc_dispatch_ticket_is_valid`
отличает заполненный билет от пустого. О наличии работы в очереди
по ней судить нельзя.

## C++ API

[Dispatcher](../include/termin/dispatch/dispatcher.hpp) можно передать
новому владельцу перемещением. Копирование запрещено. `post` принимает
пару функций C, `defer` хранит `std::function<void()>`. Оба возвращают
`termin::DeferredCall`. Пустой результат означает отказ.

```cpp
termin::Dispatcher queue;
int n = 0;
const auto call = queue.defer([&] { ++n; });
auto owner = std::move(queue);
const auto stats = owner.drain();
```

Если вызов принят, `n` и `stats.executed` станут равны единице.
У `call` сохранятся билет и слабая ссылка на состояние очереди.
После разбора `bool(call)` останется истинным, а `call.cancel()`
вернёт `false`. Уничтожение билета само по себе вызов не отменяет.

При исключении из функции, переданной в `defer`, обёртка сделает
запись в журнале. Такой вызов попадёт и в `executed`, и в `failed`.
Остальные функции выбранной порции всё равно исполнятся.

## Python API

```python
from termin.dispatch import Dispatcher

queue = Dispatcher()
values = []
call = queue.defer(lambda: values.append("A"))
stats = queue.run_pending()
assert (values, stats.executed) == (["A"], 1)
assert call.valid and not call.cancel()
```

`queue.pending_count` показывает размер очереди, `queue.open` —
возможность постановки. `close()` прекращает приём. После него
`defer` даёт `RuntimeError`. В [биндинге](../python/bindings/dispatch_module.cpp)
при разборе очереди Python освобождается на время нативной операции,
а каждый вызов кода Python входит в интерпретатор отдельно.

## Когда можно отменить вызов {#batch-и-concurrency-semantics}

В начале `drain` выбранные задачи разом покидают очередь ожидания.
`TC_DISPATCH_ALL` и `run_pending()` выбирают все, `run_pending(1)` —
первую из ожидающих. С этого момента отмена не затрагивает ни одну
из выбранных задач. Добавленные из обработчиков дождутся следующего
разбора. [Пример с тремя вызовами](../../../docs/core/events.md)
показывает, как на результат отмены влияет лимит.

Внешние разборы ждут друг друга. Вложенный вызов с ненулевым лимитом
сразу вернёт `busy`. Нулевой лимит только запрашивает остаток.
`discard_pending` снимает ожидающие задачи без исполнения.
В C владелец должен исключить обращения к самому указателю при
`tc_dispatcher_destroy`.

[Реализация](../src/dispatcher.cpp) ·
[Программа на C++](../tests/installed_consumer/main.cpp) ·
[Проверки Python](../tests/python/test_dispatch.py) ·
[Первоначальный контракт](../../../docs/architecture/2026-07-24-language-neutral-deferred-dispatcher.md) ·
[Потоки](../../../docs/architecture/2026-07-24-no-owner-thread-restrictions.md)
