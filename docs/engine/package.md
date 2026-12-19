# Загрузка пакета из C++

Из одного пакета можно извлечь список комнат, составить по ним карту
и закончить работу, так и не запустив игру. К моменту возврата из
`RuntimePackageLoader::load` в памяти уже находятся **все сцены
пакета** вместе с сущностями и компонентами. У каждой есть ключ.
Какая из них станет основной, на каком экране появится и начнут ли
в ней идти часы, решает приложение.

`termin_runtime` работает с [результатом сборки](https://mirmik.github.io/termin/termin-app/project-build-manifest/).
Для [проекта с файлами редактора](https://mirmik.github.io/termin/termin-app/source-player/) существуют
другие способы запуска. Библиотека не ищет `.terminproj`, не импортирует
модели и не следит за их изменениями.

## Что получается при загрузке

В настольной поставке путь заканчивается каталогом `package`, в котором
лежит `manifest.json`. Внешний `app.json` этому вызову не нужен.

```cpp
auto package = termin::runtime::load_runtime_package(argv[1]);
if (package.ok) {
    for (const auto& item : package.scenes) {
        std::cout << (item.identity == package.entry_scene_identity ? "* " : "  ")
                  << item.identity << "  " << item.scene.entity_count() << '\n';
    }
    auto lamp = package.scene.find_entity_by_name("Beacon5");
    std::cout << "Beacon5: " << (lamp.valid() ? "present" : "absent") << '\n';
} else {
    std::cerr << package.message << '\n';
}
```

На [пристани](https://mirmik.github.io/termin/termin-app/inventory/) программа нашла 45 сущностей,
включая фонарь. У [двух комнат](world.md) другой ответ.

```text
* Scenes/Alpha.scene  8
  Scenes/Beta.scene  8
Beacon5: absent
```

Звёздочка означает `entry_scene` из манифеста. Вторая сцена тоже живая.
Обращение `package.find_scene("Scenes/Beta.scene")` возвращает ссылку
на ту же сцену, что стоит во второй строке. По ключу `"Beta"` или
`"scenes/Scenes/Beta.scene.json"` в этом пакете придёт пустая ссылка.
Проверка у неё называется `valid()`.

[Вся программа](harbor/main.cpp) и [CMakeLists.txt](harbor/CMakeLists.txt)
образуют самостоятельный проект C++20. Для `CMAKE_PREFIX_PATH` нужен
корень установки Termin. Подключаемая цель —
`termin_runtime::termin_runtime`. У [второго примера](postcard.md)
есть собственный экран и готовый пакет в одном файле.

## Контракт вызова

В [заголовке](https://github.com/mirmik/termin/blob/master/engine/termin-runtime/include/termin/runtime/runtime_package.hpp)
интерфейс находится в `termin::runtime`. У `RuntimePackageLoader` две
перегрузки `load`. Одна принимает строку с каталогом, другая —
`std::shared_ptr<RuntimePackageReader>`. У обеих второй аргумент
`const RuntimePackageLoadOptions&` можно опустить. Свободная функция
`load_runtime_package` повторяет вариант с каталогом.

До выбора графического устройства хост может вызвать
`RuntimePackageLoader::compatible_backends(*reader, "web", "wasm32", {"webgpu", "webgl2"})`.
Этот вызов читает только манифест и возвращает совместимые варианты
в порядке предпочтения хоста. Без `target_requirements` сохраняется
весь список. Некорректные требования, чужая платформа или отсутствие
общего бэкенда приводят к исключению. [Браузерный плеер](../platform/web-package.md#проверка-цели-пакета)
выполняет эту проверку до `load`.

| Поле `RuntimePackageLoadResult` | Значение |
| --- | --- |
| `ok`, `message` | Успех и сообщение. При отказе сначала смотрят сюда и в журнал |
| `entry_scene_identity`, `scene` | Ключ входа и короткий путь к одной из уже загруженных сцен |
| `scenes` | Записи `RuntimePackageScene` в порядке манифеста. В каждой — `identity`, `package_path` и `scene` типа `TcSceneRef` |
| `layer_names`, `flag_names` | Две таблицы по 64 строки для [классификации сущностей](https://mirmik.github.io/termin/termin-app/classification/) |
| `world_controller` | Необязательная пара `module` и `type` для создания контроллера мира |
| `resources` | Общий владелец загруженных ресурсов и читающего их объекта |
| `shader_runtime` | Пути и, для пакета в памяти, [источник данных для рендера](reader.md) |

Противоречие ключей останавливает загрузку. Ключ и путь должны
быть непустыми и уникальными каждый в своей колонке. Ключ входа
должен встретиться в таблице. Число сцен в ней положительно.
Для `world_controller` отсутствие выбора задаётся явным `null`.
Если задан объект, нужны ровно два поля с непустыми строками
без пробелов по краям.

## Что должно существовать до чтения сцены

Загрузчик вызывает `termin::bootstrap::bootstrap_runtime`. Профиль
задаётся в `options.bootstrap_profile`. В обычной настольной сборке
и `Full` (по умолчанию), и `Render` идут по ветке с регистрацией
встроенных компонентов, проходов и расширений. У специальной сборки
для рендера [свой состав регистраций](https://github.com/mirmik/termin/blob/master/engine/termin-bootstrap/src/bootstrap_render.cpp).
Выбор `Full` не добавит в неё отсутствующие библиотеки.

`Minimal` ограничивает и содержимое. Список ресурсов должен быть
пуст, у сцены не должно быть сохранённых расширений. Загрузчик
обходит и вложенные сущности. Неизвестный реестру тип компонента
прерывает чтение. [Сборка только с ядром](https://github.com/mirmik/termin/blob/master/engine/termin-runtime/src/runtime_package_minimal.cpp)
требует явного `options.bootstrap_profile = termin::bootstrap::RuntimeBootstrapProfile::Minimal`.
В прикладном коде важно различать выбор профиля
и очистку реестра. Повторный запуск инициализации в том же процессе
не убирает ранее зарегистрированные типы.

Даже в `Full` регистрация типа расширения и его присутствие на сцене —
две разные вещи. В `options.scene_extensions` приложение передаёт
идентификаторы [служб сцены](https://mirmik.github.io/termin/termin-scene/extensions/), которые
обязаны существовать **к моменту чтения компонентов**. Если хост
составляет этот список по реестру, сам реестр понадобится ему раньше
входа в `load`.

```cpp
termin::bootstrap::bootstrap_runtime();
termin::runtime::RuntimePackageLoadOptions options;
options.scene_extensions = termin::default_scene_extension_ids();
```

Эта последовательность используется в [программе с камерой](postcard.md).
Сбой присоединения обязательного расширения прерывает загрузку.
Подготовка выполняется для каждой сцены.

### Две комнаты без путешественника

В пакете с комнатами есть пользовательский `PortalWalker`. В маленькой
программе выше нет кода модуля `scene_cycle`. Оба раза загрузчик сцены
оставил в журнале `Unknown component type: PortalWalker (creating placeholder)`.
Обе сцены открылись, `package.ok` равен `true`.

[Заместитель компонента](https://mirmik.github.io/termin/termin-scene/unknown/) занимает своё место
на сущности. Ходить между комнатами он не умеет. Значения `scene_cycle`
и `PortalWalkDirector` в `world_controller` тоже остаются просто
именами. Для игры хост подготавливает нужные типы **до** чтения сцен,
а затем создаёт контроллер и связывает сцены с [сеансом](world.md).
Часть этой работы выполняет [настольный плеер](https://mirmik.github.io/termin/termin-app/app-run/).
В [примере со створкой ворот](../districts/engine/registry.md) программа
на C++ сохраняет неизвестный ей компонент, а программа на Python
открывает этот же файл и приводит створку в движение.

## Порядок восстановления ресурсов

У манифеста версии 4 есть общий список `resources`. Загрузчик проходит
его несколько раз. Сначала находят свои места поставщики данных, затем
объекты, которые будут на них ссылаться.

| Очередь | Типы в порядке чтения |
| --- | --- |
| Программы | `shader`, `shader_program` |
| Геометрия и изображения | `mesh`, `texture` |
| Звук | `audio_clip` |
| Анимация персонажей | `skeleton`, `animation_clip` |
| Навигация Detour | `navmesh` |
| Спрайты и карты | `sprite_asset`, `sprite_animation_clip`, `tile_set_asset`, `tile_map_asset` |
| Поверхности и проходы | `material`, [`pipeline`](../render/packet.md) |
| Данные сцены и интерфейса | `foliage_data`, `ui_document` |

Внутри одного типа сохраняется порядок списка. Поддержка конкретного
типа зависит и от состава библиотеки. Например, у сборки только для
рендера нет загрузки растительности. Неизвестный тип ресурса в обычной
сборке даёт ошибку `unsupported resource type`. Для него механизма
заместителей нет.

В настольной сборке загрузчик регистрирует `audio_clip` по UUID
с путём к файлу внутри каталога пакета. Звуковой движок декодирует
клип при первом воспроизведении или запросе звуковых данных.
Для клипов нужен файловый путь. Загрузка звука из контейнера в памяти
и в профиле только для рендера не поддерживается.

В полном профиле сборщик находит клипы по `AnimationPlayer.clips`
и скелеты по `SkeletonController.skeleton`. Он сопоставляет UUID
с разделами `resources.animations` и `resources.skeletons` в `.glb.meta`,
даже если сцена не использует меш этой модели. Для импорта через
`cgltf` сборщик применяет настройки масштаба и осей модели и сохраняет
дорожки и кости в отдельных двоичных файлах. Одинаковые имена клипов
у разных персонажей допустимы. Отсутствие источника по UUID даёт
ошибку экспорта.

Нативный загрузчик читает эти файлы из каталога или контейнера пакета
и регистрирует ресурсы до создания сцен. Порядок костей, матрицы
обратной привязки и индексы узлов сохраняются. Для сопоставления
дорожек с сущностями в сцене нужны исходные `AnimationPlayer.node_targets`
и `SkeletonController.bone_entities`. Исходные GLB во время игры не нужны.

Сборщик находит запечённые сетки по полю `navmesh` компонентов
`NavMeshKeeperComponent` и `DetourPathfindingWorldComponent`.
Для каждого UUID из `.navmesh.meta` он проверяет и копирует один файл
в `navmeshes/<uuid>.navmesh`. Поддерживаются файлы `termin.detour_navmesh`
с одним тайлом в координатах `recast_y_up`. Версия 2 содержит данные Detour,
версия 3 дополнительно хранит граф поверхности. Отсутствующий или повреждённый
файл вызывает ошибку экспорта.

Загрузчик с поддержкой навигации регистрирует сетки из каталога или контейнера
до создания сцен. Сетка остаётся доступной всем сценам пакета до освобождения
его ресурсов. Если UUID уже занят, загрузка завершается с ошибкой и сохраняет
прежнюю регистрацию.

## Когда можно освободить пакет

У `RuntimePackageLoadResult` явная операция `destroy()`. Сначала
хост завершает сеанс и освобождает объекты исполнения, включая
экземпляры конвейеров, которые ещё используют ресурсы. Затем
`destroy()` уничтожает каждую сохранившуюся сцену, очищает список
`scenes`, сбрасывает `scene` и выбор контроллера, очищает
таблицы имён и отпускает `resources`. `ok` становится `false`.

```cpp
const int status = package.ok ? 0 : 1;
package.destroy();
termin::bootstrap::shutdown_runtime();
return status;
```

В этой короткой программе единственный пакет и единственный пользователь
среды. Если они общие, `shutdown_runtime()` относится к концу работы
всего хоста. Копия `TcSceneRef` не продлевает жизнь сцены. Копирование
результата загрузки также не создаёт независимых экземпляров сцен.

У результата остаются `message`, `entry_scene_identity` и настройки
шейдеров. При чтении из памяти в них может оставаться ссылка на весь
контейнер. Для полного освобождения памяти нужно отпустить и сам
результат, и ссылки, переданные в функции чтения шейдеров.

При исключении во время разбора сцен загрузчик убирает уже созданные
экземпляры и возвращает ошибку. На раннем отказе в результате могут
остаться разобранные поля манифеста. Принимать решение о запуске
следует по `ok`. Исключения при самостоятельном [открытии контейнера](reader.md)
происходят ещё до вызова `load`.

[Загрузка](https://github.com/mirmik/termin/blob/master/engine/termin-runtime/src/runtime_package.cpp) ·
[Условия манифеста](https://github.com/mirmik/termin/blob/master/engine/termin-runtime/src/runtime_package_manifest.hpp) ·
[Восстановление ресурсов](https://github.com/mirmik/termin/blob/master/engine/termin-runtime/src/runtime_package_resources.cpp) ·
[Настольная инициализация](https://github.com/mirmik/termin/blob/master/engine/termin-bootstrap/src/bootstrap_core.cpp) ·
[Проверки загрузчика](https://github.com/mirmik/termin/blob/master/engine/termin-runtime/tests/test_runtime_package_loader.cpp)
