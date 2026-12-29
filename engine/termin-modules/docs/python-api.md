# Интерфейсы и команды

У модулей проекта есть два уровня управления из Python.
`termin_modules.ModuleRuntime` предоставляет загрузчик и операции над
его записями. `termin.project_modules.ProjectModulesRuntime` дополнительно
настраивает SDK, окружение Python, связь с движком и обработку изменений.
Разница видна даже у одноимённого метода `reload_module`.

## Операции над проектом

| Метод `ProjectModulesRuntime` | Смысл и результат |
| --- | --- |
| `discover_project(root)` | Завершить прежний сеанс, подготовить новый, обнаружить модули. Возвращает `bool` |
| `load_project(root)` | Обнаружить и загрузить весь проект в новом сеансе. Возвращает `bool` |
| `records()`, `find(id)` | Записи в данном сеансе. При промахе `find` возвращает `None` |
| `runtime()` | Текущий низкоуровневый `ModuleRuntime`. При новом обнаружении он может смениться |
| `load_module(id)`, `unload_module(id)` | Операция с одним модулем. Результат `bool` |
| `reload_module(id)` | Заменить модуль **вместе с загруженными потребителями**. Низкоуровневый аналог — `reload_module_with_dependents` |
| `mark_modules_dirty_for_path(path)` | Найти и отметить модули, которым принадлежит изменённый путь |
| `dirty_modules()`, `changed_modules()` | Причины отмеченных изменений и более широкий список, включающий необходимость сборки и замены библиотек |
| `prepare_changed_modules_for_play()` | Применить ожидающие изменения. При отказе затронутая группа остаётся отмеченной для повторной попытки |
| `bind_native_library(id)` | Получить доступ к функциям [одного поколения](native.md) библиотеки |
| `close()` | Завершить сеанс. При неудаче возвращает `False` и оставляет возможность повторить закрытие |

У обёртки есть свойства `project_root`, `closed`, `last_error` и
`sync_live_scenes`. Передача `scene_manager` при создании включает
синхронизацию открытых сцен. Её можно менять методом
`set_sync_live_scenes(enabled)`. Для наблюдения за операциями есть
`add_listener` и `remove_listener`, для строк вывода сборки —
`add_build_output_listener` и `remove_build_output_listener`.

Панель **Debug → Modules** (`F8`) сохраняет выбор по идентификатору
модуля. Если модуль исчез из списка, панель снимает выделение и отключает
команды для выбранного модуля. Счётчик `changed` учитывает каждый модуль
один раз. Метка `dirty` означает изменение исходных файлов, `stale` —
необходимость пересборки. Если пересборка не требуется, но
`needs_reload(id)` возвращает `True`, панель показывает `reload pending`.
При открытии панели и после операции редактор проверяет все модули,
при событии загрузчика — только затронутый модуль.

## Работа с записями

В C++ для собственного `ModuleRuntime` настраивают `ModuleEnvironment`
и подключают реализации через `register_backend`. В Python это
`register_cpp_backend(CppModuleBackend())` и
`register_python_backend(PythonModuleBackend())` из `termin_modules`.
В полном проектном интерфейсе оба загрузчика уже подключены.

`ModuleRuntime.list()` и `find(id)` дают доступ к записям текущего
загрузчика. Их содержимое меняется в ходе работы. Для долгого хранения
подходят скопированные имена и значения. После смены загрузчика
или повторного обнаружения записи следует запросить заново.

| Поля Python у `ModuleRecord` | Содержание |
| --- | --- |
| `id`, `kind`, `descriptor_path`, `dependencies`, `ignored` | Идентификатор, `ModuleKind.Cpp` или `ModuleKind.Python`, место описания, зависимости и признак пропуска |
| `state`, `cleanup_phase` | [Состояние и незавершённый этап](lifecycle.md). Отсутствие этапа в Python обозначено `ModuleCleanupPhase.None_` |
| `error_message`, `diagnostics` | Причина отказа и дополнительный вывод, например журнал компилятора |
| `python_root`, `python_packages`, `python_requirements` | Окружение импорта |
| `native_artifact_path`, `native_runtime_files`, `clean_command` | Основной файл библиотеки, соседние файлы и команда очистки |
| `native_additional_outputs` | Список путей `pathlib.Path` к дополнительным результатам сборки после подстановки переменных |

У `ModuleEvent` читаются `kind`, `module_id` и `message`. События
`Loading` и `Loaded` относятся к разным моментам. Например, после
`Loading` ещё возможен отказ фабрики или импорта. При расследовании
`CleanupFailed` важна и фаза в записи самого модуля.

## Выборочная загрузка на примере двух модулей

Фрагмент рассчитан на полный SDK и копию [каталога project](https://github.com/mirmik/termin/tree/master/engine/termin-modules/examples/basic/project)
в качестве текущего каталога. Нативный пример собирается в Linux
с установленным CMake и совместимым компилятором. Пакету `python_demo`
достаточно стандартного окружения, поэтому проектное `.venv` отключено.

```python
from pathlib import Path
from termin.project_modules import ProjectModulesRuntime

project = Path.cwd()
runtime = ProjectModulesRuntime(use_project_venv=False)
try:
    if not runtime.discover_project(project):
        raise RuntimeError(runtime.last_error)
    ordered = runtime.runtime().resolve_closure(["python_demo"])
    for name in [record.id for record in ordered]:
        if not runtime.load_module(name):
            raise RuntimeError(runtime.last_error)
        print(name, runtime.find(name).state.name)
    if not runtime.reload_module("cpp_demo"):
        raise RuntimeError(runtime.last_error)
finally:
    if not runtime.close():
        raise RuntimeError(runtime.last_error)
```

`resolve_closure` в Python возвращает упорядоченные записи или вызывает
`RuntimeError` при ошибке графа. В этом примере печатаются
`cpp_demo Loaded` и `python_demo Loaded`. Последующий запрос замены
повторно импортирует `python_demo`. Тот же вызов `reload_module("cpp_demo")`
непосредственно у `ModuleRuntime` завершился бы отказом из-за живого
потребителя.

## Командная строка

`termin modules` и `termin modules warmup` запускают одну и ту же операцию.
В качестве проекта принимается файл `.terminproj` или каталог внутри
проекта. По умолчанию поиск начинается с текущего каталога и идёт вверх.
Для самостоятельного примера выше достаточно программного интерфейса.
Команда CLI ожидает проект с `.terminproj`.

```bash
termin modules --project Workshop.terminproj
termin modules warmup --project Workshop.terminproj --module cpp_demo --module python_demo
```

Первая команда загружает весь проект в порядке зависимостей. Вторая
явно задаёт порядок. Если оставить только `--module python_demo`,
операция завершится с кодом 1 и сообщением
`Dependency is not loaded: cpp_demo`. Параметр `--quiet` оставляет
диагностику ошибок.

Прогрев может создать или дополнить проектное `.venv`, установить
требования, вызвать команды сборки, импортировать пакеты и запустить
инициализацию библиотек. Он исполняет код проекта в своём процессе
с отключённой синхронизацией открытых сцен.

| Параметр CLI с идентификатором | Соответствующая операция |
| --- | --- |
| `--build-module` | `build_module` запускает сборку без загрузки результата |
| `--clean-module` | `clean_module` запускает настроенную очистку. Для активного модуля прямой вызов отвергается |
| `--rebuild-module` | `rebuild_module` при необходимости выгружает модуль, выполняет доступную очистку, затем сборку. Сам результат не загружает |

Параметры можно повторять. При смешении групп сначала выполняются
запросы `--module`, затем сборки, очистки и пересборки. Внутри группы
сохраняется порядок аргументов. Для подготовки кода при открытой сцене
есть [отдельный процесс сборки](callbacks.md).

[Интерфейс C++](https://github.com/mirmik/termin/blob/master/engine/termin-modules/include/termin_modules/module_runtime.hpp) ·
[Биндинги](https://github.com/mirmik/termin/blob/master/engine/termin-modules/python/bindings/termin_modules_module.cpp) ·
[Проектная обёртка](https://github.com/mirmik/termin/blob/master/editor/termin-project-modules/python/termin/project_modules/runtime.py) ·
[Реализация CLI](https://github.com/mirmik/termin/blob/master/editor/termin-project-modules/python/termin/project_modules/warmup.py)
