# Две сборки, один редактор

В `build/Release` остались все объектные файлы от вчерашней сборки.
В `build/Debug` лежат сегодняшние. Оба дерева целы. А по привычному
пути `sdk/bin/termin_editor` теперь открывается отладочная версия.
Обе команды установили редактор под одним именем.

У сборщика есть два независимых адреса. `BUILD_DIR` определяет,
где CMake будет хранить результаты компиляции. `SDK_PREFIX` указывает,
куда устанавливать готовые файлы.

<link rel="stylesheet" href="plan.css">
<div class="sdk-plan" id="sdk-plan" hidden>
<div class="sp-choice">
<b>1</b>
<label>Состав<select aria-label="Первая сборка, состав"><option value="sdk">SDK</option><option value="cpp">C и C++</option><option value="bindings">С биндингами</option></select></label>
<label>Профиль<select aria-label="Первая сборка, профиль"><option value="full">Full</option><option value="graphics">Graphics</option><option value="core">Core</option></select></label>
<label>Тип<select aria-label="Первая сборка, тип"><option>Release</option><option>Debug</option></select></label>
</div>
<div class="sp-choice">
<b>2</b>
<label><select aria-label="Вторая сборка, состав"><option value="sdk">SDK</option><option value="cpp">C и C++</option><option value="bindings">С биндингами</option></select></label>
<label><select aria-label="Вторая сборка, профиль"><option value="full">Full</option><option value="graphics">Graphics</option><option value="core">Core</option></select></label>
<label><select aria-label="Вторая сборка, тип"><option>Release</option><option selected>Debug</option></select></label>
</div>
<div class="sp-check"><span>Для второй</span><label><input type="checkbox" name="cmake"> Свой BUILD_DIR</label><label><input type="checkbox" name="sdk"> Свой SDK_PREFIX</label></div>
<div class="sp-result" aria-live="polite" aria-atomic="true">
<div data-location="cmake"><b>Дерево CMake</b><em></em><span><code></code><code></code></span></div>
<div data-location="sdk"><b>Установка</b><em></em><span><code></code><code></code></span></div>
<output></output>
</div>
<details><summary>Обе команды для проверки в Bash</summary>
<code></code>
<code></code>
</details>
</div>
<script defer src="plan.js"></script>

Вверху можно выбрать две последовательные сборки. Профиль меняет
оба адреса. Переключение Release и Debug по умолчанию меняет только
первый. Включите отдельный `SDK_PREFIX` у второй сборки и посмотрите,
как изменится её команда. Показаны пути относительно корня репозитория.

Команды в раскрывающемся блоке дают **предпросмотр** для Bash.
Предполагается, что заранее ни одна из двух переменных не задана.
[Проверочный сценарий](plan/check.py) собирает ответы реальных команд
для всех 72 вариантов второй строки. Сама страница вычисляет пути
локально. Программы на компьютере читателя она не вызывает.

## Где проходит граница

Вот две конфигурации для Linux. У первой включён Vulkan,
у второй он выключен. Сам ключ `--no-vulkan` на выбор адресов
не влияет. Поэтому у второй команды они указаны явно.

```bash
task build -- --dry-run
BUILD_DIR="$PWD/build/other/cmake" SDK_PREFIX="$PWD/build/other/sdk" \
  task build -- --no-vulkan --dry-run
```

Без `--dry-run` результатом первой команды будет `sdk/`,
второй — `build/other/sdk/`. Теперь можно сравнить, какие
[библиотеки загрузит физический компонент](chain.md) в двух установках.
А команда `task run` по-прежнему вызовет лаунчер из стандартного
каталога. Для другой установки у программы есть собственный
[путь запуска](installation.md).

Все каталоги установки и сборки стоит отводить только под их результаты.
Например, раздельные установки из примера переживут повторную сборку
друг друга, но `task clean` удалит вторую установку вместе с каталогом
`build/`. Прежде чем убирать результаты, можно
[посмотреть список](installation.md) через `task clean -- --dry-run`.

Разные адреса не делают две сборки безопасными для одновременного
запуска из одного дерева исходников. При упаковке Python используются
общие [каталоги колёс](tools.md) и рабочие подкаталоги пакетов.
В Linux вспомогательная сборка C# также имеет своё дерево
`termin-csharp/build/Release` либо `termin-csharp/build/Debug`.

## Что обновляет отдельная стадия

У одних и тех же исходников есть три способа добраться до установки.

| Выбор в таблице | Пример для Core | Результат |
| --- | --- | --- |
| SDK | `task build:core` | Весь [цикл сборки и проверки](../build-system.md), включая встроенный Python |
| C и C++ | `task build:cpp -- --profile=core` | Нативная установка CMake без сборки расширений Python, редактора и лаунчера |
| С биндингами | `task build:bindings -- --profile=core` | Нативные библиотеки, расширения Python и их описи. Остальные стадии полной сборки не выполняются |

В текущих [сценариях](https://github.com/mirmik/termin/blob/master/scripts/build/stage-paths.py) у всех трёх
вариантов Core по умолчанию одинаковые пути. В старых версиях
самостоятельные `build:cpp` и `build:bindings` могли выбрать
`build/Release` и `sdk` даже с `--profile=core`. Перед запуском
полезно проверить наличие `--dry-run` в справке нужной задачи
и прочесть три строки её плана.

Для проверки инструментов при [нативной установке Linux](https://github.com/mirmik/termin/blob/master/scripts/build/cpp.sh)
достаточно системного Python.
Для [стадии с биндингами](https://github.com/mirmik/termin/blob/master/scripts/build/bindings.sh)
самостоятельно выбираются и Python с nanobind, и компилятор шейдеров.
Их обычный источник — [предыдущая подготовка инструментов](tools.md).
Сама стадия не повторяет эту подготовку. Уже собранный
`sdk/bin/termin_python` и Python из `build-env` служат разным целям.

В Linux при переносе из каталога установки CMake в `site-packages`
сборщик копирует каждый файл во временный файл рядом с целевым,
затем атомарно заменяет его через `os.replace`. Если редактор уже
загрузил расширение `.so`, его прежняя копия остаётся доступной
процессу. Перезапустите редактор, чтобы он загрузил новую версию.
Весь SDK обновляется в несколько этапов. При смене ABI закройте
приложения перед сборкой или выберите отдельный `SDK_PREFIX`.

Стадия C и C++ записывает в кэш CMake `TERMIN_BUILD_PYTHON=OFF`.
Переключившись затем на тесты, можно получить только нативную часть
проверки. Для явно запрошенной проверки с Python есть
[`task test -- --python`](tests.md). Чтобы восстановить
согласованную поставку, нужен полный цикл выбранного профиля.

## Графические устройства и шейдеры

Параметры `--vulkan`, `--opengl`, `--sdl` и их отрицательные формы
`--no-vulkan`, `--no-opengl`, `--no-sdl` задают состав нативной сборки.
В Linux без этих параметров включены все три. В PowerShell Vulkan
по умолчанию зависит от наличия заголовка и библиотеки в `VULKAN_SDK`,
остальные два включены. В Windows остаётся доступен D3D11.

Наличие графического API в библиотеке и наличие готового шейдера
для него — два разных свойства установки. Разница видна даже на
сборке Linux с Vulkan и OpenGL, если поменять только команду.

| Сценарий | Целевые форматы встроенных шейдеров |
| --- | --- |
| Linux, `build` или `build:bindings` | `vulkan` при включённом Vulkan, `opengl` и `opengl330` при включённом OpenGL |
| Linux, `build:cpp` | По умолчанию `opengl330` при включённом OpenGL. Без него остаются исходники |
| Linux, [`test:cpp`](https://github.com/mirmik/termin/blob/master/scripts/test/cpp.sh#L248) | `vulkan` при включённом Vulkan, `opengl330` при включённом OpenGL. Сохраняет и `opengl`, если эта цель уже выбрана в дереве сборки |
| Windows, [сборка SDK](https://github.com/mirmik/termin/blob/master/scripts/build/bindings.ps1) | `d3d11`, а с OpenGL ещё `opengl330` |
| Windows, [`test:cpp`](https://github.com/mirmik/termin/blob/master/scripts/test/cpp.ps1) | `d3d11`, `vulkan` при включённом Vulkan, `opengl330` при включённом OpenGL |

Для нативной стадии Linux можно выбрать цели отдельно, например
`task build:cpp -- --shader-artifacts=vulkan`. Для нескольких целей
передаётся одна строка в кавычках с разделителем `;`.
Состав каталога `share` и этапы подготовки шейдеров описаны
[в статье об артефактах](../render/artifacts.md#куда-делись-109-стадий). Таблица относится
к целям, у которых есть такие шейдеры. Профиль Core от выбора
графических параметров не приобретает рендерер.

## Управление компиляцией

Параметры передаются после `--`. Справку по нативным ключам первой
стадии даёт `task build:bindings -- --help`. Предпросмотр полного
цикла показывает, какие аргументы отправятся стадиям. Он не запускает
их собственные разборщики параметров.

| Ключ | Действие |
| --- | --- |
| `--debug`, `-d` | Выбирает Debug. Без него используется Release |
| `--clean`, `-c` | Перед конфигурацией удаляет выбранное дерево сборки. У C# при её участии удаляется и собственное дерево выбранной конфигурации |
| `--ninja` | Выбирает генератор Ninja при создании дерева |
| `--no-parallel` | Устанавливает одно параллельное задание. Иначе число задаётся в `BUILD_JOBS`, по умолчанию `nproc` в Bash или число логических процессоров в PowerShell |
| `--ccache`, `--no-ccache` | Разрешает или отключает применение ccache. По умолчанию используется, если найден и компилятор не MSVC |
| `--pch`, `--no-pch` | Предкомпилированный заголовок для выбранных целей C++, по умолчанию включён. Для динамических библиотек MSVC пропускается |
| `--unity`, `--no-unity` | Экспериментальная сборка выбранных целей группами до восьми файлов, по умолчанию выключена |

Имя генератора можно задать в `CMAKE_GENERATOR_NAME` или,
если та не задана, в `TERMIN_CMAKE_GENERATOR`. После появления
`CMakeCache.txt` сценарий больше не передаёт `-G`. Для смены
генератора удобнее выбрать новый `BUILD_DIR`. В старом каталоге
заодно останутся пути к [найденным пакетам](../embedding/cmake.md).

[Настройка ccache](https://github.com/mirmik/termin/blob/master/cmake/TerminCompilerLauncher.cmake)
различает собственный выбор проекта и программу, которую установил
вызывающий. При `--no-ccache` проект снимает только собственную настройку.
В [сборке Visual Studio](https://github.com/mirmik/termin/blob/master/scripts/Invoke-CMakeBuild.ps1)
параллелизм отдельных проектов и компиляций внутри них связан общим
ограничением `CL_MPCount`. Поэтому `BUILD_JOBS=6` не означает
по шесть компиляций для каждого из шести проектов.
