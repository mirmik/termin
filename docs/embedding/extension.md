# Один Vec3 для двух модулей

Функцию `glint` из примера с [отражением фонаря](glint.md) можно
вызвать из Python. Она принимает два вектора Termin и возвращает
третий. В [коде самого модуля](glint/module.cpp) класс вектора
вообще не описан.

```python
import harbor
from termin.geombase import Vec3

eye = Vec3(-3.46, 6.50, 5.13)
lamp = Vec3(1.05, 0.95, 1.45)
point = harbor.glint(eye, lamp, -0.60)
assert type(point) is Vec3
```

Последняя строка проверяет довольно сильное свойство. Python получил
экземпляр того самого класса, с которым работал до вызова. Такую
точку можно сразу передать в [преобразование позы](../core/geometry.md),
вычесть из другой точки или спроецировать на экран.

## Откуда берётся тип

В C для трёх координат используется `tc_vec3`. В C++ имя
[termin::Vec3](https://github.com/mirmik/termin/blob/master/core/termin-base/include/termin/geom/vec3.hpp)
обозначает этот же тип. Его три поля `x`, `y`, `z` имеют тип
`double`. Совпадение размеров, выравнивания и смещений проверяется
при компиляции.

В Python класс [регистрирует](https://github.com/mirmik/termin/blob/master/core/termin-base/python/bindings/geom/vec3.cpp)
расширение `termin.base._geom_native`. Публичный модуль
`termin.geombase` открывает к нему доступ.
В начале `NB_MODULE(harbor, m)` стоит вызов
`nb::module_::import_("termin.geombase")`. Он гарантирует, что
классы уже известны nanobind, даже если пользователь первым делом
написал `import harbor`.

У `glint` два параметра `const Vec3&`. На время вызова функция
получает доступ к данным существующих векторов. Точка результата
возвращается по значению и живёт независимо от исходных векторов.
Регистрация ещё одного `nb::class_<Vec3>` для этого не нужна.

Совпадения числа координат недостаточно. В проверенном расширении
передача списка, кортежа или `Vec3f` вызвала `TypeError` ещё при
разборе аргументов. Точка типа `Vec3` на уровне воды дошла до
функции на C. Та вернула `false`, а расширение превратило отказ
в `ValueError`.

## Что должно совпасть при сборке

Все модули этой поставки используют одну разделяемую библиотеку
nanobind. Для сборки Python 3.14t под Linux это `libnanobind-ft.so`.
Её импортированную цель и определения препроцессора выбирает
[профиль SDK](https://github.com/mirmik/termin/blob/master/core/termin-nanobind-sdk/cmake/TerminNanobindProfile.cmake).

Ниже — часть проекта, где уже есть статическая библиотека
`reflection` с функцией на C. У неё включён
`POSITION_INDEPENDENT_CODE`, а зависимость от `tcbase::termin_base`
доступна и её потребителям.

```cmake
find_package(Python 3.14 EXACT REQUIRED COMPONENTS Interpreter Development.Module)
find_package(nanobind CONFIG REQUIRED)
nanobind_add_module(harbor NB_SHARED module.cpp)
target_link_libraries(harbor PRIVATE reflection)
```

У `find_package(Python ...)` в этом фрагменте интерпретатор берётся
из SDK. Его можно выбрать через `Python_EXECUTABLE` или заранее
подключить [пакет termin](cmake.md). Для программы, которая
[запускает Python внутри своего процесса](python-host.md),
нужен также компонент `Development.Embed`.

Порядок запросов здесь существенен. Если к моменту поиска nanobind
нет `Python::Interpreter` или `Python::Module`, его
[конфигурация](https://github.com/mirmik/termin/blob/master/core/termin-nanobind-sdk/cmake/nanobindConfig.cmake.in)
только импортирует цель общей библиотеки. Этого хватает потребителю
некоторых нативных библиотек Termin. При попытке добавить расширение
позднее можно получить `Unknown CMake command "nanobind_add_module"`.

| Запрос | Что проверяет SDK |
| --- | --- |
| `find_package(nanobind ...)` после Python | Совпадение версии, строки `SOABI` и признака `Py_GIL_DISABLED` у выбранного интерпретатора и установленного SDK |
| `NB_SHARED` | Подключение общей библиотеки. При соответствующем ABI модуль получает также `NB_FREE_THREADED` |
| `NB_STATIC`, отсутствие `NB_SHARED`, `STABLE_ABI` или собственный `NB_DOMAIN` | Конфигурация прерывается. Все расширения должны работать в общем окружении nanobind |
| `FREE_THREADED` | Нельзя запросить этот режим у поставки с обычным ABI. Указывать флаг вручную в примере не требуется |

Совпадение ABI говорит о возможности загрузить модуль. Правила
доступа к каждой сущности, графическому устройству или очереди
с другого потока задаёт соответствующая подсистема.

## Что происходит до импорта {#после-импорта}

Пакет [termin_nanobind](https://github.com/mirmik/termin/blob/master/core/termin-nanobind-sdk/python/termin_nanobind/runtime.py)
помогает Python-модулям находить [общие библиотеки](loading.md).
`preload_sdk_libs` учитывает библиотеку nanobind нужного ABI вместе
с запрошенными библиотеками. В Linux он может загрузить их заранее
через `ctypes.CDLL` с `RTLD_GLOBAL`. В Windows регистрируются каталоги
DLL, и регистрация сохраняется, пока живут соответствующие объекты.

Сам `harbor` в [перенесённом приложении](move.md) находит
`libnanobind-ft.so` ещё при загрузке расширения, до исполнения
первой строки `NB_MODULE`. Если в этом месте загрузчик сообщил об
отсутствии библиотеки, импорт внутри `NB_MODULE` уже не сможет
помочь. Проверять нужно расположение библиотеки относительно модуля
и записанные в него пути поиска.
