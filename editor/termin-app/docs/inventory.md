# Откуда на пристани ещё пятнадцать ресурсов

В [порту](orientation-cube.md) сорок три детали. Краска десяти цветов,
стёкла рубки, огонь под красным козырьком и шесть свай, две из
которых с этого берега совсем не видны. На всё это сборщик
выдал пять ресурсов. Спустя минуту тот же сборщик выдал двадцать.
Содержимое сцены в двух приложениях совпадает до последнего байта.

[![Маяк и катер с юго-востока. У всех деталей один меш и один материал.](compass/top-south-east.png)](orientation-cube.md)

## Первые пять

Свая `Post-1_0` — куб размером `0,15 × 0,16 × 0,99`. Настил тоже куб,
только лежит плашмя. У каждого из сорока трёх `MeshComponent` есть
ссылка на `Cube` с одним и тем же UUID. Разные размеры хранятся
в [преобразованиях сущностей](https://mirmik.github.io/termin/termin-scene/transforms/). Файл с
вершинами нужен один.

С краской получилось ещё экономнее. Все сорок три `MeshRenderer`
ссылаются на `NormalizedPBR`. У каждого есть собственное
[переопределение параметров материала](https://mirmik.github.io/termin/render/materials/). Для
цвета важна одна четвёрка чисел в данных компонента.

```text
_overridden_material_data.phases_uniforms[0].u_color
```

В этих полях у пятнадцати деталей записано `[0.92, 0.8, 0.58, 1]`.
Ещё у двенадцати — `[0.075, 0.127, 0.2, 1]`. Всего разных четвёрок
десять. Каждая осталась внутри файла сцены.

Остальные три ресурса видны из описания материала. Его программа
`CookTorrancePBRSubsurface` содержит две фазы, `shadow` и `opaque`.
У каждой свой шейдер. Получается один меш, один материал, одна
программа и два шейдера.

## Что изменилось между сборками

В первый раз в свежем проекте лежали [`Scenes/Port.scene`](compass/Port.scene),
[профиль `linux-dev`](launch/build_profiles.json) и оставшаяся от
`termin init` стартовая сцена. Профиль выбирает только порт.
Стандартную геометрию и материал сборщик мог взять из SDK.

Между двумя вызовами `termin build linux-dev` была выполнена
`termin stdlib`. Появилась местная копия стандартной библиотеки.
Для первой сборки хватало одной ссылки на материал. Для второй
сработало ещё и правило «собрать материалы проекта». В их число
вошли все шесть стандартных материалов.

У производных сцен [правило сбора материалов](project-build-manifest.md#материал-без-единой-ссылки)
учитывает замены и подавления. В этом примере порт сохранён полной сценой.

| Материал | Программа | Фазы программы |
| --- | --- | --- |
| **NormalizedPBR** | CookTorrancePBRSubsurface | shadow, opaque |
| CookTorrancePBRSubsurface | CookTorrancePBRSubsurface | shadow, opaque |
| CookTorrancePBR | CookTorrancePBR | shadow, opaque |
| BlinnPhong | BlinnPhong | opaque, shadow |
| SlangNormalColor | SlangNormalColor | opaque |
| SlangTexturedNormal | SlangTexturedNormal | opaque |

Первые два материала пользуются одной программой. Поэтому у пяти
дополнительных материалов оказалось лишь четыре новые программы
и шесть новых шейдеров. Так и набралось пятнадцать записей.

## Две описи

Ссылки в шапке таблицы ведут к подлинным манифестам обеих сборок.
В последней строке посчитана сумма длин всех файлов в `package/`.
На диске они могут занимать больше места.

| Что считаем | [До синхронизации](launch/manifest-port.json) | [После](launch/manifest-stdlib.json) |
| --- | ---: | ---: |
| Меши | 1 | 1 |
| Материалы | 1 | 6 |
| Программы | 1 | 5 |
| Шейдеры в списке ресурсов | 2 | 8 |
| **Всего в `resources`** | **5** | **20** |
| Варианты для конвейера `Default` | 3 | 3 |
| Встроенные шейдеры в `builtin_shader_contract` | 21 | 21 |
| Файлы SPIR-V | 39 | 49 |
| Все файлы в `package/` | 132 | 179 |
| Размер в байтах | 346 376 | 452 138 |

В этом опыте на Linux для Vulkan добавилось 47 файлов. Из тех,
что лежали в обоих каталогах, изменился только `manifest.json`.
Код плеера, его библиотеки и 55 дистрибутивов Python находятся
за границами этой таблицы.

Есть и обратный вывод. Расхождение в числе ресурсов ещё не доказывает,
что на экране что-то изменилось. А если перекрасить борт катера
через `u_color`, снимок изменится при прежнем списке ресурсов.

[`inventory.py`](launch/inventory.py) считает строки манифеста на
обычном Python. Ему можно передать два скачанных файла. Если вместо
файла указать папку `package`, добавится подсчёт файлов и байтов.

```bash
python3 inventory.py manifest-port.json manifest-stdlib.json
```

[Поиск материалов](https://github.com/mirmik/termin/blob/master/editor/termin-project-build/python/termin/project_build/runtime_package/scene_refs.py) ·
[Стандартные ресурсы](https://github.com/mirmik/termin/blob/master/editor/termin-project-build/python/termin/project_build/runtime_package/standard_resources.py) ·
[Экспорт шейдеров](https://github.com/mirmik/termin/blob/master/editor/termin-project-build/python/termin/project_build/runtime_package/shaders.py) ·
[Состав пакета](project-build-manifest.md)
