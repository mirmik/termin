# Программа меняет адрес

Когда собирали `port`, библиотеки лежали в `first/sdk/lib`.
После переезда каталога `first` уже нет. Тем не менее загрузчик находит `libtermin_base.so`,
а запущенный рядом интерпретатор узнаёт геометрические типы.
Для этого у трёх участников переезда должны быть свои ориентиры.

| Кто ищет | Что ищет | Откуда начинает |
| --- | --- | --- |
| Загрузчик Linux | Библиотеки для `port`, `port_host` и `harbor` | В данном примере у каждого установленного файла есть `RUNPATH` со ссылкой на собственный каталог |
| `termin_python` | Домашний каталог Python, стандартную библиотеку и дистрибутивы | От расположения своего исполняемого файла |
| Программа `port_host` | Домашний каталог Python и новый модуль `harbor` | От двух путей, переданных приложению при запуске |

## Две папки

Рядом живут программа и неизменённая поставка Core. Такой состав
удобен при разработке собственной утилиты. Для выпуска игры есть
[отдельная сборка](https://mirmik.github.io/termin/termin-app/desktop-package/).

```text
New Port/
    bin/
        port
        port_host
        harbor.cpython-314t-x86_64-linux-gnu.so
    sdk/
        bin/termin_python
        include/
        lib/
        …
```

В каталоге сборки CMake записал в `port` абсолютный путь к
`first/sdk/lib`. При установке он сменился на
`$ORIGIN/../sdk/lib` по [правилу проекта](glint/CMakeLists.txt).
Для `port` значение `$ORIGIN` указывает на `New Port/bin`.
У загруженного модуля своё значение `$ORIGIN`. В этой раскладке
оно совпадает с первым.

У программы на C в списке `NEEDED` есть `libtermin_base.so`.
У `port_host` там же видны `libtermin_python_host.so` и
`libpython3.14t.so.1.0`, у `harbor` — `libnanobind-ft.so`.
Сам `harbor` интерпретатор ищет как модуль Python. Наличие его каталога
в путях загрузчика не добавляет каталог в `sys.path`.

## Опыт на Linux

Используется готовый `sdk-core/` в корне репозитория и одна
[задача о точке отражения](glint.md). Первая команда создаёт
уникальный рабочий каталог. Вторая оставляет там копию SDK.
Все последующие программы собираются с этой копией. Перемещается
только каталог, созданный в ходе опыта.

```bash
d=$(mktemp -d)
SDK_PREFIX=sdk-core task smoke:relocated -- --destination-root "$d/first/sdk"
cmake -S docs/embedding/glint -B "$d/build" \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="$d/first/sdk" \
    -DPython_EXECUTABLE="$d/first/sdk/bin/termin_python"
cmake --build "$d/build" --parallel 3
ctest --test-dir "$d/build" --output-on-failure
cmake --install "$d/build" --prefix "$d/first"
mv "$d/first" "$d/New Port"
p="$d/New Port"
"$p/bin/port"
"$p/sdk/bin/termin_python" --termin-site "$p/bin" -I docs/embedding/glint/check.py
TERMIN_SDK="$p/sdk" "$p/bin/port_host" "$p/sdk" "$p/bin"
```

Обе программы, `port` и `port_host`, выдают одинаковые координаты.

```text
Core 0.1.11  (-0.138367609, 2.412403599, -0.600000000)
3.14|cpython-314t-x86_64-linux-gnu|free_threaded=true
Port  (-0.138367609, 2.412403599, -0.600000000)
```

Версия и ABI относятся к проверенной сборке. Увидеть путь,
записанный в исполняемый файл, можно командой
`readelf -d "$p/bin/port"`. В этом опыте проверка `ldd "$p/bin/port"`
после переноса нашла `libtermin_base.so` внутри `New Port/sdk/lib`.
Текущий каталог при запуске был за пределами `New Port`.

## Что именно проверяет проект

`task smoke` запускает две независимые проверки одной установки.
По умолчанию это `sdk/`. Например, `SDK_PREFIX=sdk-core task smoke`
выбирает Core для обеих проверок. Обе работают с копиями.

* [Проверка переноса](https://github.com/mirmik/termin/blob/master/core/termin-build-tools/termin_build/relocated_sdk_smoke.py)
  (`task smoke:relocated`) раскрывает символические ссылки при копировании.
  Она [сверяет](https://github.com/mirmik/termin/blob/master/core/termin-build-tools/termin_build/sdk_verification.py)
  библиотеки, манифесты и колёса, проверяет интерпретатор и загрузку
  расширений. У Full в проверках участвуют и поставляемые с SDK
  приложения. Копия временная. С `--destination-root` она остаётся
  на диске, в том числе при отказе проверки. Уже существующий каталог
  назначения не принимается.
* [Проверка потребителя](https://github.com/mirmik/termin/blob/master/scripts/smoke-installed-core-consumers)
  (`task smoke:installed`) сохраняет символические ссылки и собирает
  из исходников программу на C++, встраиваемый интерпретатор и
  расширение. При первой конфигурации она прячет пакет
  `termin_dispatch`. Сообщение CMake о его отсутствии здесь ожидаемо.
  Если сборщик сумеет найти его в другом месте, проверка будет провалена.
  Вернув пакет, проверка повторяет конфигурацию и запускает программы.

У [Graphics](https://github.com/mirmik/termin/blob/master/scripts/smoke-installed-graphics-consumers) есть
дополнительная проверка на Linux — `task smoke:installed:graphics`.
Ей нужен профиль `graphics` (по умолчанию `sdk-graphics/`) и компилятор
`slangc` в `PATH` либо путь в `TERMIN_SLANGC`. Здесь на время исчезает
`termin_glb`. После его возвращения программа на C++ читает GLB,
созданный из Python. В конце запускается
[галерея из тринадцати примеров](gallery.md). Чтобы оставить у себя
и модель, и кадр, можно указать новый каталог через
`task smoke:installed:graphics -- --work-root /tmp/port-graphics`.

Все эти проверки остаются на той же машине. Совместимость с версией
системных библиотек другого дистрибутива Linux или с другим графическим
драйвером из них не следует.

## Где загрузчик нашёл библиотеку {#origins}

Допустим, `termin.inspect.__file__` указывает в новый каталог. Там же
лежат `_inspect_native` и `libtermin_inspect_python.so`. Из этого ещё
не следует, что загрузчик воспользовался именно этой парой файлов.

На Linux [проверка SDK](https://github.com/mirmik/termin/blob/master/core/termin-build-tools/termin_build/sdk_verification.py)
очищает `LD_LIBRARY_PATH` в окружении дочернего процесса. После импорта
`ctypes.util.dllist()` даёт имена действительно открытых библиотек.
Если у библиотеки из другого каталога то же имя, что у одной из
поставляемых с SDK, проверка останавливается с сообщением
`Native libraries loaded from outside SDK` и путями к таким файлам.
Сравнение учитывает символические ссылки.

Для отдельного опыта есть [короткий сценарий](../building/chain/origins.py).
Каждое расширение из [манифеста](../building/artifacts.md) он открывает
в **новом** процессе. Уже загруженный по просьбе соседнего модуля
файл не сможет скрыть ошибку. Путь к библиотеке другого SDK будет
виден даже при успешном `import`.

```bash
d=$(mktemp -d)
task smoke:relocated -- --destination-root "$d/Port SDK"
"$d/Port SDK/bin/termin_python" -I docs/building/chain/origins.py
```

Так удалось поймать ошибку с [глубиной пакета](../building/bytes.md).
В левой колонке результатов исходная установка ещё доступна. Считаются
только те импорты, которые обошлись без неё.

| Профиль Linux | До исправления | После исправления |
| --- | ---: | ---: |
| Core | 3 из 4 | 4 из 4 |
| Graphics | 11 из 18 | 18 из 18 |
| Full | 15 из 50 | 50 из 50 |

Для контроля мы собрали ещё один Full [без Vulkan](../building/chain.md),
переместили весь каталог и повторили опыт с недоступным старым адресом.
Теперь на месте тех же 35 чужих загрузок до исправления были 35 отказов
импорта. После пересборки все 50 расширений открылись из нового каталога.
Имя с пробелом во всех этих опытах допустимо.

Когда пакет переезжает без своего `lib`, условия опыта меняются.
Для [отдельного виртуального окружения](../sdk-python-wheelhouse.md#origins)
у того же сценария есть режим `--sdk DIR`.
