# Встроенные программы движка {#built-in-shader-catalog}

У окончания [экранной линии](render/annotations.md) и у её стыка общий
исходный файл [`termin-engine-screen-line.slang`](render/stages.md?find=termin-engine-screen-line.slang).
Чтобы получить окончание, компилятор начинает вершинную программу
с `vs_cap_main`. Для стыка он берёт `vs_join_main`. Точка входа
фрагментной программы в обоих случаях одна и та же, `fs_main`.

В журнале движка эти два варианта можно различить по UUID.
У окончания это `termin-engine-screen-line-cap`, у стыка —
`termin-engine-screen-line-join`. Имя файла для загрузки определяется
уже по UUID, стадии и профилю графического устройства.

[Найти программу, исходник и точку входа](render/stages.md)

## Два каталога {#status}

В исходном дереве есть [`engine-shader-catalog.json`](https://github.com/mirmik/termin/blob/master/graphics/termin-graphics/resources/builtin_shaders/engine-shader-catalog.json).
Здесь говорится, **из чего собрать программу**. В результате сборки
получается ещё и `builtin-shader-artifacts.json`. По нему можно
проверить, **что собрали**. У файлов разные задачи.

| Вопрос | Где находится ответ |
| --- | --- |
| Какие стадии нужны и откуда их взять | `uuid`, `name`, `language` и `stages` в исходном каталоге |
| Для каких профилей собирать программу | `targets` в исходном каталоге. Без этого поля сборщик использует все запрошенные профили |
| Какие файлы нужны при составлении новых вариантов во время работы | `runtime_sources` у соответствующей записи |
| Какой из результатов загрузить на этом устройстве | Цель, стадия, UUID и `path` в перечне результатов сборки |
| На своих ли местах файлы программы и описания ресурсов | `sha256` и `layout_sha256` в том же перечне |
| Как передать матрицу, текстуру или цвет | [Описание ресурсов стадии](gpu-pipeline-layout.md) из файла с суффиксом `.layout.json` |
| Какое изображение получится на выходе | [Требования прохода](render-phase-semantics.md#shader-contracts) и код программы |

### Сколько исходников у одной программы {#current-catalog}

В каталоге от 20 декабря 2026 года у 45 записей Slang есть обе стадии,
у 32 только фрагментная, у одной только вершинная. Ещё одна запись
описывает [небо](render/stages.md?find=skybox) в формате `.shader`.
Всего 79 записей, 47 вершинных и 78 фрагментных стадий из 73 разных
файлов. В этом подсчёте участвуют файлы с точками входа для всех
профилей. У них есть и собственные зависимости.

[Указатель стадий](render/stages.md) строится заново при сборке книги.
Из журнала в его поле можно вставить цельный путь, например
[`shaders/webgpu/termin-engine-bloom-downsample.frag.wgsl.layout.json`](render/stages.md?find=shaders%2Fwebgpu%2Ftermin-engine-bloom-downsample.frag.wgsl.layout.json).
Если осталось только расширение `.glsl`, нужный профиль стоит выбрать
явно. Это расширение встречается у трёх профилей.

## Как движок получает программу {#source-resolution}

[Интерфейс C++](https://github.com/mirmik/termin/blob/master/graphics/termin-graphics/include/tgfx2/builtin_shader_sources.hpp)
доступен в `tgfx2/builtin_shader_sources.hpp`, функции находятся
в пространстве имён `tgfx`. Для чтения отдельной стадии нужны UUID
и имя стадии, например `"vertex"`.

| Вызов | Результат |
| --- | --- |
| `load_builtin_shader_stage_metadata_from_catalog(uuid, stage)` | Имя программы, язык, путь к файлу и точка входа |
| `load_builtin_shader_stage_source_from_catalog(uuid, stage)` | Текст файла указанной стадии. При ошибке записывает диагностику и возвращает пустую строку |
| `register_builtin_shader_from_catalog(uuid)` | Дескриптор `tc_shader`. Уже зарегистрированный UUID сразу даёт прежнюю запись. При отказе дескриптор недействителен |
| `load_builtin_shader_program_from_catalog(uuid)` | Имя и исходный текст программы в формате [`.shader`](render/shaders.md) |

Два примера поясняют границы регистрации через `tc_shader`.

**Прямоугольник во весь экран.** `termin-engine-fsq` описывает только
[вершинную стадию](https://github.com/mirmik/termin/blob/master/graphics/termin-graphics/resources/builtin_shaders/termin-engine-fsq.vert.slang).
Фрагментную добавит потребитель. Отдельно можно получить
[`engine_fullscreen_quad_vertex_shader()`](https://github.com/mirmik/termin/blob/master/graphics/termin-graphics/src/tgfx2/engine_shader_catalog.cpp).
Попытка зарегистрировать одну вершинную стадию в качестве шейдера
закончится сообщением [`fragment_source required`](https://github.com/mirmik/termin/blob/master/graphics/termin-graphics/src/resources/tc_shader_registry.c).

**Небо.** У `termin-engine-skybox` есть исходный
[`.shader`](https://github.com/mirmik/termin/blob/master/graphics/termin-graphics/resources/builtin_shaders/termin-engine-skybox.shader).
Поле `program.path` указывает на этот файл. Для него существует
последняя функция в таблице. Для предварительной компиляции в
`artifact_stages` описаны две стадии на Slang. Их тексты
[сверяются](https://github.com/mirmik/termin/blob/master/editor/termin-project-build/tests/test_runtime_package_exporter.py)
с результатом разбора `.shader`, включая созданные парсером объявления.

## Где лежит исходный каталог {#transitional-manifest}

В репозитории это `graphics/termin-graphics/resources/builtin_shaders/`.
При сборке SDK файлы попадут в `share/termin/builtin_shaders/`.
Одного совпадения имени файла с UUID недостаточно. Вызовы с суффиксом
`_from_catalog` разрешают новую запись через JSON. Файлы, которые
используют сразу несколько вариантов линии, показывают, почему шаблон
`<uuid>.slang` с точкой входа `vs_main` не годится для всех случаев.

В [загрузчике C++](https://github.com/mirmik/termin/blob/master/graphics/termin-graphics/src/tgfx2/builtin_shader_sources.cpp)
первым может получить запрос обработчик `set_builtin_shader_read_callback`.
В этом случае он увидит имя файла относительно корня
`set_builtin_shader_root`. Возврат `false` разрешает обычный поиск
в файловой системе. Возврат `true` с пустой строкой означает ошибку
чтения. Порядок каталогов можно запросить через `builtin_shader_roots()`.

1. Корень, заданный вызовом `set_builtin_shader_root`.
2. Каталог из `TERMIN_BUILTIN_SHADER_ROOT`.
3. `share/termin/builtin_shaders/` внутри `TERMIN_SDK`.
4. Такой же путь от каталога загруженной библиотеки и её родителей.
   Вместе с каталогом самой библиотеки проверяются до пяти уровней.
5. Такой же путь от текущего рабочего каталога.

Каталог JSON и файлы стадий ищутся по отдельности. Если найдена лишь
часть комплекта, следующий файл может прийти из другого корня.
Путь к готовым артефактам [задаётся отдельно](render/artifacts.md#где-движок-ищет-файл).

При [экспорте приложения из Python](https://github.com/mirmik/termin/blob/master/editor/termin-project-build/python/termin/project_build/runtime_package/builtin_shader_catalog.py)
список другой. У модуля, загруженного из исходников `editor/termin-project-build/python`,
первым идёт каталог Graphics в том же репозитории. Дальше проверяются
`TERMIN_SDK` и `sys.prefix` с установленным деревом `share/termin`.
У установленного модуля первый шаг пропускается даже внутри рабочего
дерева движка. Файлы стадий экспортёр читает рядом с выбранным JSON.
Если исходник потерян, в ошибке будет путь внутри этого же комплекта.

## Почему в приложении может не быть файла Slang {#artifact-layout}

В [пакет приложения](engine/package.md) из стандартной сцены
`make_default_scene()` при экспорте для Vulkan вошло 21 описание
встроенных программ. Всего в `shaders/vulkan/` получилось 39 файлов
SPIR-V. Рядом с каталогом встроенных программ оказалось всего 12 файлов
Slang и один `.shader`.

В частности, для [уменьшения изображения свечения](render/stages.md?find=bloom-downsample)
понадобились два готовых файла.

```text
shaders/vulkan/termin-engine-bloom-downsample.frag.spv
shaders/vulkan/termin-engine-bloom-downsample.frag.spv.layout.json
```

Первый в этом опыте занял 2 016 байт. Во втором два ресурса,
`u_params` и `u_texture`. Исходного `.frag.slang` этой стадии
в пакете нет. При регистрации Slang с признаком
`TC_SHADER_ARTIFACT_REQUIRED` загрузчик может вместо
отсутствующего исходника оставить служебный комментарий `termin artifact-only builtin shader stage`.
Такой текст годится для учёта стадии. Для рисования всё ещё нужен
скомпилированный файл, а запрос самого исходника завершится ошибкой.

В том же пакете есть `termin-engine-shadow.slang` и модули для
сборки вариантов [линий](render/annotations.md). Они перечислены
в `runtime_sources`. [Экспортёр](https://github.com/mirmik/termin/blob/master/editor/termin-project-build/python/termin/project_build/runtime_package/shaders.py)
сохраняет эти файлы, а для неба ещё и исходную программу вместе
с обеими подготовленными стадиями.

## Откуда берутся привязки {#resource-scope-policy}

Имя `u_params` встречается в разных программах. Даже размер блока
может быть разным. Область данных (`frame`, `pass`, `material`, `draw`,
`transient`) можно задать в исходнике Slang с помощью `[[TerminScope("pass")]]`
или передать [компилятору](render/artifacts.md#ключи-termin_shaderc-compile).
При отсутствии сведений об области обычный ресурс остаётся `unscoped`.
У ресурса с установленным в движке контрактом
[компилятор](https://github.com/mirmik/termin/blob/master/graphics/termin-graphics/tools/termin_shaderc.cpp)
проверяет тип и требует правильную область даже при знакомом имени.

В WebGPU у файла описания версия 3. Например, у `u_texture` в приведённой
программе оказались в группе 0 две привязки. Картинка получила номер
188, объект выборки — 190. Номера взяты из `webgpu.binding`
и `webgpu.sampler_binding`. Там же указаны тип выборки, вид объекта
выборки, аспект, размерность представления и признак мультисэмплинга.
У ресурсов с доступом на запись важен режим доступа. Восстанавливать
привязки по порядку объявлений в WGSL нельзя.

## Изменение комплекта {#migration-rule}

У новой встроенной программы должен быть стабильный UUID, исходник
и запись о том, какие функции компилировать. Для входов и выходов
стадий Slang используются семантики языка. Состав ресурсов следует
из исходника и требований владельца программы. Положение привязок
получается для каждого профиля при компиляции. Свойства конкретного
прохода и графического API в исходный каталог не переносятся.

В [сборке Graphics](https://github.com/mirmik/termin/blob/master/graphics/termin-graphics/CMakeLists.txt)
за предварительную компиляцию отвечают `TERMIN_BUILD_BUILTIN_SHADER_ARTIFACTS`
и `TERMIN_BUILTIN_SHADER_ARTIFACT_TARGETS`.
[Сборщик](https://github.com/mirmik/termin/blob/master/graphics/termin-graphics/cmake/compile_builtin_shader_artifacts.py)
учитывает файлы стадий, их зависимости и инструменты. Для повторного
использования результата он сверяет контрольные суммы файла и описания
ресурсов. Повреждение одного из них приводит к пересборке пары.

По умолчанию сборщик запускает до восьми процессов `termin_shaderc`,
по одному на доступный логический процессор. Чтобы ограничить нагрузку,
задайте, например, `TERMIN_SHADER_JOBS=2 task build`. Значение `1`
включает последовательную компиляцию. Число процессов не влияет на
ключ кеша и порядок записей в манифесте.

После каждой успешно скомпилированной стадии сборщик сохраняет пару
файлов и её контрольные суммы в `.builtin-shaders-pending` внутри
каталога результатов сборки. После Ctrl+C или ошибки следующий запуск
проверяет эти пары по тем же правилам, что и опубликованные артефакты.
Прерванную стадию он компилирует заново. Публикация начинается после
успешной компиляции всех стадий. После записи итогового манифеста
сборщик удаляет промежуточный каталог.

В [проверке WebGPU](https://github.com/mirmik/termin/blob/master/graphics/termin-graphics/tests/python/test_termin_shaderc_webgpu_cli.py)
считаются только стадии с `language: slang`, доступные для этой цели.
В каталоге от 20 декабря их 113. Команда `task check:webgpu-shaders`
проверяет также две стадии неба из `artifact_stages`. В отчёте видно,
какие программы исключены по полю `targets`. Отказ Naga и ошибки
размещения ресурсов попадают в отчёт независимо друг от друга.

Тест Python вызывает Slang и валидатор Naga из
`build/toolchains` по версиям, закреплённым в репозитории. Путь
к каждому из них можно указать через `TERMIN_SLANGC` и
`TERMIN_WGSL_VALIDATOR` соответственно. Если инструмента по умолчанию
нет, тест пропускается. Ошибочный явный путь приводит к отказу.

У [проверки выхода вершины](https://github.com/mirmik/termin/blob/master/graphics/termin-graphics/tests/python/test_clip_space_policy.py)
другая область охвата. Она находит в тексте файла поля с семантикой
`SV_Position` и ищет прямые присваивания таким полям, в том числе
во вспомогательных функциях. Кроме встроенных программ Graphics
в неё входят файлы `.slang` и `.shader` из `termin-stdlib`.

При переносе SDK важно сохранить дерево `share/termin`. Например,
[`ShaderRuntime` в C#](https://github.com/mirmik/termin/blob/master/termin-csharp/Termin.Native/ShaderRuntime.cs)
при выборе корня D3D11 проверяет одновременно наличие исходного каталога
и двух вершинных программ для трёхмерного графика и текста.

[Проверки каталога](https://github.com/mirmik/termin/blob/master/graphics/termin-graphics/tests/python/test_builtin_shader_catalog.py) ·
[Загрузка через C++](https://github.com/mirmik/termin/blob/master/engine/termin-render-passes/tests/test_builtin_shader_sources.cpp) ·
[Первая сверка с WGSL](analysis/2026-08-02-builtin-slang-wgsl-audit.md)
