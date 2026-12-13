// Read the named Termin probe on an isolated, unscaled 24-bit Xvfb display.
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <png.h>

#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

static Window find_probe(Display* display) {
    Window root = 0, parent = 0, found = 0, *children = nullptr;
    unsigned count = 0;
    if (!XQueryTree(display, DefaultRootWindow(display), &root, &parent, &children, &count))
        throw std::runtime_error("Cannot list top-level windows");
    const Atom title = XInternAtom(display, "_NET_WM_NAME", False);
    const char expected[] = "Termin presentation serial probe";
    for (unsigned i = 0; i < count; ++i) {
        XTextProperty name{};
        if (!XGetTextProperty(display, children[i], &name, title) || !name.value)
            continue;
        XWindowAttributes attr{};
        if (name.format == 8 && name.nitems == sizeof(expected) - 1 &&
            !std::memcmp(name.value, expected, name.nitems) &&
            XGetWindowAttributes(display, children[i], &attr) && attr.map_state == IsViewable &&
            attr.width == 800 && attr.height == 400 && attr.depth == 24)
            found = children[i];
        XFree(name.value);
    }
    XFree(children);
    if (!found)
        throw std::runtime_error("Expected a visible 800x400 Termin probe, without a window manager");
    return found;
}

static int read_bit(XImage* image, int x, int y) {
    const auto rgb = XGetPixel(image, x, y) & 0xffffff;
    if (rgb == 0xffffff) return 1;
    if (rgb == 0) return 0;
    return -1;
}

static int row(XImage* image, int y) {
    int code = 0;
    for (int bit = 0; bit < 8; ++bit) {
        const int value = read_bit(image, 75 + 90 * bit, y);
        if (value < 0) return -1;
        code += value << bit;
    }
    return code;
}

static void save(XImage* image, int code) {
    std::vector<unsigned char> data(800 * 400 * 3);
    auto* out = data.data();
    for (int y = 0; y < 400; ++y) {
        for (int x = 0; x < 800; ++x) {
            const auto rgb = XGetPixel(image, x, y);
            *out++ = rgb >> 16;
            *out++ = rgb >> 8;
            *out++ = rgb;
        }
    }
    png_image file{};
    file.version = PNG_IMAGE_VERSION;
    file.width = 800;
    file.height = 400;
    file.format = PNG_FORMAT_RGB;
    const auto name = std::to_string(code) + ".png";
    if (!png_image_write_to_file(&file, name.c_str(), 0, data.data(), 0, nullptr))
        throw std::runtime_error(file.message);
}

int main() try {
    const char* auth = std::getenv("XAUTHORITY");
    if (!auth || !std::strstr(auth, "xvfb-run."))
        throw std::runtime_error("Run inside xvfb-run");
    Display* display = XOpenDisplay(nullptr);
    if (!display) throw std::runtime_error("Cannot open display");
    Window window = find_probe(display);
    std::puts("begin_s,end_s,top,bottom,left,width");
    const auto start = Clock::now();
    std::array<bool, 256> saved{};
    while (Clock::now() - start < 6400ms) {
        const auto begin = Clock::now();
        XImage* image = XGetImage(display, window, 0, 0, 800, 400, AllPlanes, ZPixmap);
        const auto end = Clock::now();
        if (!image) throw std::runtime_error("Cannot read the probe");
        if (image->red_mask != 0xff0000 || image->green_mask != 0xff00 || image->blue_mask != 0xff)
            throw std::runtime_error("Expected 8-bit RGB channels");
        const int top = row(image, 75), bottom = row(image, 165);
        int left = -1, width = 0;
        for (int x = 0; x < 800; ++x) {
            if (read_bit(image, x, 295) != 1) continue;
            if (left < 0) left = x;
            if (x != left + width) {
                width = -1;
                break;
            }
            ++width;
        }
        std::printf("%.9f,%.9f,%d,%d,%d,%d\n", std::chrono::duration<double>(begin - start).count(),
                    std::chrono::duration<double>(end - start).count(), top, bottom, left, width);
        if (top >= 0 && top + bottom == 255 && left == 20 + 3 * top && width == 8 &&
            (top >= 253 || top <= 2) && begin - start > 4s && !saved[top]) {
            save(image, top);
            saved[top] = true;
        }
        XDestroyImage(image);
        std::this_thread::sleep_until(begin + 8ms);
    }
    XCloseDisplay(display);
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "Observer: %s\n", error.what());
    return 1;
}
