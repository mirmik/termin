# Graphics в окружении Python

Программа для построения графиков может прийти к одной и той же
строке `from termin.plot.gui_native import Plot2D` двумя путями.
В [SDK](profiles.md) ей дают готовый интерпретатор вместе с его
библиотеками. В обычном виртуальном окружении **интерпретатор
уже выбран**. К нему нужно подобрать подходящую сборку Graphics.

## Один дистрибутив и два ABI

В проверенной поставке Linux x86-64 версии 0.5.8 имя для `pip` —
`termin-graphics`. Оно относится сразу ко всему комплекту, включая
`termin.gui_native`, `termin.glb`, `termin.window` и `termin.plot`.
Внутри одного файла 18 нативных расширений Python. Отдельно
устанавливаются NumPy и PyYAML.

| Интерпретатор | Теги в имени колеса | `SOABI` в проверенной установке |
| --- | --- | --- |
| CPython 3.14 | `cp314-cp314-linux_x86_64` | `cpython-314-x86_64-linux-gnu` |
| CPython 3.14 со свободными потоками | `cp314-cp314t-linux_x86_64` | `cpython-314t-x86_64-linux-gnu` |

Вариант с буквой `t` тоже начинается с `cp314`. Различие видно
во втором теге, на месте ABI. Переименование файла
не меняет того, для какой среды собраны библиотеки внутри.
Проверить выбранный интерпретатор можно до установки.

```bash
python -c 'import sysconfig; print(sysconfig.get_config_var("SOABI"))'
```

[Задача сборки](https://github.com/mirmik/termin/blob/master/taskfiles/distribution.yml) `task package:graphics:python`
выпускает оба колеса в `dist/graphics-python/`. Для одной разновидности
есть `task package:graphics:python -- --python-abi cp314t` либо
`--python-abi cp314`. Успешная сборка заменяет **весь** предыдущий набор
в каталоге назначения. В `termin-graphics-python-product.json` остаются
описание каждого варианта, его `native_build_id` и список файлов.

Вот установка из местной сборки в пустое окружение для CPython 3.14t.
Второй каталог нужен `pip` для зависимостей. При обычном ABI в имени
этого каталога также следует выбрать `cp314`.

```bash
python -m pip install --no-index \
  --find-links dist/graphics-python \
  --find-links build/products/graphics-python/cp314t/external-wheels \
  termin-graphics
python -m pip check
```

Метаданные публичного колеса содержат имена двух зависимостей без
указания версий. В этом опыте из каталога сборки пришли NumPy 2.5.1
и PyYAML 6.0.3. Общий каталог `wheels` в самом SDK устроен иначе.
В нём за импорт `termin.graphics` отвечает отдельное колесо
`termin-graphics-core`. Это имя видно и в
[требованиях примера](https://github.com/mirmik/termin/blob/master/examples/graphics-showcase/pyproject.toml),
рассчитанного на SDK. Публичный комплект `termin-graphics` уже
содержит те же модули. Для двух поставок нужны раздельные окружения.

## Где программа находит шрифт и шейдеры

Рядом с `termin` устанавливается модуль `termin_graphics_profile`.
В нём есть [опись общих библиотек](loading.md), которую Python
прочтёт уже при первом вызове `preload_sdk_libs`.
За ним закреплены шрифт Droid Sans, библиотека SDL2,
`termin_shaderc` и готовые [стадии шейдеров](../render/artifacts.md)
для Vulkan и двух вариантов OpenGL. Одного импорта `termin.graphics`
недостаточно для настройки приложения.

```python
from importlib.metadata import distribution
import sys
import sysconfig

import termin.graphics as gfx

if not gfx.configure_default_shader_runtime("harbor"):
    raise RuntimeError("Graphics не нашла шейдеры")
print(distribution("termin-graphics").version)
print(sysconfig.get_config_var("SOABI"))
print(sys._is_gil_enabled())
print(gfx.get_shader_artifact_root())
print(gfx.get_shader_dev_compile_enabled())
```

В окружении 3.14t программа вывела `0.5.8`, затем
`cpython-314t-x86_64-linux-gnu` и `False`. Глобальная блокировка
интерпретатора оставалась выключенной и после [отрисовки всех
двенадцати примеров](gallery.md). В обычном CPython в третьей строке
было `True`. Эта проверка говорит о режиме запущенного интерпретатора.
Правила владения виджетами и графическим устройством сохраняются
в обоих случаях.

Четвёртая строка указывает на
`site-packages/termin_graphics_profile/share/termin`. От этого места
[загрузчик](https://github.com/mirmik/termin/blob/master/graphics/termin-graphics/src/tgfx2/shader_artifact_resolver.cpp)
сам отсчитывает путь `shaders/opengl` или `shaders/vulkan`.
Для проверки наличия отдельного файла полезны функции
`font_path()`, `shader_artifact_root()` и `shader_compiler_path()`
модуля `termin_graphics_profile`. Все три возвращают `pathlib.Path`.

## Когда нужен компилятор

Последнее `False` в выводе означает, что достаточно готовых программ.
Например, график синуса можно вывести в текстуру, даже если в `PATH`
нет ни одного инструмента. Установка библиотеки всё же предполагает
доступ к [графическому устройству](../render/devices.md) и его драйверу.

Для компиляции своего Slang нужен внешний `slangc`. Поставляемый
`termin_shaderc` вызывает его. В окружении с колесом режим разработки
выбирают **до первого вызова**
[`configure_default_shader_runtime`](https://github.com/mirmik/termin/blob/master/graphics/termin-graphics/python/termin/graphics/shader_runtime.py).

```bash
TERMIN_SHADER_DEV_COMPILE=1 TERMIN_SLANGC=/opt/slang/bin/slangc \
  python -I harbor.py
```

Путь к `slangc` здесь примерный. При отсутствии инструмента в этом
режиме функция пишет предупреждение и возвращает `False`. При успехе
в Linux с заданным `XDG_CACHE_HOME` для метки `harbor` появляются
каталоги `termin/harbor-shaders/artifacts` и `termin/harbor-shaders/cache`
внутри него. Штатные программы по-прежнему можно загрузить из колеса.

После успешной настройки повторный вызов той же функции сразу вернёт
`True`. Если в этот момент поменять `TERMIN_SHADER_DEV_COMPILE`,
низкоуровневый запрос уже может показать новое значение, хотя каталог
для сборки не создан. Смена режима в новом процессе устраняет эту
неоднозначность. У [интерпретатора из SDK](python.md) без
`termin_graphics_profile` этот же помощник сразу ищет оба компилятора.

## Граница проверки

[Сборщик](https://github.com/mirmik/termin/blob/master/core/termin-build-tools/termin_build/graphics_python_product.py)
сам устанавливает каждый вариант в новое окружение и исключает из
поиска SDK и код проекта. Помимо `pip check` он проверяет пути поиска
динамических библиотек и запуск компилятора. Галерея рисует без окна,
затем оконный вариант выводит один кадр через OpenGL с видеодрайвером
SDL `offscreen`. Оконная поддержка входит в оба колеса, поэтому
параметр `--no-sdl` для этой задачи отклоняется.

Тег `linux_x86_64` описывает локальную сборку. Для подготовки и проверки
варианта `manylinux` предусмотрена отдельная задача
`task package:graphics:python:manylinux`. Успех местной сборки
не устанавливает нижнюю границу версии системной библиотеки C
на машине получателя.

В готовом SDK тоже есть каталог `wheels`. Там лежат отдельные
[колёса библиотек](../sdk-python-wheelhouse.md), которые используют
`lib` из той же установки SDK. В окружении с `termin-graphics`
они могут занять уже установленные пути модулей.
