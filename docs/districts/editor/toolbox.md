# Девять пакетов Editor

За короткой командой могут стоять два пакета. В строке
`termin inspect Port.scene` имя команды разбирается в C++, сам файл
читает программа на Python из пакета плеера. Библиотеки для чтения
сцены и префаба она получает от [Engine](../engine/toolbox.md).

## Приложения и команды

| Пакет | Назначение |
| --- | --- |
| [`termin-app`](https://github.com/mirmik/termin/tree/master/editor/termin-app) | [Сеанс редактора](https://mirmik.github.io/termin/termin-app/editor-architecture/), документы и [история](https://mirmik.github.io/termin/termin-app/history/), [инструменты](https://mirmik.github.io/termin/termin-app/component-tools/), [MCP](https://mirmik.github.io/termin/termin-app/editor-mcp/). Здесь же `termin.launcher` и [`termin.scene_preview`](gap.md) |
| [`termin-cli`](https://github.com/mirmik/termin/tree/master/editor/termin-cli) | Распределитель [`termin`](https://mirmik.github.io/termin/termin-app/termin-cli/) и программы `termin_init`, `termin_runner`, `termin_builder`, `termin_modules_cli`, `termin_show`, `termin_stdlib` |
| [`termin-player`](https://github.com/mirmik/termin/tree/master/editor/termin-player) | `termin_player`, [`PlayerRuntime`](https://mirmik.github.io/termin/termin-app/source-player/), [`HeadlessRuntime`](../../engine/headless.md), [`open_authoring_project`](sdk.md) и чтение сохранённого графа. В Python — `termin.player` |

Например, у команд `inspect`, `validate` и `preview` общий
[вход](https://github.com/mirmik/termin/blob/master/editor/termin-cli/src/termin.cpp). Дальше расходятся даже пути
импорта. [Первые две](https://mirmik.github.io/termin/termin-app/validation/) могут обойтись
без графики. Третья создаёт отдельную камеру и [конвейер просмотра](https://github.com/mirmik/termin/blob/master/editor/termin-app/termin/editor_core/editor_pipeline.py).

## Устройство проекта

| Пакет | Назначение |
| --- | --- |
| [`termin-project`](https://github.com/mirmik/termin/tree/master/editor/termin-project) | [Правила путей](https://mirmik.github.io/termin/termin-app/scene-paths/), [создание проекта](https://mirmik.github.io/termin/termin-app/concepts/), [общие настройки](https://mirmik.github.io/termin/termin-app/project-settings/) и идентификация приложения. В Python — `termin.project` и `termin.project.settings` |
| [`termin-project-modules`](https://github.com/mirmik/termin/tree/master/editor/termin-project-modules) | [`ProjectModulesRuntime`](https://mirmik.github.io/termin/termin-modules/python-api/), изменение файлов модулей, подготовка сборки, восстановление [неизвестных компонентов](https://mirmik.github.io/termin/termin-scene/unknown/). В Python — `termin.project_modules` |
| [`termin-scene-recipe`](https://github.com/mirmik/termin/tree/master/editor/termin-scene-recipe) | [Сравнение рецепта с правками автора](../../assets/recipes.md). `SceneRecipeService` обращается к предоставленному `SceneRecipeBackend`. В Python — `termin.scene_recipe` |
| [`termin-project-build`](https://github.com/mirmik/termin/tree/master/editor/termin-project-build) | [`BuildProfileStore`](https://mirmik.github.io/termin/termin-app/build-profiles/) и проверка профиля, [поиск ресурсов](https://mirmik.github.io/termin/termin-app/inventory/), [экспорт и упаковка](https://mirmik.github.io/termin/termin-app/build-checks/). В Python — `termin.project_build` |

При обновлении сцены по рецепту [сервис](https://github.com/mirmik/termin/blob/master/editor/termin-scene-recipe/python/termin/scene_recipe/service.py)
запрашивает прежнюю запись рецепта и текущее состояние. Как получить
эти данные из открытого документа и внести результат с возможностью
отмены, знает [адаптер в редакторе](https://github.com/mirmik/termin/blob/master/editor/termin-app/termin/editor_core/scene_recipe_adapter.py).
Правило разбора конфликта остаётся тем же и для другого клиента сервиса.

## Два пути от модели

| Пакет | Назначение |
| --- | --- |
| [`termin-model-viewer`](https://github.com/mirmik/termin/tree/master/editor/termin-model-viewer) | [`termin show`](https://mirmik.github.io/termin/termin-app/models/) строит `VisualModel` и показывает её в отдельном окне. В Python — `termin.model_viewer.run_viewer` |
| [`termin-glb-adapters`](https://github.com/mirmik/termin/tree/master/editor/termin-glb-adapters) | [`GLBAsset`, плагины импорта и `instantiate_glb`](../../assets/glb.md), восстановление [адресов дорожек](../../animation/player.md) у сохранённых экземпляров. В Python — `termin.glb_adapters` |

Оба потребителя используют [чтение GLB](../graphics/toolbox.md).
[Просмотрщику](https://github.com/mirmik/termin/blob/master/editor/termin-model-viewer/python/termin/model_viewer/model.py)
достаточно мешей, материалов и преобразований. При создании
[экземпляра в сцене](https://github.com/mirmik/termin/blob/master/editor/termin-glb-adapters/python/termin/glb_adapters/instantiator.py)
важно сохранить ещё и адреса узлов. Иначе после появления второго
персонажа с суставом `Hand` дорожка одного могла бы поворачивать руку
другого. Подробности разобраны [на границе с Graphics](boundaries.md).
