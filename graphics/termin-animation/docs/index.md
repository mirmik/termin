# termin-animation

Библиотека хранит [клипы и дорожки](../../../docs/animation/clip.md).
В ней можно импортировать анимацию, вычислить позу в заданный момент,
[сохранить и прочитать .tanim](../../../docs/animation/file.md) без сцены.
За движение сущностей отвечает отдельный
[компонент](../../../engine/termin-components/termin-components-animation/docs/index.md).

## Данные и владение

В C [tc_animation](../include/resources/tc_animation.h) владеет либо
массивом дорожек `tracks`, либо именными каналами `channels`.
Публикация через [реестр](../src/tc_animation_registry.c) проверяет
полное описание и копирует данные. `tc_animation_publish_tracks` и
`tc_animation_publish_channels` устанавливают сразу содержимое и свойства
ресурса. Уже объявленная лениво запись с тем же UUID сохраняет дескриптор.

В C++ [TcAnimationClip](../include/termin/animation/tc_animation_handle.hpp)
удерживает ссылку на запись. Перед вызовом, который может загрузить
или заменить ресурс, сохраняют дескриптор. Затем запись нужно разрешить
повторно. При зависимости от конкретного набора ключей сверяют также
`header.version`. Даже вывод предупреждения может вызвать пользовательский
обработчик, который изменит реестр.

Вызовы `clip.set_tps(24.0)` и `clip.set_loop(False)` сначала загружают
объявленный клип. Изменение сразу видно другим владельцам. При отказе
загрузчика Python получает `RuntimeError`. Загрузчик задаёт оба параметра
вместе с данными через `publish_tracks` или `publish_channels`, чтобы
избежать повторного запроса того же клипа.

## Интерфейс дорожки

При импорте `tc_animation_track_desc` получает плоский массив значений.
В хранилище `path` и `interpolation` определяют, какое поле объединения
активно. Для положения, масштаба и поворота с интерполяцией `linear`
или `step` это массив `tc_vec3` либо `tc_quat`.
В кубическом ключе поворота две производные хранятся как `tc_vec4`,
нормируется только значение поворота. Кривые `cubic_spline`
сохраняются, но их выборка пока возвращает ошибку.

У дорожки `weights` каждый ключ хранит по одному весу на морф.
Для выборки `linear` и `step` функция `tc_animation_track_sample_weights`
принимает время в единицах шкалы клипа и выходной массив из
`track.values.weights.component_count` чисел `float`. Веса могут быть
отрицательными или больше единицы. В Python `clip.sample_track`
возвращает для этой дорожки список весов в порядке морфов меша.

Для преобразований `tc_animation_track_sample` принимает время в единицах шкалы клипа
и заполняет `tc_animation_track_sample_result`. По `path` читают
нужное поле `value`. `tc_animation_sample` работает с именными каналами,
принимает секунды и сам учитывает повтор. На границе Python
[`clip.sample_track` и `clip.sample`](../cpp/bindings/animation_module.cpp)
оба принимают секунды.

[Проверки интерполяции](../tests/test_tc_animation_sampling.cpp) ·
[Замена дорожек](../tests/test_animation_bulk_tracks.py) ·
[Обмен файлами](../tests/test_animation_clip_io.py) ·
[Шкала времени](../../../docs/animation/sampling.md)
