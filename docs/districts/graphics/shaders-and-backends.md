# Что нужно устройству от шейдера

Исходный текст программы заливки холста у Termin один и тот же
для многих устройств. Но когда мы запускаем [пример с парусами](getting-started.md),
первым нужен файл `termin-engine-canvas2d-solid.vert.spv`. Он уже
собран под Vulkan. Другому устройству может понадобиться одноимённая
стадия на GLSL, причём у Termin есть несколько вариантов GLSL.

## Четыре разных выбора

| Когда | Что выбрано | Где проверить |
| --- | --- | --- |
| При сборке SDK | Какие реализации войдут в библиотеку | Параметры [сборки](sdk.md) и `backend_is_compiled` |
| При создании устройства | Реализация для данного хоста | [`device.backend_type()`](../../render/devices.md) |
| При подготовке стадии | Какую именно программу загружать | `device.shader_artifact_target()` |
| Перед использованием возможности | Поддержку и ограничения данного приёма | [`device.capabilities()`](https://github.com/mirmik/termin/blob/master/graphics/termin-graphics/include/tgfx2/capabilities.hpp) |

У настольного OpenGL и WebGL2 может быть общий код работы с устройством.
[Цели](https://github.com/mirmik/termin/blob/master/graphics/termin-graphics/include/tgfx2/shader_artifact_target.hpp)
`OpenGL450`, `OpenGL330` и `WebGL2` при этом адресуют разные каталоги —
`shaders/opengl/`, `shaders/opengl330/` и `shaders/webgl2/`.
Если устройство явно выбрало цель в `shader_artifact_target` структуры
возможностей, именно её вернёт [метод устройства](https://github.com/mirmik/termin/blob/master/graphics/termin-graphics/include/tgfx2/i_render_device.hpp).
При `None` сработает общее соответствие по типу устройства.

С возможностями есть похожая тонкость. Поддержка сведения нескольких
отсчётов в один `supports_multisample_resolve` сама по себе не обещает,
что удастся создать цвет `RGBA16F` вместе с глубиной `D32F` по четыре
отсчёта у обоих. Для этой пары есть `supports_hdr_msaa4`. Число
одновременных цветовых вложений ограничено `max_color_attachments`.
В проверенном сеансе с Vulkan на llvmpipe устройство вернуло для
последних двух полей `false` и 8. Другое устройство под тем же
графическим API может ответить иначе.

В обоих настольных профилях OpenGL поле `supports_compute` равно
`false`. При вызове `dispatch` устройство записывает в журнал число
групп по каждой оси и выбрасывает `std::runtime_error`.

## Как проверяются интерфейсы стадий в OpenGL 3.3

Если вершинный шейдер передаёт `out vec3 v`, а фрагментный читает
`in vec4 v`, создание конвейера должно завершиться ошибкой. У некоторых
драйверов такая пара проходит и линковку, и проверку `glValidateProgram`.
В профиле `OpenGL330` при наличии `GL_ARB_separate_shader_objects`
и `GL_ARB_program_interface_query` устройство один раз проверяет
поведение линкера на такой паре.

Если драйвер пропустил ошибку, при первой линковке Termin запрашивает
у него типы активных переменных отдельных стадий и сохраняет их вместе
с шейдером. Сравнение по имени относится к переменным без явно заданных
`location`. При несовпадении в журнале есть имя переменной, имена
шейдеров и профиль. На остальных драйверах проверку выполняет сам линкер.

## Что лежит на диске

Установленная библиотека даёт программе средства для обращения к GPU.
За местоположение стадий отвечает конфигурация
[`ShaderArtifactResolver`](https://github.com/mirmik/termin/blob/master/graphics/termin-graphics/include/tgfx2/shader_artifact_resolver.hpp).
В маленьком приложении с [изолированным хостом](../../render/devices.md)
она умещается в одном вызове.

```cpp
host->configure_shader_artifacts(
    termin::ShaderArtifactResolver(argv[1], "", "", false));
```

В `argv[1]` передаётся `sdk-graphics/share/termin`. Ни пустые строки,
ни `false` не мешают загрузке готовых программ. Последний аргумент
отключает компиляцию на лету. От указанного корня к конкретной стадии
ведёт путь `shaders/vulkan/termin-engine-canvas2d-solid.vert.spv`.
Рядом с ней — `.spv.layout.json`, описание входных ресурсов.
У текстурной части того же холста вместо `solid` в имени — `texture`.
Для каждого из двух вариантов нужны вершинная и фрагментная стадии.

Если передать пустой каталог, устройство всё равно создастся.
Затем появятся сообщения `missing shader artifact` с путём к файлу
и `solid shader is unavailable` у холста. Пример завершится с кодом 1.
В этой ситуации проверка имени выходного PNG без проверки завершения
программы легко выдаст за результат вчерашнюю картинку.

При разработке собственных [программ и фаз](../../render/shaders.md)
понадобятся [компилятор и целевые профили](../../render/artifacts.md).
`termin_shaderc` можно вызвать отдельно. В приложении с собственным
`GraphicsHost` функция [`configure_default_standalone_shader_runtime`](https://github.com/mirmik/termin/blob/master/graphics/termin-graphics/include/tgfx2/standalone_shader_runtime.hpp)
находит инструменты и выбирает доступный для записи каталог.
Для Slang нужен также `slangc`. Права на запись в саму установку
для этого не требуются. У [публичного колеса Python](../../embedding/graphics.md)
есть собственная раскладка готовых стадий.

## Что переживёт смену каталога

У каждого устройства свои дескрипторы шейдеров и своя ревизия
конфигурации. Это легко проверить ещё без отрисовки.

```cpp
termin::ShaderArtifactResolver resolver("Pier", "", "", false);
std::cout << resolver.revision() << ' ';
resolver.set_artifact_root("Pier");
std::cout << resolver.revision() << ' ';
resolver.set_artifact_root("West");
std::cout << resolver.revision() << ' ';
resolver.configure("West", "", "", false);
std::cout << resolver.revision() << '\n';
```

В текущей реализации результат — `1 1 2 3`. Повторная установка
одного и того же свойства сохраняет ревизию. `configure` заменяет
конфигурацию целиком, включая возможную функцию чтения. Даже при
тех же строках это новая ревизия.

Для ресурсов `tc_shader` при следующем обращении через
[`tc_shader_ensure_tgfx2` и `tc_shader_resolve_tgfx2`](https://github.com/mirmik/termin/blob/master/graphics/termin-graphics/src/tgfx2/tc_shader_bridge.cpp)
проверяется пригодность сохранённых дескрипторов. Зависимые конвейеры
при замене старых программ тоже теряют силу. Сама по себе проверка
дескриптора на ненулевое значение такой гарантии не даёт.

Отдельно запоминается [неудача компиляции](https://github.com/mirmik/termin/blob/master/graphics/termin-graphics/docs/shader-artifact-runtime.md).
Готовый подходящий файл проверяется и после неё. При неизменных
входах запускать один и тот же компилятор в каждом кадре библиотека
не станет. Если поменялся только внешний `slangc`, для явной попытки
есть `clear_failed_compilations()`. У копии конфигурации история
отказов изначально пуста.

[Плеер и поставляемые приложения](../../engine/package.md) получают
конфигурацию при чтении пакета и затем применяют её к своему исполнителю.
Указание пути в маленьком опыте выше выполняет ту же роль в приложении,
где пакета игры вообще нет.
