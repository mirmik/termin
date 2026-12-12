# Инструмент выбранного компонента

Когда в инспекторе открывают `TileMapRenderer2D`, появляется возможность
[рисовать по клеткам](editor-tile-maps.md). При выборе другого компонента
инструмент нужно убрать из рабочего вида, а карта должна остаться в сцене.
Поэтому служба редактирования компонента существует ровно столько,
сколько продолжается работа с этим выбором.

В нативном редакторе этот механизм используют [посадки](https://mirmik.github.io/termin/geometry/planting/),
[процедурный меш](https://mirmik.github.io/termin/geometry/procedural/) и карта тайлов. У каждого
своя модель инструмента и свой способ построить элементы интерфейса.

## Две регистрации

`ComponentEditorExtensionRegistry` сопоставляет точное имя типа
компонента с функцией создания инструмента. У такого объекта два
обязательных метода. `attach(editor, entity, component_ref)` подключает
его к выбранному компоненту. `detach()` снимает подключения.

`NativeComponentExtensionProjectorRegistry` сопоставляет тому же имени
функцию, которая получает инструмент и нативный документ `TcDocument`.
Результат — `ComponentExtensionPresentation`. В него могут входить
правая и левая панели, операция `refresh` для обновления значений
и `close` для освобождения интерфейса.

| Имя типа | Модель | Функция создания интерфейса |
| --- | --- | --- |
| `TileMapRenderer2D` | `TileMapEditorExtension` | `project_native_tile_map_extension` |
| `ProceduralMeshComponent` | `ProceduralMeshExtensionModel` | `project_native_procedural_mesh_extension` |
| `FoliageLayerComponent` | `FoliageLayerEditorExtension` | `project_native_foliage_extension` |

Обе записи создаёт `register_native_component_extensions`. Отсутствие
модели означает, что для типа хватит обычного инспектора. Если модель
создана, а соответствующей ей функции нет, нативный реестр сообщает
`KeyError`. В обоих реестрах повторная регистрация под тем же
непустым именем меняет обработчик для последующих обращений.

## Смена выбора

`ComponentEditorExtensionSession.select_component(entity, ref, type_name)`
сначала закрывает прежний инструмент. Затем создаёт новый, вызывает
`attach`, получает представление и размещает панели. При неудаче
пытается снять подключения, освобождает представление и передаёт
исключение вызывающему. У объекта должен быть рабочий `detach` даже
после частично выполненного `attach`.

Вызов `clear()` сначала снимает собственные ссылки сеанса на активный
инструмент. После этого вызывается `detach` и убираются панели.
Ошибка отключения регистрируется в журнале. Очистка представления
продолжается. Эта последовательность нужна и при простой смене строки
в инспекторе, и при [переключении всего документа](editor-architecture.md).

У такого инструмента нет собственного ключа в
[`scene.extensions`](scene_extensions_architecture.md). Сохраняемые
данные принадлежат компоненту или ресурсу. Для команды, доступной
вне зависимости от выбранного компонента, удобнее
[меню проекта](init-script.md).

[Подключение и очистка](https://github.com/mirmik/termin/blob/master/editor/termin-app/termin/editor_core/component_editor_extension.py) ·
[Встроенные инструменты](https://github.com/mirmik/termin/blob/master/editor/termin-app/termin/editor_native/component_extensions.py) ·
[Проверки отказов](https://github.com/mirmik/termin/blob/master/editor/termin-app/tests/test_component_editor_extension.py)
