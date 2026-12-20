# termin-modules

Загрузчик модулей проекта Termin. Читает `.module` и `.pymodule`,
выстраивает граф зависимостей, управляет загрузкой и заменой нативных
библиотек и пакетов Python. Интеграцию с открытыми сценами предоставляет
`termin-engine`, окружение проекта — `termin-project-modules`.

[Устройство загрузчика](docs/index.md) · [Интерфейсы и CLI](docs/python-api.md) · [Карта районов](../../docs/districts/index.md)

Пакет входит в полный SDK. Из корня монорепозитория выполняются
`task build` и `task test:python -- editor/termin-project-modules/tests`.
Для хоста установленный пакет CMake экспортирует цель
`termin_modules::termin_modules`, а для [перезагружаемых модулей](docs/native.md#reloadable)
предоставляет `termin_modules::reloadable`. Два связанных модуля и программу на C++
можно посмотреть в [examples/basic](examples/basic/).
