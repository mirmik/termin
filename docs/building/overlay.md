# Откуда Python взял этот файл

У [графика синуса](../embedding/gallery.md) три адреса. Команда
`task run:python` находит сам пакет `termin.plot` в проекте
`tcplot`, построитель кривых в соседнем `tcplot-gui-native`, а код,
который рисует линии, загружает из установленного SDK. Поэтому можно
исправить формулу в редакторе и сразу увидеть другую кривую. Правка
в C++ до следующей сборки на ней не отразится.

## Один импорт в двух процессах

Обычно вопрос возникает, когда изменение в файле совсем ничего не меняет.
У Python можно спросить имя файла прямо в том процессе, где возникло
подозрение. Для сравнения ниже — два запуска из корня репозитория
с собранным полным SDK и подготовленным тестовым окружением.

```bash
sdk/bin/termin_python -I docs/building/overlay/origins.py
task run:python -- docs/building/overlay/origins.py
```

[Короткий сценарий](overlay/origins.py) печатает `__file__` каждого модуля
и отмечает, какие из них уже были в `sys.modules` к началу программы.
В первом процессе все четыре файла лежат в `site-packages` SDK.
Во втором на Linux с Python 3.14t получается такая картина.

| Имя | Откуда оно взялось во втором процессе |
| --- | --- |
| `termin_build.python_overlay` | В начале работы уже загружен из SDK |
| `termin.plot` | [Инициализация пакета](https://github.com/mirmik/termin/blob/master/graphics/tcplot/python/termin/plot/__init__.py) в исходном дереве |
| `termin.plot.gui_native.gallery` | [Построение графиков](https://github.com/mirmik/termin/blob/master/graphics/tcplot-gui-native/python/termin/plot/gui_native/gallery.py) во втором дереве исходников |
| `termin.plot._plot_native` | Библиотека `_plot_native.cpython-314t-x86_64-linux-gnu.so` в SDK |

Особенно любопытен `termin.plot.__path__`. Первым там по-прежнему стоит
`sdk/lib/python3.14t/site-packages/termin/plot`. Следом идёт
`graphics/tcplot/python/termin/plot`. Третьего каталога с исходником
`gallery.py` в списке вообще нет.

Объяснение в том, **когда Python обращается к списку каталогов**.
Сначала он проверяет уже загруженные модули. Для нового имени по очереди
спрашивает обработчики `sys.meta_path`. При запуске с параметром
`--termin-overlay` в начале очереди появляется
[обработчик Termin](https://github.com/mirmik/termin/blob/master/core/termin-build-tools/termin_build/python_overlay.py).
У него есть точные указания для имени `termin.plot.gui_native` и отдельно
для имени `termin.plot.gui_native.gallery`. Поиск по каталогам до них
не доходит.

Расширение `_plot_native` в указателе отсутствует. Здесь как раз нужен
первый каталог из `__path__`. А модуль `termin_build.python_overlay`
участвовал в установке обработчика. Менять источник для него в этом
процессе уже поздно.

## Два описания окружения

`task test:python:setup` подготавливает инструменты и заново составляет
указатель исходников. Обе операции используют сведения об установленном
[профиле](../embedding/profiles.md). Если задано несколько из
`--profile`, `SDK_PREFIX`, `TERMIN_SDK` и `BUILD_DIR`, их
[сведения о сборке](https://github.com/mirmik/termin/blob/master/core/termin-build-tools/termin_build/sdk_test_context.py)
должны согласоваться.

| Профиль | Установка | Каталог под `build/python-envs/` | Библиотечные пакеты Python | Имена в указателе |
| --- | --- | --- | ---: | ---: |
| `core` | `sdk-core` | `test-core` | 6 | 81 |
| `graphics` | `sdk-graphics` | `test-graphics` | 23 | 127 |
| `full` | `sdk` | `test` | 64 | 627 |

В последних двух столбцах приведён один замер на трёх сборках Linux.
В полном SDK к библиотекам прибавляются
[файлы приложения](https://github.com/mirmik/termin/blob/master/build-system/application-python-payloads.json),
в частности модули редактора. Само имя `termin` обработчик оставляет
установке.

В `test-environment.json` записаны платформа, архитектура, ABI Python,
контрольная сумма [требований](https://github.com/mirmik/termin/blob/master/build-system/python-test-requirements.txt)
и точные версии отдельных инструментов. Рядом, в `site-packages`, лежат
сами инструменты, в том числе Ruff и SciPy.
[Подготовка](https://github.com/mirmik/termin/blob/master/core/termin-build-tools/termin_build/python_test_environment.py)
может использовать их повторно. `task test:python` сверяет список
установленных дистрибутивов до запуска тестов.

В `overlay.json` записаны абсолютные пути, ABI, отпечаток SDK и таблица
`mappings`. Для библиотеки список файлов начинается с записей об установке
её Python-пакета. Если там записан `termin/plot/__init__.py`, поиск
внутри проекта по [списку пакетов](https://github.com/mirmik/termin/blob/master/build-system/packages.json) ищет
именно такой конец пути. Два подходящих исходника вызовут ошибку.
Отсутствие совпадения гораздо менее заметно — без записи в таблице
импорт может молча прочитать копию из SDK.

Так случилось с самим графиком. До переноса исходника он лежал в
`python/tcplot/__init__.py`. При установке имя менялось, обычный импорт
работал, а тесты пропускали правки в этом файле. Теперь
[проверка покрытия](https://github.com/mirmik/termin/blob/master/core/termin-build-tools/tests/test_python_overlay.py)
сопоставляет с таблицей все библиотечные файлы `.py` из списков установки.

## Что обновлять после правки

Отпечаток `sdk_fingerprint` — SHA-256 файла `termin-artifacts.json`.
Он меняется вместе с содержимым этого описания сборки. Текста рабочих
`.py` в нём нет.

| Изменение | Что требуется |
| --- | --- |
| Текст уже известного файла `.py` | Новый процесс для проверки. Работающий интерпретатор может сохранить старый модуль в `sys.modules` |
| Новый файл под уже поставляемым пакетом | Обновить таблицу. Генератор может вывести имя из единственного подходящего корневого каталога пакета. Для проверки поставки нужна также новая сборка |
| Перенос или удаление файла | Обновить состав пакета, собрать SDK и обновить таблицу. Отсутствие старого пути в ещё действующей таблице прерывает запуск, даже если этот модуль никому не понадобился |
| Изменение биндинга или кода C++ | Пересобрать SDK. При изменении отпечатка обновить таблицу. Расширение останется в SDK |
| Изменение состава тестовых инструментов | Повторить подготовку. `--force` запрашивает переустановку инструментов |
| Перемещение SDK | Подготовить окружение для нового абсолютного пути. Одного совпадения версий недостаточно |

Для полного SDK достаточно `task test:python:setup`. Указатель другой
сборки можно проверить напрямую.

```bash
task test:python:setup -- --profile graphics
sdk-graphics/bin/termin_python --termin-overlay build/python-envs/test-graphics/overlay.json -I docs/building/overlay/origins.py
```

У `task run:python` нет собственного ключа `--profile`. По умолчанию
[обёртка](https://github.com/mirmik/termin/blob/master/scripts/run/python.sh) берёт полный SDK и
`build/python-envs/test/overlay.json`. Пару можно заменить через
`TERMIN_SDK` и `TERMIN_PYTHON_OVERLAY`. Параметры самого
[интерпретатора](../embedding/python.md) идут после `--`.

Если вместо сценария вывелось `Python overlay is stale for the current SDK`,
проверка остановилась на отпечатке. При `overlay mapping path is missing`
в конце строки стоит конкретное имя, для которого исчез путь.
Обе проверки происходят до первой строки сценария.
