# Фонарь и балкон

В квартале стоят три дома, дерево `tree-west` и фонарь `lamp-east`.
Генератор строит весь квартал в `Scenes/City.generated.scene`.
Производная `Scenes/City.scene` хранит позицию фонаря у стыка мятного
и жёлтого домов и балкон с цветочным ящиком у мятного дома.
В `Scenes/CityNight.scene` дерево скрыто, светят фонарь и витрины.
От города отходят ещё две цепочки для проверки подавления и переноса.

## Что открыть

[Пошаговая проверка на копии проекта](../../docs/scene-generation.md#city-workflow)
включает команды запуска, перегенерацию, запекание света, проверку
в Player и перенос приложения на Linux. [Формат производной сцены](../../docs/assets/derived-scenes.md)
объясняет, что хранит каждый файл.

| Сцены в `Scenes/` | Опыт |
| --- | --- |
| `City.generated.scene` → `City.scene` | [Сдвинуть фонарь и изменить базу](../../docs/scene-generation.md#derived-scene) или [вернуть балкон после удаления дома](../../docs/scene-generation.md#неприменённые-правки) |
| `City.scene` → `CityNight.scene` | [Обновить общий префаб двух витрин](../../docs/scene-generation.md#city-workflow) |
| `City.scene` → `Autumn.scene` → `Winter.scene` → `Spring.scene` | [Проверить, как вернётся скрытое дерево](../../docs/scene-generation.md#проверка-сохранённых-слоёв) |
| `City.scene` → `Courtyard.scene` → `Festival.scene` | [Вынести фонарь из скрытого дома](../../docs/scene-generation.md#родитель-и-порядок-в-производном-файле) |

[`generate_city.py`](generate_city.py) заменяет только `Scenes/City.generated.scene`.
Запуск без параметров возвращает исходную расстановку. Правки в остальных
файлах и в префабе при этом сохраняются.
