# Восемнадцать пакетов Graphics

В [перечне района](https://github.com/mirmik/termin/blob/master/build-system/districts.json) `termin-glb-native`
и `termin-glb` занимают две строки. В меню импорта модели виден один
пункт. А в [списке целей CMake](../../embedding/catalog.md) на всю
работу с GLB приходится одна цель `termin_glb::termin_glb`. У каждого
списка своё назначение. Ниже за единицу принята библиотека или пакет
исходного дерева. Последний столбец помогает обратиться к нему
из установленного [SDK](sdk.md).

## Данные из файла

| Пакет | Что можно получить отдельно от проекта | Имена в SDK |
| --- | --- | --- |
| `termin-image` | [Массив RGBA и его размеры](../../assets/textures.md), кодирование PNG, [сравнение снимков](../../diagnostics/image-diff.md) и [запись OpenEXR из Python](../../diagnostics/screenshot.md#exr) | `termin.image`, `termin_image::termin_image` |
| `termin-mesh` | [Вершины, индексы и части сетки](../../assets/meshes.md) | `termin.mesh`, `tmesh::termin_mesh` |
| `termin-glb-native` | [Состав документа GLB](../../assets/glb.md), байты изображения, публикацию выбранного меша | `termin.glb.native` |
| `termin-glb` | Массивы и связи [модели glTF или GLB](../../assets/glb.md), варианты преобразования осей | `termin.glb`, `termin_glb::termin_glb` |

Имена в файле и имена типов Termin могут совпадать лишь отчасти.
В частности, `scene` в загруженной модели ещё не означает открытую
сцену движка. [Следующий шаг](boundaries.md) зависит от того, будет
ли это просмотр, импорт в проект или создание экземпляра.

## Движение

| Пакет | Где хранятся исходные данные | Имена в SDK |
| --- | --- | --- |
| `termin-skeleton` | В [иерархии костей](../../animation/skeleton.md) с исходными преобразованиями | `termin.skeleton`, `termin_skeleton::termin_skeleton` |
| `termin-animation` | В [дорожках](../../animation/clip.md) со своими ключами и способом интерполяции | `termin.animation`, `termin_animation::termin_animation` |
| `termin-tween` | В [описании перехода](../../animation/tween.md). Начальное значение можно взять у адресата в момент старта | `termin.tween` |

В клипе можно сохранить больше, чем умеет воспроизвести его
`sample_track`. Линейные и ступенчатые дорожки перемещения, поворота
и масштаба читаются во времени. У кубических кривых и весов изменения
формы такой вызов пока даст `RuntimeError`. Для [файла анимации](../../animation/file.md)
возможность сохранить эти данные имеет самостоятельную ценность.

## Команда и результат

| Пакет | Операция | Имена в SDK |
| --- | --- | --- |
| `termin-graphics` | Создать [устройство](../../render/devices.md), записать команды, получить текстуру | `termin.graphics`, `tgfx::termin_graphics2`, для ресурсов также `tgfx::termin_graphics` |
| `termin-materials` | Разобрать [программу](../../render/shaders.md), назначить фазы и [параметры](../../render/materials.md) | `termin.materials`, `termin_materials::termin_materials` |
| `termin-shader-runtime` | Найти [инструменты](../../render/artifacts.md) и задать пути к результатам компиляции | `termin.shader_runtime`, `termin.shader_tools` |
| `termin-render-core` | Опубликовать [снимок](rendering.md), составить расписание проходов и исполнить их | `termin_render_core::termin_render_core` |
| `termin-graphics-mcp` | Считать текстуру и [оформить снимок](../../diagnostics/screenshot.md) для ответа | `termin.graphics.mcp` |

У `termin-render-core` нет самостоятельной привязки Python. Его
[структуры C и классы C++](https://github.com/mirmik/termin/tree/master/graphics/termin-render-core/include)
можно использовать без `termin-render` из района Engine.
Для вывода двумерного рисунка можно обойтись и без самого ядра
рендеринга. Пример [с двумя парусами](getting-started.md) использует
только устройство с холстом, кодировщик изображений и Core.

## Представление и ввод

| Пакет | Собственные объекты | Имена в SDK |
| --- | --- | --- |
| `termin-window` | [Окно, события и показ текстуры](../../render/windows.md) | `termin.window`, `termin_window::termin_window` |
| `termin-visual-scene` | [Деревья визуальных элементов](../../render/visual-scene.md), преобразования, проверка попадания | `termin.visual_scene`, `termin_visual_scene::termin_visual_scene` |
| `termin-gui-native` | [Документы](../../interface/document.md), [раскладка](../../interface/layout.md), [получатель ввода](../../interface/routing.md) | `termin.gui_native`, `termin_gui_native::termin_gui_native` |
| `termin-nodegraph` | [Узлы, разъёмы и соединения](../../interface/nodes.md), отдельно их представление | `termin.nodegraph`, `termin_nodegraph::core`, `termin_nodegraph::ui` |
| `tcplot` | [Оси, ряды и метки](../../interface/plots.md), [поверхности](../../interface/plots3d.md) | `termin.plot`, `tcplot::tcplot` |
| `tcplot-gui-native` | Виджеты `Plot2D` и `Plot3D` для документа | `termin.plot.gui_native`, `tcplot_gui_native::tcplot_gui_native` |

У графика может быть несколько представлений. Место, где библиотека
включена в набор виджетов, легче всего найти по `Plot2D`. Место,
где задаётся интервал значений, — по самой оси. На двух соседних
страницах [галереи](../../embedding/gallery.md) видно, как подменяется
содержимое узлов при прежней структуре графа.
