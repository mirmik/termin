# Шаблон конвейера и адаптер сцены

Каноническая структура, двоичный формат `TPLT` и правила владения
[описаны в termin-render-core](../../../../graphics/termin-render-core/docs/architecture/pipeline-template.md).
Сборка графа из файла, выбор шаблона и переподключение к сцене описаны
[в справочнике движка](../../../../docs/render/pipelines.md).

Для адаптера существенна граница между двумя операциями.
[`tc_pipeline_create_from_template`](../../../../graphics/termin-render-core/include/render/tc_pipeline.h)
выделяет пустую исполняемую коллекцию, удерживающую шаблон.
[`RenderPipeline(const TcPipelineTemplate&)`](../../../../graphics/termin-render-core/src/render_pipeline.cpp)
также восстанавливает экземпляры проходов и их данные.

[PipelineAsset](../../../termin-default-assets/python/termin/default_assets/render/pipeline_asset.py)
при чтении `.pipeline` преобразует узловой граф в список проходов или
принимает такой список непосредственно. Свойство `canonical_resource`
возвращает шаблон. Каждое чтение `pipeline` создаёт самостоятельный
экземпляр со своим графом и кэшем. Освобождение одного экземпляра
не закрывает другие.
