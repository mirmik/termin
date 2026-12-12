# termin-collision

Геометрия столкновений в Termin. Библиотека описывает формы,
ищет кандидатов в пространственном дереве и строит площадки контакта.
Примитивы и отдельный `CollisionWorld` работают без сцены.
В сцене миром владеет расширение `collision_world`.

* [Какие запросы доступны](docs/index.md) и [кто чем владеет](docs/architecture.md).
* [Размеры и привязка](docs/colliders.md), [поиск в мире](docs/collision-world.md)
  и [луч изнутри формы](docs/rays.md).
* [Знаковый зазор](docs/algorithms.md) и [геометрия контакта](docs/contacts.md).
* [C++ и CMake](docs/cpp-api.md), [снимок C](docs/c-api.md)
  и [привязки Python](docs/python-api.md).

В полном SDK пакет экспортирует цель `termin_collision::termin_collision`.
Публичные заголовки находятся в [`include/`](include/), привязки
в [`cpp/bindings/`](cpp/bindings/). Сборка из корня репозитория
выполняется командой `task build`, проверка — `task test`.
Раздел входит в общую сборку `task docs:build`.
