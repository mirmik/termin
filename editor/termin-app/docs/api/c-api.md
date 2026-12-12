# Интерфейс C

Заголовки SDK распределены между библиотеками. Для расчёта
пространственного положения достаточно `termin_base`. Сведения
об области вывода появляются в `termin_display`, а о её цели —
в `termin_render`. Редактор сам пользуется этими объектами.
Адреса и дескрипторы действуют внутри того процесса, где они созданы.

## Точка наблюдения без редактора

Чтобы вычислить точку для ракурса `TOP_SOUTH_EAST`
[над пристанью](../orientation-cube.md), нужны только арифметика
векторов и журнал. Вектор здесь задаёт сторону, с которой виден
объект. Его прибавляют к цели после нормирования и умножения
на радиус.

```c
#include <geom/tc_vec3.h>
#include <tcbase/tc_log.h>

int main(void) {
    const tc_vec3 target = tc_vec3_new(0.0, 0.0, 0.3);
    const tc_vec3 side = tc_vec3_new(1.0, -1.0, 1.0);
    tc_vec3 direction;
    if (!tc_vec3_try_normalized(side, 1e-12, &direction)) {
        tc_log_error("Invalid camera direction");
        return 1;
    }
    const tc_vec3 eye = tc_vec3_add(target, tc_vec3_scale(direction, 8.0));
    tc_log(TC_LOG_INFO, "eye = (%.3f, %.3f, %.3f)", eye.x, eye.y, eye.z);
    return 0;
}
```

Программа выводит `eye = (4.619, -4.619, 4.919)`.
У `tc_vec3` три координаты типа `double`. Значение передаётся
целиком. Функция `tc_vec3_try_normalized` пишет в выходной объект
только при успехе. У неё есть и явный отказ для нулевого указателя.
При вырожденном направлении читать неинициализированный `direction`
нельзя.

В публичном заголовке [журнала](https://github.com/mirmik/termin/blob/master/core/termin-base/include/tcbase/tc_log.h)
первый аргумент `tc_log` имеет тип `tc_log_level`. Значения —
`TC_LOG_DEBUG`, `TC_LOG_INFO`, `TC_LOG_WARN`, `TC_LOG_ERROR`.
У каждой степени подробности есть своя короткая функция.
[Порог вывода и захват сообщений](https://mirmik.github.io/termin/core/log/) задаются отдельно.

Для файла `main.c` достаточно следующего описания сборки.
В `CMAKE_PREFIX_PATH` указывается корень установленного SDK.
Имя пакета и пространство имён его цели CMake отличаются.

```cmake
cmake_minimum_required(VERSION 3.20)
project(viewpoint LANGUAGES C)
find_package(termin_base CONFIG REQUIRED)
add_executable(viewpoint main.c)
target_compile_features(viewpoint PRIVATE c_std_11)
target_link_libraries(viewpoint PRIVATE tcbase::termin_base)
if(UNIX)
    target_link_libraries(viewpoint PRIVATE m)
endif()
```

## Из области вывода к камере

У объекта движка другая форма обращения. Пусть встраивающая программа
уже располагает дескриптором `tc_viewport_handle`.

| Вызов | Результат |
| --- | --- |
| `tc_viewport_alive(view)` | Существует ли ещё эта область с этим поколением |
| `tc_viewport_get_rect(view, &x, &y, &w, &h)` | Четыре `float` в долях экрана |
| `tc_viewport_get_pixel_rect(view, &px, &py, &pw, &ph)` | Четыре `int` в пикселях после размещения |
| `tc_viewport_get_render_target(view)` | Дескриптор цели. Для проверки есть `tc_render_target_alive(target)` |
| `tc_viewport_get_camera(view)` | Указатель `tc_component*` на камеру привязанной цели. При отсутствии привязки — `NULL` |

Функция получения камеры сама проходит через цель. Когда
[инспектор](../rendering-flat-viewport-target-model.md) снимает связь,
область ещё существует, а прежней камеры через неё уже не видно.
Указатель, который вернула функция, не передаёт вызывающему коду
владение компонентом. При смене сцены связь нужно установить заново.

[Векторы](https://github.com/mirmik/termin/blob/master/core/termin-base/include/geom/tc_vec3.h) ·
[Область вывода](https://github.com/mirmik/termin/blob/master/engine/termin-display/include/render/tc_viewport.h) ·
[Цель](https://github.com/mirmik/termin/blob/master/engine/termin-render/include/render/tc_render_target.h) ·
[Сцена и пул](https://mirmik.github.io/termin/termin-scene/api/)
