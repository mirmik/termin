# Physics в установленном SDK

В полной поставке Termin можно решить задачу о механизме из программы
C++ без запуска редактора. Можно и открыть тот же механизм в сцене,
остановить часы и прочитать его координаты из Python. Общая для этих
двух программ часть — [описание сочленений](../../models/articulation.md).
Для первой достаточно CMake-пакета `termin_robotics`. Во второй
понадобятся ещё объекты сцены, компоненты и загрузка проекта.

Отдельного профиля сборки Physics нет. Из корня репозитория
`task build` устанавливает библиотеки в `sdk/`. Сокращённые поставки
[Core](../core/sdk.md) и [Graphics](../graphics/sdk.md) заканчиваются
раньше. Сторонний проект передаёт путь к корню **установки** в
`CMAKE_PREFIX_PATH`.

## Два экземпляра одной реализации

В [программе на C++](worlds/main.cpp) всего одна регистрация фабрики.
Зато из реестра одновременно получены два разных мира.

```cpp
#include <termin/physics_world/backend.hpp>
#include <termin/physics_world_qopt/register.hpp>

#include <iostream>

int main() {
    namespace world = termin::physics_world;
    namespace qopt = termin::physics_world_qopt;
    if (!qopt::register_backend()) {
        std::cerr << "Cannot register " << qopt::backend_id << '\n';
        return 1;
    }
    const auto a = world::acquire_world_backend(qopt::backend_id);
    const auto b = world::acquire_world_backend(qopt::backend_id);
    if (!a || !b || a == b) {
        std::cerr << "Expected two independent worlds\n";
        return 2;
    }
    std::cout << qopt::backend_id << " scene contacts: " << std::boolalpha
              << a->uses_scene_contacts() << ' ' << b->uses_scene_contacts() << '\n';
}
```

В [описании сборки](worlds/CMakeLists.txt) названы две библиотеки.
Реестр и интерфейс `WorldBackend` приходят из первой.
Фабрику, зарегистрированную под именем `termin.qopt`, даёт вторая.

```cmake
cmake_minimum_required(VERSION 3.20)
project(two_worlds LANGUAGES CXX)

find_package(termin_physics_world CONFIG REQUIRED)
find_package(termin_physics_world_qopt CONFIG REQUIRED)

add_executable(two_worlds main.cpp)
target_compile_features(two_worlds PRIVATE cxx_std_20)
target_link_libraries(two_worlds PRIVATE
    termin_physics_world::termin_physics_world
    termin_physics_world_qopt::termin_physics_world_qopt)
```

```bash
cmake -S docs/districts/physics/worlds -B build/two-worlds \
    -DCMAKE_PREFIX_PATH="$PWD/sdk"
cmake --build build/two-worlds
./build/two-worlds/two_worlds
```

Строка `termin.qopt scene contacts: true true` означает, что оба
[экземпляра ждут контакты извне](../../physics/backend.md).
Их ещё предстоит настроить, наполнить телами и подготовить к шагу.
У загружаемой библиотеки [MuJoCo](../../models/mujoco.md) регистрация
приурочена к загрузке модуля, а у `uses_scene_contacts()` другой ответ.

## Что запрашивать у CMake

Для следующих пакетов обычная запись имени цели получается
удвоением имени пакета через `::`. Например,
`termin_physics_qopt::termin_physics_qopt`.

| `find_package(… CONFIG REQUIRED)` | Публичная часть |
| --- | --- |
| `termin_qopt` | Представления матриц и векторов, QP, HQP, кэш разложения |
| `termin_robotics` | Дерево и контроллеры. Подключает `termin_qopt` |
| `termin_physics_qopt` | Сборка и шаг динамической системы. Подключает обе предыдущие библиотеки |
| `termin_physics_world` | Модель, реестр, договор с реализацией мира |
| `termin_physics_world_qopt` | Регистрация встроенной реализации |
| `termin_collision` | Геометрия и поиск столкновений. В зависимостях есть `termin_scene` |
| `termin_physics` | Игровые тела и решатель. Подключает `termin_collision` |

У `termin_navmesh` несколько целей.

* `termin_navmesh::termin_navmesh` содержит ресурс и его дескриптор.
* `termin_navmesh::termin_navmesh_components` добавляет построение,
  запросы и компоненты. Среди открытых зависимостей этой цели
  есть `termin_navmesh::Recast` и `termin_navmesh::Detour`.

Сам [конфигурационный файл](https://github.com/mirmik/termin/blob/master/physics/termin-navmesh/cmake/termin_navmeshConfig.cmake.in)
ищет зависимости обеих частей, в том числе рендер и меши. Для такого
графа зависимостей [пример со сходнями](gangway/CMakeLists.txt)
сначала находит `termin`, затем выбранный в SDK Python с заголовками
и библиотекой встраивания. Сам пример работает без интерпретатора.

## Проверки из корня репозитория

У [общего запуска](../../building/tests.md) `task test -- --full --python`
есть нативные тесты и отдельные наборы pytest. Если нужны только
определённые каталоги Python, для текущей установки готовят
[окружение](../../building/overlay.md) и передают пути.

```bash
task test:python:setup
task test:python -- physics/termin-physics/tests physics/termin-navmesh/tests \
    physics/termin-robotics/python/tests physics/termin-physics-fem/tests \
    physics/termin-physics-qopt/tests/multibody_oracle_test.py
```

* `task benchmark:physics-small` [собирает измерительную программу](measurement.md)
  против уже установленного SDK. Меняя решатель в исходниках,
  перед следующим измерением нужно снова выполнить `task build`.
* На Linux x86-64 `task package:physics:mujoco` и
  `task test:physics:mujoco` требуют установленный полный SDK
  и `TERMIN_MUJOCO_ROOT`. [Где искать модуль и библиотеку](../../models/mujoco.md)
  определяется отдельной сборкой.
