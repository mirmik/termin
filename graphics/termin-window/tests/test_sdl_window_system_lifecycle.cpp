#include <cstdio>
#include <exception>
#include <memory>

#include <SDL2/SDL.h>

#include "termin/platform/sdl_backend_window.hpp"
#include "tgfx2/graphics_host.hpp"

namespace {

    bool check(bool condition, const char* message) {
        if (!condition) {
            std::fprintf(stderr, "SDL window-system lifecycle failed: %s\n", message);
        }
        return condition;
    }

    bool has_current_gl_bootstrap() {
        return SDL_GL_GetCurrentContext() != nullptr && SDL_GL_GetCurrentWindow() != nullptr;
    }

    bool has_no_current_gl_bootstrap() {
        return SDL_GL_GetCurrentContext() == nullptr && SDL_GL_GetCurrentWindow() == nullptr;
    }

} // namespace

int main() {
    try {
        // Destruction before create_graphics_host() owns the prepared device
        // and must release it before deleting the bootstrap context/window.
        {
            auto windows = std::make_unique<termin::SDLWindowSystem>();
            if (!check(has_current_gl_bootstrap(), "constructor did not install its GL bootstrap context"))
                return 1;
        }
        if (!check(has_no_current_gl_bootstrap(), "destructor left the prepared-device bootstrap current"))
            return 1;

        // The fallback remains valid after ownership of the device moved to
        // GraphicsHost, provided the external owner has already closed it.
        std::unique_ptr<tgfx::GraphicsHost> graphics;
        {
            auto windows = std::make_unique<termin::SDLWindowSystem>();
            graphics = windows->create_graphics_host();
            graphics->close();
            if (!check(has_current_gl_bootstrap(), "closed GraphicsHost unexpectedly removed the platform bootstrap"))
                return 1;
        }
        if (!check(has_no_current_gl_bootstrap(), "destructor fallback left the adopted-device bootstrap current"))
            return 1;
        graphics.reset();

        // The regular close path shares the same idempotent resource release.
        {
            auto windows = std::make_unique<termin::SDLWindowSystem>();
            auto regular_graphics = windows->create_graphics_host();
            SDL_Window* const bootstrap = SDL_GL_GetCurrentWindow();
            const SDL_GLContext context = SDL_GL_GetCurrentContext();
            auto primary = windows->create_window(*regular_graphics, {"primary", 320, 200});
            auto secondary = windows->create_window(*regular_graphics, {"secondary", 240, 160});
            auto diagnostic = windows->create_window(*regular_graphics, {"diagnostic", 240, 160});
            auto* const diagnostic_drawable = static_cast<termin::SDLBackendWindow&>(*diagnostic).sdl_window();
            if (!check(SDL_GL_GetCurrentWindow() == diagnostic_drawable, "diagnostic drawable is not current"))
                return 1;

            secondary.reset();
            if (!check(SDL_GL_GetCurrentWindow() == diagnostic_drawable && SDL_GL_GetCurrentContext() == context,
                       "closing a non-current window changed the GL binding"))
                return 1;
            diagnostic.reset();
            if (!check(SDL_GL_GetCurrentWindow() == bootstrap && SDL_GL_GetCurrentContext() == context,
                       "closing the current window did not restore the shared GL context on the bootstrap drawable"))
                return 1;

            primary.reset();
            windows->close(*regular_graphics);
            if (!check(has_no_current_gl_bootstrap(), "close left the GL bootstrap current"))
                return 1;
        }
        if (!check(has_no_current_gl_bootstrap(), "destructor repeated close incorrectly"))
            return 1;
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "SDL window-system lifecycle skipped: %s\n", error.what());
        return 77;
    }
}
