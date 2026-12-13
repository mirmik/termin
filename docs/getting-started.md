# Первые шаги

Вместе с Termin поставляется небольшая арена с двумя наклонными
площадками. Три шара и три ящика висят над полом. В игре они упадут на скаты,
отскочат и столкнутся друг с другом. Произойдёт это в полной тишине.
В сцене есть [физика](physics/scene.md), а [источника звука](audio/source.md)
нет.

Для работы с проектами нужен полный [SDK](embedding/profiles.md).
Если редактор уже установлен, можно сразу [открыть пример](#2-посмотрите-готовый-проект)
или [создать свой проект](#3-создайте-проект).

## 1. Соберите SDK

В корне репозитория рядом с `Taskfile.yml` на Linux и Windows
выполняется одна команда.

```bash
task build
```

Понадобятся **Go Task 3**, Git, CMake, компиляторы C и C++ с поддержкой
C++20 и Python 3 для запуска сборки. [Системные библиотеки и средства
разработки](building/tools.md) зависят от ОС. Для первой сборки нужен
доступ к сети. Сборщик готовит собственный Python для редактора,
компилятор шейдеров и пакеты SDK.

Результат находится в `sdk/`. Проверить его можно прямо на месте.

```bash
./sdk/bin/termin python --termin-info
```

Поле `sdk_root` показывает, откуда запущен SDK. В PowerShell путь
к программе записывается как `.\sdk\bin\termin.exe`. Если сборка
закончилась раньше, чем появилась команда `termin`, найдите в журнале
первую ошибку и сверьтесь с [этапами сборки](build-system.md).

## 2. Посмотрите готовый проект

В [каталоге примера](https://github.com/mirmik/termin/tree/master/test-projects/desktop-physics-showcase)
лежат [файл проекта](https://github.com/mirmik/termin/blob/master/test-projects/desktop-physics-showcase/DesktopPhysicsShowcase.terminproj)
и [стартовая сцена](https://github.com/mirmik/termin/blob/master/test-projects/desktop-physics-showcase/Scenes/Main.scene).
Из корня репозитория его можно сразу открыть в редакторе.

```bash
./sdk/bin/termin_editor test-projects/desktop-physics-showcase/DesktopPhysicsShowcase.terminproj
```

Вкладка **Editor** показывает арену со стороны. Нажмите **Play**
или **F5**. На вкладке **Main** видны события глазами игровой камеры.
Через секунду здесь уже есть на что посмотреть. **Pause** позволяет
задержать этот момент, **Resume** — продолжить игру, **Stop** или
повторное нажатие **F5** — вернуться к работе над сценой.

<div class="termin-plates" data-start="1" data-label="Одна арена до игры, в игре и после неё" markdown="1">

<figure data-label="Editor" markdown="1">

![На рабочем виде шары и ящики висят высоко над ареной. Вокруг тел видны зелёные контуры коллайдеров.](getting-started/editor.png)

<figcaption markdown="span">Вид из редактора. Центр верхнего шара `Falling Ball C` на высоте 10 м. Чтобы рассмотреть изображение, [откройте снимок](getting-started/editor.png).</figcaption>
</figure>

<figure data-label="Игра на паузе" markdown="1">

![Игровая камера смотрит между двумя скатами. Два шара и три ящика уже у пола, третий шар ещё в воздухе.](getting-started/pause.png)

<figcaption markdown="span">Вкладка Main. В момент [этого снимка](getting-started/pause.png) центры трёх шаров на высоте 1,30 м, 1,27 м и 2,67 м.</figcaption>
</figure>

<figure data-label="После Stop" markdown="1">

![На вкладке Main видны неподвижные скаты и угол красного ящика у верхней кромки кадра.](getting-started/stop.png)

<figcaption markdown="span">Та же [игровая камера](getting-started/stop.png) после остановки. Шары снова на высоте 6, 8 и 10 м. В этот кадр они уже не попадают.</figcaption>
</figure>

</div>

Почему всё вернулось на место? Для [Play](https://mirmik.github.io/termin/termin-app/play/) редактор
создал копию сцены. Падали тела в этой копии. Остановка возвращает
исходный документ со всеми правками, даже если перед игрой их ещё
не успели сохранить.

## 3. Создайте проект

В окне выбора проектов есть команда **New Project**. В Linux окно
открывается из репозитория командой `task run`, в Windows —
`.\sdk\bin\termin_launcher.exe`. Другой способ — создать проект
прямо в текущем каталоге командой `termin init`.

Чтобы вызывать `termin` из разных каталогов, добавьте `sdk/bin`
в [путь поиска](building/installation.md) этой оболочки. В Bash
из корня репозитория это делается так.

```bash
export PATH="$PWD/sdk/bin:$PATH"
```

Так выглядит та же операция в PowerShell.

```powershell
$env:Path = "$(Resolve-Path .\sdk\bin)$([IO.Path]::PathSeparator)$env:Path"
```

Удобнее всего для первого проекта взять новый каталог **вне**
`sdk/`. Это позволит обновлять установку, не задевая сцены.
В Bash можно выполнить следующие команды.

```bash
mkdir MyTerminProject
cd MyTerminProject
termin init
termin editor .
```

Без `--name` имя берётся из названия каталога. Появятся
[шесть файлов](https://mirmik.github.io/termin/termin-app/concepts/), в том числе
`MyTerminProject.terminproj`, `scene.scene` и настройки в
`project_settings/`. Если в каталоге уже есть `*.terminproj`,
`scene.scene` или `project_settings`, `termin init` завершится
с кодом 2. Чтобы открыть имеющийся проект, достаточно `termin editor .`.

## 4. Осмотритесь в редакторе

В [дереве сцены](https://mirmik.github.io/termin/termin-app/history/) слева выберите `Cube`.
Справа в **Inspector** появится его **Position**. Третья координата
равна 0,5. Если поднять её до 1,5, куб повиснет в воздухе. У куба
есть меш и компонент отрисовки. [Тела](physics/body.md), которое
могло бы упасть, у него пока нет.

**File → Save Scene** или **Ctrl+S** запишет правку в `scene.scene`.
Теперь проверить положение можно из того же каталога, не открывая
второе окно редактора.

```bash
termin inspect scene.scene --search Cube
termin validate scene.scene
```

В ответе [`inspect`](https://mirmik.github.io/termin/termin-app/inspect/) найдите `pose.position`.
Второй запрос [проверит типы и ссылки](https://mirmik.github.io/termin/termin-app/validation/)
по каталогу проекта. Для стартовой сцены список `diagnostics` пуст.
Разницу между положением в файле, открытом документе и игре видно
на [трёх снимках этого куба](https://mirmik.github.io/termin/termin-app/cube/).

## 5. Запускайте проект из командной строки

Плеер может открыть файл сцены без редактора. При запуске из корня
созданного проекта первая команда покажет `Entry scene: scene.scene`,
вторая откроет окно игры.

```bash
termin play --dry-run
termin play
```

В отличие от кнопки **Play**, [плеер](https://mirmik.github.io/termin/termin-app/source-player/)
работает с сохранённой версией. Закрыть его окно, в том числе в
полноэкранном режиме, можно сочетанием **Ctrl+Shift+F12**.

| Что ещё можно проверить | Команда |
| --- | --- |
| [Как выбирается файл](https://mirmik.github.io/termin/termin-app/scene-paths/) при явном указании сцены | `termin play scene.scene --dry-run` |
| [Какие мониторы](https://mirmik.github.io/termin/termin-app/monitor/) видит плеер | `termin play --list-monitors` |
| Два шага [без окна и графики](engine/headless.md) | `termin play --headless --frames 2` |
| [Вид со стороны](render/editor-camera.md) со своей камерой | `termin preview scene.scene -o ../cube.png` |

При обычном запуске редактор и плеер синхронизируют стандартные
ресурсы в каталоге `stdlib/` проекта. Открытие проекта может также
запустить код его модулей. Для первого знакомства с чужим файлом
достаточно `termin inspect путь/к/сцене.scene`.

## Если что-то не работает

* **В игре пусто.** Сравните вкладки **Editor** и **Main**.
  На арене после остановки почти все подвижные предметы выше
  верхней границы [игровой камеры](render/camera.md).
* **Плеер открыл другой уровень.** Проверьте `Entry scene` в
  `termin play --dry-run`. Список открытых документов редактора и
  [настройки запуска](https://mirmik.github.io/termin/termin-app/project-settings/) могут отличаться.
* **`termin profiles` сообщает об отсутствии `build_profiles.json`.**
  У нового проекта ещё нет профилей сборки. Для игры из исходников
  они не требуются. Создать профиль можно в
  [Game → Build Profiles…](https://mirmik.github.io/termin/termin-app/build-editor/).
* **Не загружается компонент или материал.** Первые сообщения
  ищите на вкладке **Console** и в терминале запуска. Уточнить
  доступные типы и ресурсы помогут [команды SDK](https://mirmik.github.io/termin/termin-app/termin-cli/).

## Куда дальше

* [Редактор и его инструменты](https://mirmik.github.io/termin/termin-app/) — документы, история
  действий и работа с запущенной игрой.
* [Сборка сцены из кода](scene-generation.md) — мост из нескольких
  экземпляров одного пролёта.
* [Камера в коде](first-camera/index.md) — как двигать камеру и цель.
* [Сборка приложения](https://mirmik.github.io/termin/termin-app/build-profiles/) — как передать
  игру на другую машину. У проекта с ареной есть готовый профиль `linux-dev`.
