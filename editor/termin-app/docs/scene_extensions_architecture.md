# Какие службы есть у открытой сцены

В окне **Debug → Scene Manager** у каждой сцены видны её ключ, роль,
режим, дескриптор, корневые сущности и список `Extensions`.
Это снимок живого экземпляра. У двух сцен, полученных из одного
файла, списки служб могут различаться.

![Scene Manager во время паузы. Выбрана сцена RUNTIME с тремя расширениями](play/manager.png)

Внизу окна — `Scenes: 2 | Entities: 8 | Playing: 0`. Это [начальный
проект](concepts.md) на паузе. У исходника и игровой копии по четыре
сущности. Первый находится в режиме `INACTIVE`, вторая в `STOP`.
Счётчик `Playing` считает экземпляры с режимом `PLAY`, поэтому
показывает ноль. Между тем [игровой сеанс](play.md) продолжает
существовать. У выбранной сцены по-прежнему есть `world_context`.

## Три списка

В [консоли редактора](editor-mcp.md) состав служб можно рассмотреть
сразу с трёх сторон.

```python
from termin.engine import default_scene_extensions, scene_ext_attached_names

print(default_scene_extensions())
print(scene_ext_attached_names(scene))
print(sorted(scene.serialize().get("extensions", {})))
```

Вот результаты для новой сцены проекта до и после входа в игру.
На паузе показана копия. В эту сцену мы не добавляли ни коллайдеров,
ни навигации.

| Источник | В начале работы | У игровой копии |
| --- | --- | --- |
| Список по умолчанию для создания | `0, 1, 2` | `0, 1, 2` |
| Подключены к этому экземпляру | `render_mount`, `render_state`, `collision_world` | `render_mount`, `render_state`, `world_context` |
| Попадают в документ | `render_mount`, `render_state` | `render_mount`, `render_state` |

`default_scene_extensions()` возвращает номера типов, которые движок
предлагает подключить при создании обычной сцены с выводом. В список
входят `render_mount` и `render_state`. Если в этом процессе
зарегистрирован `collision_world`, в него входит и мир столкновений.
Именно такой список редактор передаёт при [открытии файла](document.md).

Для первой сцены в Play применяется другой способ создания.
`SceneManager.copy_scene` создаёт экземпляр с пустым перечнем
расширений, а затем восстанавливает его из содержимого исходника.
В сериализованных данных находятся [описание вывода](https://mirmik.github.io/termin/render/viewports/)
и [параметры освещения](https://mirmik.github.io/termin/render/lighting/). Оба расширения
восстанавливаются. Содержимого [мира столкновений](https://mirmik.github.io/termin/termin-collision/collision-world/)
в этом документе нет. Действующий [контекст мира](https://mirmik.github.io/termin/engine/world/)
появляется при подключении экземпляра к сеансу.

Узнать, какие из служб действительно подключены сейчас, можно через
`scene_ext_attached_names(scene)`. Подробности регистрации и правила
записи каждого типа разобраны в [справочнике по сценам](https://mirmik.github.io/termin/termin-scene/extensions/).

## Что меняют кнопки

Большинство действий в диалоге относятся к выбранной строке. Это особенно важно,
когда в списке два одинаковых файловых пути. Метка `Editing: YES`
показывает, к какому экземпляру привязан редактор. На снимке такую
метку получил именно `RUNTIME`.

| Команда | Граница действия |
| --- | --- |
| `Inactive`, `Stop`, `Play` | Изменяют режим одного экземпляра через `SceneManager.set_mode`. Сами по себе не создают новую игровую копию или сеанс работы мира |
| `Duplicate` | Создаёт под новым именем копию с той же ролью. Имя должно быть свободно для данной роли. По умолчанию у копии нет файлового адреса |
| `Render Attach`, `Render Detach` | Подключают или снимают вывод сцены |
| `Editor Attach`, `Editor Detach` | Первая команда подключает инструменты к выбранной сцене. Вторая снимает текущую привязку независимо от выбора |
| `Unload` | Снимает привязку редактора, если требуется, и запрашивает закрытие выбранной сцены |
| `Refresh` | Снова читает состояние менеджера, включая режимы и число сущностей |

`SceneManagerController.refresh()` составляет снимок по всем записям
менеджера. В `ManagedSceneSnapshot.handle` показаны индекс и поколение
через двоеточие. Вторая сцена с таким же именем после повторной загрузки
получит другой дескриптор. Если важно проверить, кому ещё принадлежит
ссылка на объект, полезно сверить обе части.

[Получение расширений по умолчанию](https://github.com/mirmik/termin/blob/master/engine/termin-engine/src/tc_scene_render_ext.cpp) ·
[Копирование](https://github.com/mirmik/termin/blob/master/engine/termin-engine/bindings/scene_manager_bindings.cpp) ·
[Модель окна](https://github.com/mirmik/termin/blob/master/editor/termin-app/termin/editor_core/scene_manager_model.py) ·
[Команды](https://github.com/mirmik/termin/blob/master/editor/termin-app/termin/editor_native/scene_manager_dialog.py)
