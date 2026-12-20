# termin-nanobind-sdk / termin-nanobind

Один и тот же `Vec3` может родиться в расширении из `termin-base`,
уйти на вход стороннему модулю и вернуться из него с прежним типом.
Для этого у обоих расширений должна быть общая реализация nanobind.
[Пример с отражением](../../../docs/embedding/extension.md) проверяет
тождество класса в Python.

## Основные области

| Имя | Где встречается | Что получает потребитель |
| --- | --- | --- |
| `termin-nanobind-sdk` | [Проект CMake](../CMakeLists.txt) | Скомпилированная библиотека под выбранный ABI, заголовки и конфигурация CMake |
| `nanobind` | [Установленный пакет CMake](../cmake/nanobindConfig.cmake.in) | Команда `nanobind_add_module` и общая цель для линковки |
| `termin-nanobind` | [Дистрибутив Python](../setup.py) | Пакет `termin_nanobind` с кодом поиска библиотек. Бинарная библиотека поставляется отдельно |

## Публичный API

Для расширения, которое само объявляет `NB_MODULE`, нужен режим
`NB_SHARED`. Выбор ABI, определение `NB_FREE_THREADED` и подключение
библиотеки сосредоточены в [профиле](../cmake/TerminNanobindProfile.cmake).
Для обычной библиотеки C++, использующей те же типы, есть
`termin_nanobind_link_runtime(target PUBLIC)`. Порядок поиска Python
и nanobind показан в [проекте потребителя](../../../docs/embedding/glint/CMakeLists.txt).
Он важен и тогда, когда оба пакета установлены под одним префиксом.

В Python открытием библиотек перед импортом расширения занимается
[termin_nanobind.runtime](../python/termin_nanobind/runtime.py).

```python
from termin_nanobind.runtime import find_sdk, preload_sdk_libs

sdk = find_sdk()
preload_sdk_libs("termin_base")
```

`find_sdk()` возвращает `pathlib.Path` или `None`. Ищется корень
с каталогом `lib`. Порядок кандидатов — `TERMIN_SDK`, `sdk` в текущем
каталоге, `sdk` при подъёме от файла `runtime.py`, наконец
`/opt/termin` или `%LOCALAPPDATA%/termin-sdk` на Windows. Первый
успех запоминается. Полноту установки функция не проверяет.

`preload_sdk_libs(*names)` принимает имена без префикса `lib` и
расширения. На Linux и macOS загружает библиотеки с `RTLD_GLOBAL`.
Логическое имя `nanobind` добавляется автоматически, выбор
`nanobind-ft` зависит от ABI интерпретатора. На Windows функция
регистрирует каталоги DLL. Освободить их при явном завершении
встроенного Python позволяет `close_windows_dll_directories()`.

Сначала проверяется `termin_graphics_profile/lib`, затем каталоги
`lib` внутри иерархии вызвавшего пакета, затем `sdk/lib`. Сценарий,
запущенный по пути, и модуль вне пакета пропускают второй шаг.
На Windows та же граница ограничивает регистрацию каталогов пакета.
[Журнал загрузки](../../../docs/embedding/loading.md) показывает,
как узнать, какой файл увидел процесс.

[Контракт сборки](../tests/test_profile.py) ·
[Проверки поиска](../tests/test_runtime.py) ·
[Состав SDK](../../../docs/embedding/profiles.md)
