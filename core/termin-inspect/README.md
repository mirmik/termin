# termin-inspect

Библиотека связывает опубликованные типы с описаниями полей и
обработчиками значений. Она входит в [профиль Core](../../docs/districts/core/sdk.md).
Пакет подключается к общей сборке из корня репозитория.

* [Поля и метаданные](../../docs/core/inspection.md) и
  [реестр типов](../../docs/core/registry.md) выходят в составе портала Termin.
* [Справочник пакета](docs/index.md) содержит подробности интеграции C,
  C++ и Python, [полный пример C++](docs/getting-started.md) и
  [контракт CMake](docs/integration.md).
* Из корня репозитория `task build` собирает SDK, `task test` выполняет
  общие проверки, `task docs:build` проверяет публикуемые сайты.
  Список проверок библиотеки есть в [tests](tests/).

Цель для потребителя — `termin_inspect::termin_inspect`. Заголовки
диспетчера C и обработчиков значений находятся в `include/inspect`,
построитель описаний C++ в `include/tc_inspect_cpp.hpp`, интерфейс
Python в `python/termin/inspect`.
