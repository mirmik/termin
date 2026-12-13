# Шаблон конвейера и его экземпляр {#pipeline-templates-and-execution-instances}

В [шаблоне](../../include/render/tc_pipeline_template.h) у буфера есть
имя, формат, размеры и условия очистки. У него ещё нет адреса в памяти
графического устройства. Даже если два окна показывают одну сцену,
выделить буфер для одного окна и распоряжаться им от имени другого
было бы ошибкой. Поэтому рецепт может быть общим, а его исполнение
принадлежит каждому экземпляру отдельно.

## Из проекта в реестр {#authoring-model}

У автора есть две формы записи `.pipeline`. [Импортёр](../../../../engine/termin-default-assets/python/termin/default_assets/render/pipeline_asset.py)
принимает список проходов непосредственно. У графа он сперва переводит
связи узлов в имена входов и выходов, зависимости и порядок проходов.
Обе формы допускают перезагрузку. Для нового описания готовится
целый кандидат. При отказе прежняя версия остаётся в реестре.

`tc_pipeline_template` содержит заголовок `tc_resource_header` и
шесть упорядоченных массивов. В него попадают параметры проходов,
таблицы вложений `resource_views` и составных буферов `fbo_compositions`.
Исходный JSON графа, расположение узлов в редакторе и ссылка на сцену
для исполнения уже не нужны. В [пакет приложения](../../../../docs/engine/package.md)
записывается двоичное описание.

## Срок жизни {#execution-state}

[Реестр](../../include/render/tc_pipeline_template_registry.h) различает
шаблоны по UUID. Дескриптор `tc_pipeline_template_handle` с индексом
и поколением позволяет проверить, жива ли запись. Для владения нужны
`tc_pipeline_template_retain` и `tc_pipeline_template_release`. В C++
их парой распоряжается [TcPipelineTemplate](../../include/termin/render/tc_pipeline_template.hpp).
После освобождения последней удерживаемой ссылки прекращается поиск
по этому UUID, а дескриптор теряет силу.

`tc_pipeline_create_from_template` выделяет пустой `tc_pipeline`
и удерживает шаблон. [Конструктор C++](../../src/render_pipeline.cpp)
`RenderPipeline(const TcPipelineTemplate&)` восстанавливает ещё и
проходы, требования к ресурсам, вложения и составные буферы.
`RenderPipelineInstance` — второе имя того же класса. Живые проходы,
собранный граф кадра и `PipelineRenderCache` принадлежат экземпляру.
Пример двух независимых экземпляров есть в [проверках пакета](../../tests/test_pipeline_template.cpp).

## Двоичная запись TPLT {#descriptor-format}

У формата файла и `tc_pipeline_template_payload_desc` отдельные номера
версий. Сейчас оба равны 5. У изменяемого ресурса имеется ещё и
`tc_pipeline_template_version()`. Этот счётчик растёт при успешном
`tc_pipeline_template_set_payload`. Он и UUID остаются за пределами
файла. [Четыре образца](../../../../docs/render/packet.md) позволяют
увидеть это в байтах.

В [записи](../../src/tc_pipeline_template_registry.c) `u` означает
`uint32_t`, `i` — `int32_t`, `f` — `float` IEEE 754. У всех трёх по
четыре байта, младший идёт первым. `s` — длина в байтах как `u` и
столько же байт UTF-8 без завершающего нуля. Выравнивания между
полями нет.

| Участок | Последовательность полей |
| --- | --- |
| Начало | Четыре байта `TPLT`, затем `u binary_version`, `u descriptor_version`, `u execution_model`, `s name` |
| Число записей | Шесть `u`, по одному на каждую таблицу в порядке ниже |
| Проход | `s type_name`, `s name`, `s parameters`, `s viewport_name` |
| Ресурс | `s name`, `s resource_type`, `s format`, `s viewport_name`, `i width`, `i height`, `f scale`, `u samples`, `u array_layers`, `u flags`, четыре `f clear_color`, `f clear_depth`, `u initialization_flags` |
| Зависимость | `u pass_index`, `s resource`, `u access` |
| Выход | `s viewport_name`, `s export_name`, `u color_content`, `i width`, `i height` |
| Вид вложения | `s name`, `s parent`, `u attachment` |
| Составной FBO | `s name`, `s color`, `s depth` |

Значения `execution_model` равны 1 для одного вида и 2 для XR.
У `access` единица означает чтение, двойка — запись, тройка — оба
действия. У `attachment` единица выбирает цвет, двойка — глубину.
Смысл `color_content` задан [отдельным перечислением](../../include/render/tc_color_output.h).

## Границы проверки

* `tc_pipeline_template_serialize(t, NULL, 0)` возвращает требуемый
  размер. При слишком маленькой ёмкости вернётся то же число. Данные
  в переданном буфере останутся на месте.
* `tc_pipeline_template_deserialize(uuid, data, size)` требует свободный
  UUID. Для зависимостей верхний предел равен 262 144 записям, для
  каждой из остальных пяти таблиц — 65 536. Неизвестная версия, обрыв
  данных или лишний байт после последней записи дают недействительный
  дескриптор.
* Имена буферов, видов и композиций должны различаться. Допустима
  ссылка на последующую запись. Ссылка на отсутствующее вложение,
  смешение цвета с глубиной в виде или цикл отвергаются. После отказа
  при замене описания у прежней версии сохраняются данные.
* У ядра `parameters` — непрозрачная строка. [Проверка пакета](../../../../editor/termin-project-build/python/termin/project_build/runtime_package_resource_validator.py)
  требует JSON-объект, если строка непуста, и отклоняет `UnknownPass`.
  Сам набор полей определяет конкретный тип прохода.
