# Снимки в PNG и OpenEXR

Для [скриншота игры](player-series.md) начните с `termin preview --play`.
В Player можно снять [отдельный виджет](#widget) или
[несколько стадий одного кадра](graph.md#player-stages).

`capture_surface_screenshot` читает цвет готовой поверхности целиком.
`capture_texture_screenshot` получает дескриптор текстуры и размер
явно. Обе функции из `termin.graphics.mcp` доступны приложениям с
поставкой Graphics. Для их работы достаточно графического устройства
с поддержкой чтения и доступной ему текстуры. Редактор, сервер MCP
и сетевое соединение в этой операции не участвуют.

Для анализа света и значений за пределами диапазона 0–1 используйте
[экспорт OpenEXR](#exr). Для обычного просмотра экрана подходит PNG.
Два сохранённых PNG можно [сравнить с допуском и маской](image-diff.md).

## Как описан исходный цвет

У правого куба [два значения синего](pixels.md) стали неразличимы
при записи. Для цветов между нулём и единицей есть другой источник
расхождения. Здесь важно, в каком виде хранится полутон.

| Содержимое текстуры | `source_is_linear` | Что делается с RGB |
| --- | --- | --- |
| Кодовые значения, уже готовые к показу | `False`, по умолчанию | Переводятся в байты напрямую |
| Линейный цвет | `True` | Перед переводом в байты применяется функция sRGB |

В обоих случаях каналы сначала ограничиваются значениями от 0 до 1.
Линейное значение `c` до 0,0031308 включительно переводится в `12,92 × c`.
Выше порога используется `1,055 × c^(1/2,4) − 0,055`. После умножения
на 255 значения округляются до ближайшего целого через `np.rint`.
Альфа остаётся линейной. Дополнительного деления цвета на альфу здесь нет.

Параметр относится к **значениям, возвращённым устройством**. Вызов
не распознаёт назначение текстуры по имени ресурса. Шероховатость,
расстояние или компоненту нормали эта функция тоже сумеет записать,
но преобразование sRGB изменит числовой смысл таких данных.

## Шесть одинаковых пикселей

У прямоугольника 3 × 2 есть только цвет очистки. У зелёной составляющей
и у альфы одинаковое исходное значение 0,5. После перевода в sRGB
равенство исчезнет. Этот пример запускается в отдельном процессе
`termin_python` из Graphics или Full. В текущем каталоге он создаёт
или заменяет два файла.

```python
from pathlib import Path
from termin.geombase import LinearColor
from termin.graphics import Tgfx2Context
from termin.graphics.mcp import capture_texture_screenshot
from termin.gui_native import OffscreenGuiComposition
from termin.image import decode_rgba8_file

with OffscreenGuiComposition(
    width=3, height=2, clear_linear_color=LinearColor(0.25, 0.5, 1, 0.5),
    continuous_rendering=False, application_graphics_domain=True,
) as app:
    if not app.render_frame():
        raise RuntimeError("Кадр не готов")
    context = Tgfx2Context.from_runtime(app.graphics)
    width, height = app.latest_frame_size
    for name, linear in (("direct", False), ("encoded", True)):
        shot = capture_texture_screenshot(
            app.latest_frame_texture, context.device,
            width=width, height=height, source_is_linear=linear,
            output_path=f"{name}.png", default_dir=Path.cwd(),
            default_prefix="sample", log_prefix="Sample",
        )
        pixels = decode_rgba8_file(shot["path"]).to_numpy()
        print(name, pixels[0, 0].tolist())
    del context
```

```text
direct [64, 128, 255, 128]
encoded [137, 188, 255, 128]
```

В примере композиция владеет [устройством приложения](../render/devices.md).
Поэтому `Tgfx2Context.from_runtime` может получить к нему доступ.
Обычная изолированная [композиция](../interface/host.md) предоставляет
другой путь чтения — `app.read_frame_rgba_float()`.

## Аргументы и результат

Обе функции принимают первыми двумя аргументами источник и устройство.
У первого варианта это `surface` с методами `is_valid()`,
`framebuffer_size()` и свойством `color_tex`. У второго — `texture`.
Устройство должно владеть соответствующей текстурой.

| Именованный аргумент | Назначение |
| --- | --- |
| `width`, `height` | Для текстуры обязательны размеры в физических пикселях. У поверхности они берутся из `framebuffer_size()` |
| `output_path` | Строка с именем файла, путём к существующему каталогу или `None` |
| `default_dir` | `Path` для автоматического размещения |
| `default_prefix` | Начало автоматического имени перед датой и временем |
| `log_prefix` | Метка источника в журнале |
| `source_is_linear` | Преобразование линейного цвета в sRGB |
| `region` | Необязательные границы вырезки `(left, top, right, bottom)` в пикселях от левого верхнего угла. Правый и нижний края исключены |
| `include_image` | При `True` добавить байты готового файла в Base64. По умолчанию выключено |

Три аргумента `default_dir`, `default_prefix` и `log_prefix` обязательны
даже при явном пути. Если расширение отличается от `.png`, существующий
каталог получает автоматически названный файл внутри. В остальных
случаях расширение заменяется на `.png`. Например, новый путь
`shots/view.jpg` даст `shots/view.png`. Недостающие родительские
каталоги создаются. Автоматическое имя имеет точность до секунды.
Двум снимкам одной серии лучше дать разные явные имена.

Ответ содержит `path`, `width`, `height`, `mime_type` со значением
`image/png` и при запросе поле `base64`. Даже с `include_image=True`
сначала записывается файл. Ошибка записи прерывает операцию.

## Снимок виджета в Player {#widget}

`player.capture_widget(widget, path)` сохраняет прямоугольник последнего
отрисованного экрана в PNG и возвращает `Path`. В кадре остаются фон,
прозрачность и перекрывающие элементы. Если поверх кнопки открыто меню,
на снимок попадёт соответствующая часть меню.

Запустите пример из корня репозитория через `sdk/bin/termin_python`
в графической сессии или под Xvfb. На проекте `deferred-overdraw`
обе подписи и полный экран сняты за одну отрисовку.

```python
from pathlib import Path

from termin.player import PlayerRuntime
from termin.stdlib import sync_stdlib
from termin.ui_components import UIComponent

root = Path("test-projects/deferred-overdraw").resolve()
sync_stdlib(root)
with PlayerRuntime.controlled(root, "Scenes/Main.scene", size=(960, 540)) as player:
    player.wait_for_resources()
    player.capture("shots/display.png")
    player.capture_widget("coverage_caption", "shots/coverage.png")

    legend = player.scene.find_entity_by_name("Comparison legend")
    doc = legend.get_component(UIComponent).document
    player.capture_widget("lighting_caption", "shots/lighting.png", document=doc)
```

* После изменения сцены, раскладки или размера окна сначала вызовите
  `player.render()`, `player.capture(...)` или `player.step()` с отрисовкой.
  Сам `capture_widget` читает готовый `Display` без шага симуляции и без
  повторной отрисовки. До следующего кадра координаты остаются прежними.
* Поиск по `name` учитывает корни и всплывающие элементы документов,
  отрисованных `UIWidgetPass`. При повторении имени укажите `document=`
  с объектом `TcDocument` или передайте сам `WidgetRef` первым аргументом.
  Если виджет показан в нескольких областях, уточните `viewport=player.viewport`.
* При отрисовке сохраняются границы виджета с учётом масштаба, преобразований
  и отсечения родителями. Границы переводятся из пикселей цели рендера в
  `viewport.pixel_rect` и ограничиваются областью вывода и экраном.
  Левый и верхний края округляются вниз, правый и нижний вверх. У частично
  отсечённого виджета сохраняется оставшаяся часть без полей.
* Отсутствующее или неоднозначное имя, скрытый виджет и пустая область
  дают `ValueError`. Если на выбранном экране ещё нет отрисованных
  документов, возникает `RuntimeError`. Метод предназначен для экранного
  интерфейса. Виджеты на текстурах трёхмерных объектов он не ищет.

Для вырезки с известными координатами можно передать `region=` в
`capture_player_screenshot`. При каждом вызове с GPU читается вся текстура,
а преобразование цвета и запись PNG выполняются только для выбранной области.

## Чтение в память

Прямой вызов `device.read_texture_rgba_float(texture, out)` в Python
принимает доступный для записи непрерывный в порядке C массив
`float32` на CPU ровно из `width × height × 4` элементов. Подходит
и одномерный массив, и форма `(height, width, 4)`. Массив неподходящего
типа или порядка не заменяется временной копией. Ошибка числа элементов
даёт `ValueError`. Перестановка ширины и высоты число элементов
не меняет, так что геометрию должен проверить вызывающий код.

В C++ `IRenderDevice::read_texture_rgba_float` получает указатель на
буфер как минимум такой вместимости. Первая строка в памяти —
верхняя строка изображения. Второй раз отражать результат по вертикали
не нужно.

Устройство возвращает `false` при неудаче чтения, а обе функции
сохранения в этом случае поднимают `RuntimeError`. В частности,
в Vulkan для цветовой текстуры требуется `CopySrc`. У буфера глубины
[собственная операция чтения](graph.md). Ожидание готовности
пикселей, преобразование и кодирование PNG могут заметно сдвинуть
[начало следующего кадра](photo.md).

## Линейный HDR в OpenEXR {#exr}

Когда две яркие поверхности выглядят в PNG одинаково белыми,
сравните их в исходном буфере перед цветокоррекцией. В
[примере с Player](graph.md#player-stages) это выход `Bloom`.

```python
from termin.image import encode_exr, write_exr_file

hdr = frame.stages["hdr"]
write_exr_file("bloom.exr", hdr)        # RGBA
rgb_bytes = encode_exr(hdr[:, :, :3])  # RGB, готовый файл в памяти
```

Обе функции принимают массив NumPy `float16` или `float32` формы
`(высота, ширина, 3)` для RGB или `(высота, ширина, 4)` для RGBA.
Подходят срезы с произвольным шагом. Первая строка остаётся верхней.
В файл попадают каналы `FLOAT` с точностью 32 бита, включая исходную
альфу. Отрицательные значения и значения выше единицы сохраняются.
Экспорт не применяет цветокоррекцию, sRGB или умножение на альфу.
Для линейного результата передайте данные в линейном пространстве.

SDK пишет [одну часть OpenEXR с несжатыми строками](https://openexr.com/en/latest/OpenEXRFileLayout.html).
Каждый пиксель занимает 12 байт для RGB и 16 для RGBA без учёта
заголовков. `write_exr_file` пишет построчно и заменяет файл назначения
после успешного закрытия временного файла. Родительская папка должна
существовать. Ошибки формы и типа дают `ValueError` и `TypeError`
соответственно, ошибки записи — `OSError`.

[Функции снимка](https://github.com/mirmik/termin/blob/master/graphics/termin-graphics-mcp/termin/graphics/mcp/screenshot.py) ·
[Метод устройства в Python](https://github.com/mirmik/termin/blob/master/graphics/termin-graphics/python/bindings/tgfx2_bindings.cpp) ·
[Проверка каналов](https://github.com/mirmik/termin/blob/master/graphics/termin-graphics-mcp/tests/test_screenshot.py) ·
[Один пиксель в C++](../render/one-pixel.md)
