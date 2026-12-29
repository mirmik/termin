#pragma once

#include <cstdio>
#include <initializer_list>
#include <stdexcept>

#ifndef SDL_MAIN_HANDLED
#define SDL_MAIN_HANDLED
#endif
#include <SDL.h>

#include "tgfx2/opengl/gl_features.hpp"

namespace tgfx::tests {

    inline void require(bool ok, const char* message) {
        if (!ok)
            throw std::runtime_error(message);
    }

    inline int run_opengl_test(const char* name, int width, int height, void (*run)(GlFeatureTier)) {
        struct Context {
            SDL_Window* window = nullptr;
            SDL_GLContext context = nullptr;
            ~Context() {
                if (context)
                    SDL_GL_DeleteContext(context);
                if (window)
                    SDL_DestroyWindow(window);
                SDL_Quit();
            }
        } gl;

        SDL_SetMainReady();
        if (SDL_Init(SDL_INIT_VIDEO) == 0) {
            SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4);
            SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 5);
            SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
            gl.window = SDL_CreateWindow(name, 0, 0, width, height, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
            if (gl.window)
                gl.context = SDL_GL_CreateContext(gl.window);
        }
        if (!gl.context) {
            // CTest recognizes this diagnostic when the host has no display.
            std::fprintf(stderr, "Window creation failed: %s\n", SDL_GetError());
            return 1;
        }

        for (auto tier : {GlFeatureTier::Modern, GlFeatureTier::Constrained33}) {
            try {
                run(tier);
            } catch (const std::exception& error) {
                std::fprintf(stderr, "%s (%s): %s\n", name, gl_feature_tier_name(tier), error.what());
                return 1;
            }
        }
        std::printf("%s passed\n", name);
        return 0;
    }

} // namespace tgfx::tests
