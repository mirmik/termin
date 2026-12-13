# Дважды по сто процентов

В первом прогоне CTest сообщил об успехе всех 279 проверок.
Во втором прошли все 299. В итогах сборщика — дважды по 49
выполненных наборов. Оба раза среди них есть `termin-window`.
Запускалась ли проверка живого окна в первом случае?

Для ответа нужны имена проверок внутри наборов. Здесь сопоставлены
отчёты двух запусков [`task test`](tests.md) на Linux. В строке А —
`--python`, в строке Б — `--full --python`. Найдите `manager_live`.

<link rel="stylesheet" href="reports.css">
<section id="ct-reports" aria-label="Сравнение двух отчётов CTest" hidden>
<div class="cr-probes">
<div><strong>А</strong><div><b></b><small></small></div><button type="button" aria-label="Подставить свой отчёт А">Открыть файл</button><input type="file" accept=".json,application/json" hidden></div>
<div><strong>Б</strong><div><b></b><small></small></div><button type="button" aria-label="Подставить свой отчёт Б">Открыть файл</button><input type="file" accept=".json,application/json" hidden></div>
</div>
<p class="cr-note">Для сравнения со своим прогоном откройте <code>ctest-execution-manifest.json</code> в одной из строк. Файлы обрабатываются в браузере.</p>
<div class="cr-options">
<label>Имя, набор или условие<input type="search" placeholder="tgfx2, window, vulkan" autocomplete="off"></label>
<label>Какие строки показать<select>
<option value="diff">Статус изменился</option>
<option value="all">Все</option>
<option value="skip">Есть пропуск</option>
<option value="failed">Есть ошибка</option>
</select></label>
</div>
<p role="alert" hidden></p>
<div class="cr-head"><output aria-live="polite"></output><button type="button">Вернуть пример</button></div>
<div class="cr-label" aria-hidden="true"><span>Проверка</span><span>А</span><span>Б</span></div>
<div class="cr-table" role="list" aria-label="Результаты по проверкам" tabindex="0"></div>
<p class="cr-note">«Нет» означает, что имени нет в отчёте. «Вне плана» — планировщик его видел и исключил. «Пропуск» пришёл от самого CTest.</p>
</section>
<script src="example.js"></script>
<script src="reports.js"></script>

`termin_window_manager_live` виден в обоих отчётах. В первом его
исключили при планировании. Для исполнения требовалась возможность
`window`, а были заявлены только `host`, `opengl`, `python-bindings`
и `vulkan`. Вторая такая проверка принадлежит профилировщику.

У остальных восемнадцати разница возникла раньше. В первом дереве
CMake их вообще не было среди зарегистрированных тестов.
Например, в [описании графических тестов](https://github.com/mirmik/termin/blob/master/graphics/termin-graphics/CMakeLists.txt)
при выключенном
`TERMIN_BUILD_WINDOW_TESTS` цель `tgfx2_vulkan_window` не попала
в реестр. Поэтому по одному списку пропусков из первого запуска
увидеть все двадцать отличий нельзя.

## От команды до строчки отчёта

У теста, зарегистрированного в CTest, есть имя и метки.
`termin:module:termin-window` сообщает владельца,
`termin:capability:opengl` и `termin:capability:window` описывают
условия выполнения. Один [набор из каталога](https://github.com/mirmik/termin/blob/master/build-system/test-suites.json)
отвечает за несколько таких имён.

[Сценарий запуска на Linux](https://github.com/mirmik/termin/blob/master/scripts/test/cpp.sh) включает сборку
тестов в общем дереве CMake и спрашивает CTest, что теперь
зарегистрировано. [Планировщик](https://github.com/mirmik/termin/blob/master/core/termin-build-tools/termin_build/repository_control.py)
проверяет метки, выбирает наборы для данной платформы и профиля SDK,
затем учитывает доступные возможности. По этому плану определяются
имена для запуска и общая цель CMake для сборки. В первом запуске это
`termin_native_tests`, во втором — `termin_native_tests_with_window`.

В каталоге сборки, по умолчанию `build/Release` для полного SDK,
остаются три файла.

| Файл | На какой вопрос отвечает |
| --- | --- |
| `ctest-selection.json` | Какие имена выбраны, какие не прошли отбор по возможностям |
| `ctest-results.xml` | Что сообщил CTest по каждому запущенному имени, сколько времени это заняло, что программа вывела |
| `ctest-execution-manifest.json` | Как соотносятся план и результат, какие наборы прошли, пропущены или завершились неудачей |

В начале нового запуска прежний XML убирается перед вызовом CTest.
Новые файлы появляются в разное время. При обрыве во время сборки
в каталоге уже может лежать свежий план рядом с прежним отчётом.
Для сравнения двух запусков полезно сохранить копию итогового JSON
сразу после каждого.

## Два уровня результата

В итоговом JSON поле `executed` перечисляет идентификаторы наборов.
Подробности находятся в `details.registrations`. Если в наборе
выполнена хотя бы одна проверка, часть остальных могла быть пропущена.

| Состояние имени | Где оно окажется в `details.registrations` |
| --- | --- |
| В плане и прошло | `selected` и `executed` |
| Не хватило возможности для запуска | Только `skipped` с перечислением недостающих условий |
| Сам CTest сообщил о пропуске | `selected` и `skipped` |
| Есть ошибка либо имя выбрано, но отсутствует в XML | `selected` и `failed` |

Если в наборе есть хотя бы одна ошибка, не проходит и набор.
Если все проверки пропущены, пропущен весь набор.
Отсутствие каких-либо регистраций у ожидаемого набора считается
ошибкой. Разбор этих случаев можно проверить по
[тестам отчёта](https://github.com/mirmik/termin/blob/master/core/termin-build-tools/tests/test_repository_control.py).

Просмотрщик выше сравнивает **статус по имени** в отчётах схемы 2.
Одноимённые строки с разным составом условий можно увидеть в режиме
«Все». Поиск учитывает имя, модуль, набор и условия. Время и текст
вывода остаются в XML. Кнопка «Вернуть пример» возвращает
[исходные данные](reports/example.js), [извлечённые](reports/example.py) из двух
локальных прогонов.

В этих опытах окна открывались внутри Xvfb с программной графикой
Mesa. Успех проверки выдачи кадра в таком окружении ещё ничего
не говорит о порядке кадров на физическом мониторе. Для этого есть
[отдельный опыт](../smoke-checks.md#present).
