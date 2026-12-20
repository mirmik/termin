// Standalone SDL2/OpenGL control for LeakSanitizer. No Termin or GLAD.
#include <GL/gl.h>
#include <SDL2/SDL.h>

#include <charconv>
#include <cstdio>
#include <cstring>

namespace {
    bool run_context() {
        SDL_Window* window = SDL_CreateWindow("GL control",
                                              SDL_WINDOWPOS_UNDEFINED,
                                              SDL_WINDOWPOS_UNDEFINED,
                                              1,
                                              1,
                                              SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
        if (!window) {
            std::fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
            return false;
        }
        SDL_GLContext context = SDL_GL_CreateContext(window);
        if (!context) {
            std::fprintf(stderr, "SDL_GL_CreateContext failed: %s\n", SDL_GetError());
            SDL_DestroyWindow(window);
            return false;
        }

        // SDL_GL_CreateContext also makes the new context current.
        std::fprintf(stderr, "GL_RENDERER=%s GL_VERSION=%s\n", glGetString(GL_RENDERER), glGetString(GL_VERSION));
        glClear(GL_COLOR_BUFFER_BIT);
        glFinish();
        const GLenum error = glGetError();
        if (error != GL_NO_ERROR)
            std::fprintf(stderr, "OpenGL error 0x%x\n", error);
        SDL_GL_DeleteContext(context);
        SDL_DestroyWindow(window);
        return error == GL_NO_ERROR;
    }
} // namespace

int main(int argc, char** argv) {
    int count = 2;
    if (argc == 2) {
        const char* end = argv[1] + std::strlen(argv[1]);
        const auto result = std::from_chars(argv[1], end, count);
        if (result.ec != std::errc{} || result.ptr != end || count < 0)
            count = -1;
    }
    if (argc > 2 || count < 0) {
        std::fprintf(stderr, "Usage: %s [number-of-contexts] (0 for SDL only)\n", argv[0]);
        return 2;
    }
    if (SDL_InitSubSystem(SDL_INIT_VIDEO) != 0) {
        std::fprintf(stderr, "SDL_InitSubSystem failed: %s\n", SDL_GetError());
        return 1;
    }
    SDL_version version;
    SDL_GetVersion(&version);
    std::fprintf(stderr,
                 "SDL %d.%d.%d driver=%s contexts=%d\n",
                 version.major,
                 version.minor,
                 version.patch,
                 SDL_GetCurrentVideoDriver(),
                 count);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_GL_SetAttribute(SDL_GL_FRAMEBUFFER_SRGB_CAPABLE, 1);
    bool success = true;
    for (int i = 0; success && i < count; ++i)
        success = run_context();
    SDL_Quit();
    return success ? 0 : 1;
}
