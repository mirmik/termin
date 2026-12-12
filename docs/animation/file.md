# Файл анимации .tanim

В сохранённой сцене от движения створки остаются имя `Slide`, UUID
и признак ссылки. По ним можно найти существующий [клип](clip.md).
Восстановить положения створки по этим трём полям нельзя. Для этого
служит исходная модель или отдельный файл `.tanim`.

## Документ версии 1

Весь клип с тремя положениями одной створки помещается в такой JSON.

```json
{
  "format": "termin.animation",
  "version": 1,
  "name": "Slide",
  "uuid": "gate-slide",
  "tps": 12,
  "loop": true,
  "tracks": [
    {
      "target_node_index": 2,
      "path": "translation",
      "interpolation": "linear",
      "components": 3,
      "times": [0, 12, 24],
      "values": [0, 0, 0, 3, 0, 0, 4, 0, 0]
    }
  ]
}
```

В документе UTF-8 обязательны `format`, `version`, `uuid`, `name`,
`tps`, `loop` и **ровно один** из двух массивов, `tracks` или `channels`.
Пустой клип записывается с `"tracks": []`. Поле длительности вычисляется
из ключей при чтении. Лишнее поле, повторяющийся ключ JSON или другая
версия приводят к отказу. Старый файл только с `type`, `uuid` и `name`
нужно получить заново из источника с ключами.

* `format` равен `"termin.animation"`, `version` — целое число 1.
  Строки не содержат нулевого символа. Непустой `uuid` занимает до
  63 байт в UTF-8.
* `loop` — логическое значение JSON. `tps` — конечное положительное
  число. Времена в файле записаны в единицах этой шкалы.
* В каждой дорожке обязательны все шесть полей из примера.
  `target_node_index` помещается в неотрицательную часть `int32`.
  `times` содержит хотя бы один момент. Для `step` и `linear` длина
  `values` равна `len(times) × components`, для `cubic_spline` втрое
  больше. Смысл компонент зависит от [свойства узла](clip.md).
* У каждого именного канала есть `target_name` длиной до 63 байт UTF-8
  и массивы `translation_keys`, `rotation_keys`, `scale_keys`, даже если
  некоторые из них пусты. Образцы записей по порядку —
  `[12, [3, 0, 0]]`, `[12, [0, 0, 0, 1]]` и `[12, 1.25]`.

## Идентичность при чтении

В отдельной программе, где `gate.tanim` содержит приведённый документ,
можно получить два независимых ресурса из одних данных.

```python
from termin.animation import load_animation_clip, save_animation_clip

gate = load_animation_clip("gate.tanim")
copy = load_animation_clip("gate.tanim", uuid_hint="test-gate")
copy.set_tps(24)
print(gate.uuid, gate.duration, copy.uuid, copy.duration)
save_animation_clip(copy, "faster.tanim")
```

Результат — `gate-slide 2.0 test-gate 1.0`. При заданном `uuid_hint`
идентичность определяет вызывающий. UUID внутри файла всё равно проходит
проверку. Без `uuid_hint` второй вызов опубликовал бы данные под тем же
UUID, и изменение частоты стало бы видно через обе ссылки.

При [импорте в проект](../assets/import.md) владельцем идентичности
становится ресурс `animation_clip`. Для него используется политика
`GENERATE_SIDECAR`. Если `.meta` ещё нет, менеджер создаёт файл
с идентификатором. Затем `AnimationClipAsset` передаёт этот идентификатор
в `parse_animation_content` как `uuid_hint`. Поэтому UUID отдельной копии
клипа, прочитанной напрямую, вполне может отличаться от UUID в проекте.
Ключи `.tanim` при начальном обнаружении файла ещё не нужны.

## Ошибка на чтении и на записи

`load_animation_clip` записывает причину в журнал и при отказе выдаёт
`ValueError` с путём к файлу. До публикации проверяются и структура
документа, и геометрические данные. Если в реестре уже есть рабочая
версия, некорректная замена оставляет её на месте.

`save_animation_clip(clip, path)` сначала запрашивает полное содержимое
лениво загружаемого клипа. Затем кодирует JSON и пишет временный файл
рядом с конечным. Только после этого происходит `os.replace`. При ошибке
загрузки или кодирования прежний файл остаётся цел.

[Чтение и запись](https://github.com/mirmik/termin/blob/master/graphics/termin-animation/python/termin/animation/clip_io.py) ·
[Импортёр проекта](https://github.com/mirmik/termin/blob/master/engine/termin-default-assets/python/termin/default_assets/animation/asset_plugin.py) ·
[Загрузка содержимого](https://github.com/mirmik/termin/blob/master/engine/termin-default-assets/python/termin/default_assets/animation/asset.py) ·
[Тесты формата](https://github.com/mirmik/termin/blob/master/graphics/termin-animation/tests/test_animation_clip_io.py)
