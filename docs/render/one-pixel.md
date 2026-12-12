# Кадр из одного пикселя

Какого цвета окажется текстура, если очистить её цветом
`(0.25, 0.5, 1, 1)`? Ответ зависит от формата. В `RGBA8_UNorm` ближайшее
к четверти значение равно `64/255`. Ровно половины среди 256 возможных
уровней тоже нет.

Этот пример C++ записывает [один проход](devices.md) без единого
треугольника. Вся работа с цветом происходит при открытии прохода.
Текстура остаётся у приложения после отправки команд. Для опыта мы
дожидаемся простоя устройства через `wait_idle()`. Такое ожидание
после каждого кадра в интерактивном приложении помешало бы совмещать
подготовку следующего кадра с исполнением предыдущего.

## main.cpp

```cpp
#include <tgfx2/graphics_host.hpp>
#include <tgfx2/i_render_device.hpp>
#include <tgfx2/render_context.hpp>
#include <array>
#include <cstdio>
#include <exception>

int main() try {
    auto host = tgfx::GraphicsHost::create_isolated(tgfx::BackendType::Vulkan);
    auto& device = host->device();
    auto& context = host->context();
    tgfx::TextureDesc desc;
    desc.format = tgfx::PixelFormat::RGBA8_UNorm;
    desc.usage = tgfx::TextureUsage::ColorAttachment | tgfx::TextureUsage::CopySrc;
    const auto pixel = device.create_texture(desc);
    if (!pixel) {
        std::fputs("Could not create texture\n", stderr);
        return 1;
    }

    tgfx::RenderPassDesc pass;
    auto& color = pass.colors.emplace_back();
    color.texture = pixel;
    color.load = tgfx::LoadOp::Clear;
    color.clear_color = {0.25f, 0.5f, 1.0f, 1.0f};
    context.begin_frame();
    const bool opened = context.begin_pass(pass);
    if (opened) context.end_pass();
    context.end_frame();

    device.wait_idle();
    std::array<float, 4> rgba{};
    const bool ok = opened && device.read_texture_rgba_float(pixel, rgba.data());
    device.destroy(pixel);
    if (!ok) {
        std::fputs("Clear or readback failed\n", stderr);
        return 2;
    }
    for (float value : rgba) std::printf("%.4f ", value);
    std::puts("");
} catch (const std::exception& error) {
    std::fprintf(stderr, "%s\n", error.what());
    return 3;
}
```

## CMakeLists.txt

```cmake
cmake_minimum_required(VERSION 3.20)
project(OnePixel LANGUAGES CXX)
find_package(termin_graphics CONFIG REQUIRED)
add_executable(pixel main.cpp)
target_compile_features(pixel PRIVATE cxx_std_20)
target_link_libraries(pixel PRIVATE tgfx::termin_graphics2)
```

## Сборка и результат

Для Linux нужен установленный [Graphics SDK](../districts/graphics/sdk.md)
с Vulkan и доступное устройство Vulkan. Оно может быть программным.
Если файлы примера лежат в текущем каталоге, а в переменной `SDK`
записан абсолютный путь к корню установленного профиля, команды такие.

```bash
cmake -S . -B build -DCMAKE_PREFIX_PATH="$SDK"
cmake --build build
./build/pixel
```

В запуске на Vulkan с llvmpipe последняя строка выглядит так.

```text
0.2510 0.5020 1.0000 1.0000
```

Канал G оказался округлён к `128/255`. Если в том же опыте выбрать
`RGBA16F`, четверть и половина представимы точно. Возвращаемый массив
в обоих случаях состоит из `float`. Разница возникает ещё при записи
в текстуру. Преобразования цвета для [вывода на экран](windows.md)
в этом опыте нет. Его можно увидеть [при записи PNG](../diagnostics/screenshot.md)
на примере с теми же значениями зелёного и красного.
