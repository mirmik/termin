# Что везёт с собой программа .NET

Файл `Termin.Native.dll` есть и у приложения с трёхмерной сценой,
и у окна с графиком температуры. По имени сборки нельзя определить,
есть ли в ней `Scene`. Это решено ещё до компиляции C#, когда CMake
выбрал интерфейс для генератора SWIG.

## Два профиля одной сборки

| Что нужно приложению | `full` | `plot-d3d11` |
| --- | --- | --- |
| [Сцены и компоненты](csharp.md), дисплей движка, манипулятор трансформаций | Есть | Нет |
| `Chart2D`, `MultiChart2D`, `RetainedChart3D`, собственный документ UI, граф узлов | Есть | Есть |
| Библиотека при сборке под Linux x64 | `Termin.Native` | `Termin.Native` |
| Дополнительно при сборке под Windows | `Termin.Wpf` с поддержкой сцены | `Termin.Wpf` для графиков и документов |

Полный SDK задаёт первый профиль, Graphics — второй. У Core
этапа C# нет. В общей сборке под Windows этот этап включён,
под Linux его добавляет `--csharp`. Если нативная часть уже
установлена, можно отдельно вызвать `task build:csharp`.
Ему нужны CMake, SWIG и .NET SDK.

При `--profile=full` используется [termin.i](https://github.com/mirmik/termin/blob/master/termin-csharp/termin.i),
при `--plot-d3d11` — [termin_plot.i](https://github.com/mirmik/termin/blob/master/termin-csharp/termin_plot.i).
Второе имя описывает поставку графиков для Windows. Оно не включает
D3D11 в библиотеке для Linux. Например, на Linux
[проверка этого профиля](https://github.com/mirmik/termin/blob/master/termin-csharp/Termin.PlotBindings.Test/Program.cs)
отрисовала график через Vulkan.

[CMake](https://github.com/mirmik/termin/blob/master/termin-csharp/CMakeLists.txt) записывает выбранный профиль
и пути к сгенерированным исходникам и ресурсам установленного SDK в
`Termin.Native/Generated/TerminCsharpGeneratedProfile.props`.
Проект [Termin.Native.csproj](https://github.com/mirmik/termin/blob/master/termin-csharp/Termin.Native/Termin.Native.csproj)
собирается под `netstandard2.1`. Он использует этот файл и отклоняет
явно заданный `TerminCsharpProfile`, если тот расходится с уже
созданными биндингами. Проекты с `ProjectReference` берут шейдеры и
шрифты прямо из `share/termin` выбранного SDK. Два профиля в одном рабочем каталоге делят
сгенерированные файлы и каталог нативных библиотек.
Для независимой сборки им нужны отдельные копии исходников.

## От метода к библиотеке

Вызов `Camera.perspective_deg` проходит через обёртку SWIG и мост
`termin.so` или `termin.dll`. Вызов `scene.Entities.CreateEntity`
через P/Invoke сразу попадает в `tc_entity_pool_alloc` из
`termin_scene`. Поэтому одного перечня зависимостей моста
недостаточно. Библиотека, которую первым открывает код на C#,
может в него вообще не входить.

Важны и имена. В Linux у `libtermin_graphics2.so` есть ещё
имя `libtermin_graphics2.so.0`, записанное в ELF как `SONAME`.
При выкладке .NET имена одной библиотеки могут превратиться
в самостоятельные файлы. Если загрузить оба, у каждого окажутся свои
глобальные данные. CMake вписывает `SONAME` в `NativeLibraryNames.cs`,
чтобы прямые вызовы использовали тот же экземпляр, что и мост.
[Тест](https://github.com/mirmik/termin/blob/master/termin-csharp/Termin.Test/Program.cs) вызывает сначала SWIG,
потом P/Invoke и сверяет загруженные файлы в `/proc/self/maps`.

## Обманчивый успех на сборочной машине

В обычном Full SDK на Linux я скопировал содержимое `csharp/` и
проверил, откуда загрузчик берёт зависимости `termin.so`.
У самого моста в `RUNPATH` стоял только `$ORIGIN`. А у библиотек,
которые он открывал, после `$ORIGIN` оставался абсолютный путь
к исходной установке. Даже при пустом `LD_LIBRARY_PATH` четыре
зависимости нашлись там.

```text
libtermin_components_ui.so
libtermin_robotics.so.0
libtermin_glad.so.0
libtermin_qopt.so.0
```

Такой результат особенно легко пропустить, если и проверка проходит
в том же каталоге, где велась разработка. У `task smoke:avalonia-positioner`
есть ровно такая задача — проверить установленный SDK. Задача сама
добавляет нативные каталоги SDK к пути загрузчика.

Для самостоятельной поставки `task stage:engine:nuget` обходит
[зависимости](https://github.com/mirmik/termin/blob/master/core/termin-build-tools/termin_build/engine_nuget_native.py)
от нативных файлов C# до системных библиотек. Она проверяет разночтения
между одноимёнными файлами, добавляет необходимые имена `SONAME`
и правит пути в копиях ELF. У каждой библиотеки, которой нужны
соседи, теперь есть собственный `$ORIGIN`. Список оставшихся
системных зависимостей записан в `stage.json`.

## Состав Termin.Engine

У упаковщика два входа. Для каждого используется отдельная
[нативная установка](profiles.md) со своим `SDK_PREFIX` и `BUILD_DIR`.

| Архив | Нативная сборка |
| --- | --- |
| `linux-x64.zip` | `task build:cpp -- --no-sdl --no-opengl --vulkan --shader-artifacts=vulkan` |
| `win-x64.zip` | `task build:cpp -- --no-sdl --no-vulkan --no-opengl` |

На каждой машине за ней следуют две команды с тем же `SDK_PREFIX`.

```sh
task build:csharp -- --profile=full --no-opengl
task stage:engine:nuget
```

Выбор графического API принадлежит первой, нативной сборке. Передача
`--no-opengl` лишь на этапе C# не удалит уже скомпонованный OpenGL.
Например, попытка приготовить стадию Linux из моей обычной
настольной сборки остановилась на `libOpenGL.so.0`, которой нет
в перечне допустимых системных зависимостей этой поставки.

На этапе подготовки архива нужны компиляторы шейдеров, в частности
`slangc` и на Windows также FXC. На Linux нужны `readelf` и `patchelf`.
[Сборщик](https://github.com/mirmik/termin/blob/master/core/termin-build-tools/termin_build/engine_nuget_product.py)
сверяет артефакты и дополнительно получает варианты шейдеров материала
через планировщик движка. Среди них — вариант для обычной линии
в `ColorPass`. Наличие проверяет уже [изображение линии](positioner.md).

В проверенном архиве Linux было 366 файлов, перечисленных в
`stage.json`. Из них один — `runtimes/linux-x64/lib/net8.0/Termin.Native.dll`,
63 — имена нативных библиотек, включая варианты имени одного файла,
302 — ресурсы под `share/termin/`. Внешними остались загрузчик ELF,
`libc`, `libgcc_s`, `libm`, `libstdc++`, `libshaderc.so.1` и
`libvulkan.so.1`. Для отрисовки также нужен драйвер Vulkan.

`task package:engine:nuget` ожидает оба архива в `build/engine-nuget/`.
Они должны соответствовать одной ревизии. Компоновщик сверяет хеши,
совмещает каталоги шейдеров и добавляет шрифт `DroidSans.ttf`.
Под `ref/net8.0/` лежит сборка для компилятора. Реализацию при запуске
определяет идентификатор платформы, RID. Чтобы видеть, что получит
пользователь пакета, `task test:engine:nuget` собирает отдельное
приложение с `PackageReference`. Один и тот же кандидат проверяют
на обеих платформах.

## Отдельная программа из одной стадии

Для проверки модели сцены на Linux хватает уже первого архива.
У [проекта Pier](pier/Pier.csproj) есть ссылка на его управляемую
сборку. Нативные файлы проект кладёт рядом с программой, дерево
`share/termin` сохраняет. Режимы [программы](pier/Program.cs)
работают без окна, шрифта и графического устройства.

В корне репозитория после сборки стадии для Linux x64 эти команды
создают отдельный каталог. Пример проверен с .NET SDK 8.

```sh
work=$(mktemp -d)
unzip -q build/engine-nuget/linux-x64.zip -d "$work/runtime"
mkdir "$work/src"
cp docs/embedding/pier/Pier.csproj docs/embedding/pier/Program.cs "$work/src/"
dotnet publish "$work/src/Pier.csproj" -c Release -o "$work/output" \
    -p:TerminStage="$work/runtime"
dotnet "$work/output/Pier.dll" port editor/termin-app/docs/compass/Port.scene
dotnet "$work/output/Pier.dll" beacon
dotnet "$work/output/Pier.dll" rail > "$work/rail.csv"
dotnet "$work/output/Pier.dll" recorder
```

В первом случае программа [читает гавань](csharp.md), во втором
регистрирует [собственный тип](managed.md), в третьем записывает
[показания каретки](rail.md), в четвёртом сравнивает два способа
[скопировать схему](recorder.md). В отдельной проверке через
`/proc/self/maps` все 46 загруженных библиотек Termin оказались
под каталогом приложения. Это проверка содержимого Linux-архива.
Объединение двух стадий и выбор сборки NuGet по RID в этом опыте
не участвуют.

## Где искать WPF

В `Termin.Engine` нет `Termin.Wpf.dll`. Для размещения сцены
в [окне WPF](wpf.md) есть полная локальная сборка для Windows.
Для графиков выпускается другой пакет, `Termin.Graphics`.
Его контракт — `win-x64`, D3D11, профиль `plot-d3d11` и выбор
сборки WPF для проекта с `UseWPF`. Состав задан
[файлом поставки](https://github.com/mirmik/termin/blob/master/build-system/graphics-nuget-lock.json).
Под Windows его проверяет `task test:graphics:nuget`.

Оба пакета предоставляют собственную `Termin.Native.dll`.
Даже косвенное подключение `Termin.Graphics` или старого
`Termin.Graphics.Wpf` вместе с `Termin.Engine` даёт
[ошибку TERMIN001](https://github.com/mirmik/termin/blob/master/termin-csharp/nuget/Termin.Engine.targets).
Если в одном приложении нужны и сцена, и графики, они уже есть
в полном профиле.

## Графики и графы в Avalonia

Для Avalonia достаточно `Termin.Graphics` без `UseWPF`. После восстановления
зависимостей найдите запись `Termin.Graphics/<версия>` в `obj/project.assets.json`.
В каталоге пакетов NuGet откройте `termin.graphics/<версия>/README.md`.
Путь к каталогу показывает `dotnet nuget locals global-packages --list`.

В [таблице настроек для C#](https://github.com/mirmik/termin/blob/master/termin-csharp/NUGET_README.md#msaa-backgrounds-and-text)
есть пример отрисовки графа без WPF. В версии 0.5.9 у
`NativeDocumentRenderer` появились `MsaaSamples`, `FontScale` и `ClearColor`.
С версии 0.5.10 у самостоятельных графиков и всех документов, включая граф
узлов, по умолчанию включено 4× MSAA. В 0.5.9 для документов
нужно явно задать `renderer.MsaaSamples = 4`. Значение `1` отключает MSAA.
