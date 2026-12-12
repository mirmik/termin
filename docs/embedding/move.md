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
[галерея из двенадцати примеров](../districts/graphics/getting-started.md). Чтобы оставить у себя
и модель, и кадр, можно указать новый каталог через
`task smoke:installed:graphics -- --work-root /tmp/port-graphics`.

Все эти проверки остаются на той же машине. Совместимость с версией
системных библиотек другого дистрибутива Linux или с другим графическим
драйвером из них не следует.
