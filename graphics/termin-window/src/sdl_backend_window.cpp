// sdl_backend_window.cpp - SDL presentation windows on a host-owned device.
#include "termin/platform/sdl_backend_window.hpp"
#include "software_cursor.hpp"
#ifdef TERMIN_WINDOW_WAYLAND_READER
#include "wayland_event_reader.hpp"
#endif
#ifdef TERMIN_WINDOW_HAS_WAYLAND
#include "wayland_frame_callback.hpp"
#endif

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <limits>
#include <mutex>
#include <thread>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

#include "tcbase/profiler_scope.hpp"
#include "tgfx2/device_factory.hpp"
#include "tgfx2/enums.hpp"
#include "tgfx2/i_render_device.hpp"
#include "tgfx2/output_transform.hpp"
#include "tgfx2/pixel_format_utils.hpp"
#ifdef TGFX2_HAS_OPENGL
#include "tgfx2/opengl/opengl_render_device.hpp"
#endif
#include "tgfx/tgfx2_interop.h"
#include "tgfx2/graphics_host.hpp"
#include "tgfx2/render_context.hpp"
#ifdef TGFX2_HAS_D3D11
#include "tgfx2/d3d11/d3d11_render_device.hpp"
#include "tgfx2/d3d11/d3d11_swapchain.hpp"
#include <SDL2/SDL_syswm.h>
#endif

extern "C" {
#include <tcbase/tc_log.h>
}

#ifdef TGFX2_HAS_VULKAN
#include "tgfx2/vulkan/vulkan_render_device.hpp"
#include "tgfx2/vulkan/vulkan_swapchain.hpp"
#include <SDL2/SDL_vulkan.h>
#include <vulkan/vulkan.h>
#endif

namespace termin {

    namespace {

#ifdef TGFX2_HAS_VULKAN
        tgfx::PixelFormat vulkan_presentation_format(VkFormat format) {
            switch (format) {
            case VK_FORMAT_B8G8R8A8_SRGB:
                return tgfx::PixelFormat::BGRA8_sRGB;
            case VK_FORMAT_R8G8B8A8_SRGB:
                return tgfx::PixelFormat::RGBA8_sRGB;
            default:
                return tgfx::PixelFormat::Undefined;
            }
        }
#endif

        void configure_sdl_window_hints() {
#if defined(__linux__) && !defined(__ANDROID__) && defined(SDL_HINT_VIDEODRIVER)
            // SDL2 may prefer X11 even inside a Wayland desktop. Use the native
            // compositor connection first: the XWayland presentation path can
            // exhibit backwards Vulkan FIFO frames (#2438). Keep X11 available
            // when Wayland cannot initialize, and respect host/user selection.
            const char* wayland_display = std::getenv("WAYLAND_DISPLAY");
            if (SDL_WasInit(SDL_INIT_VIDEO) == 0 && wayland_display && *wayland_display &&
                SDL_GetHint(SDL_HINT_VIDEODRIVER) == nullptr) {
                SDL_SetHintWithPriority(SDL_HINT_VIDEODRIVER, "wayland,x11", SDL_HINT_DEFAULT);
            }
#endif
#ifdef SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH
            SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1");
#endif
#ifdef SDL_HINT_WINDOWS_DPI_SCALING
            SDL_SetHint(SDL_HINT_WINDOWS_DPI_SCALING, "1");
#endif
#ifdef SDL_HINT_WINDOWS_DPI_AWARENESS
            SDL_SetHint(SDL_HINT_WINDOWS_DPI_AWARENESS, "permonitorv2");
#endif
        }

        void get_sdl_window_size_in_pixels(SDL_Window* window, int* width, int* height) {
#if SDL_VERSION_ATLEAST(2, 26, 0)
            SDL_GetWindowSizeInPixels(window, width, height);
#else
            // SDL did not expose a backend-neutral pixel-size query before
            // 2.26. OpenGL and Vulkan use their drawable-size APIs instead;
            // this keeps older SDL releases usable for the remaining path.
            SDL_GetWindowSize(window, width, height);
#endif
        }

        uint32_t event_window_id(const SDL_Event& ev) {
            switch (ev.type) {
            case SDL_WINDOWEVENT:
                return ev.window.windowID;
            case SDL_MOUSEMOTION:
                return ev.motion.windowID;
            case SDL_MOUSEBUTTONDOWN:
            case SDL_MOUSEBUTTONUP:
                return ev.button.windowID;
            case SDL_MOUSEWHEEL:
                return ev.wheel.windowID;
            case SDL_KEYDOWN:
            case SDL_KEYUP:
                return ev.key.windowID;
            case SDL_TEXTINPUT:
                return ev.text.windowID;
            case SDL_DROPFILE:
                return ev.drop.windowID;
            default:
                return 0;
            }
        }

        using SDLWindowEventQueue = std::deque<SDL_Event>;

        std::unordered_map<uint32_t, SDLWindowEventQueue*>& window_event_queues() {
            static std::unordered_map<uint32_t, SDLWindowEventQueue*> queues;
            return queues;
        }

        class SDLWake final : public WindowEventWake {
            std::mutex mutex_;
            bool active_ = true;
            bool pending_ = false;
            Uint32 event_type_;
        public:
            explicit SDLWake(Uint32 event_type) : event_type_(event_type) {}
            void wake() override {
                std::unique_lock lock(mutex_);
                if (!active_ || pending_)
                    return;
                pending_ = true;
                SDL_Event event{};
                event.type = event_type_;
                // Private control traffic must not enter application filters or
                // event watchers (which may themselves log or wake). SDL's add
                // path also signals its platform wait primitive.
                if (SDL_PeepEvents(&event, 1, SDL_ADDEVENT, event_type_, event_type_) != 1) {
                    const std::string error = SDL_GetError();
                    // Logging can itself notify the host's log queue. Never
                    // invoke application notification while holding this lock.
                    // Keep pending true: a full event queue is already runnable.
                    lock.unlock();
                    tc_log_error("[SDLWindowSystem] cannot enqueue wake event: %s", error.c_str());
                    throw std::runtime_error("SDLWindowSystem wake event was rejected");
                }
            }
            bool consume() {
                std::lock_guard lock(mutex_);
                return std::exchange(pending_, false);
            }
            void close() {
                std::lock_guard lock(mutex_);
                active_ = false;
                pending_ = false;
                SDL_FlushEvent(event_type_);
            }
        };

        void route_window_event(const SDL_Event& event) {
            if (event.type == SDL_QUIT) {
                for (const auto& [window_id, queue] : window_event_queues()) {
                    (void)window_id;
                    queue->push_back(event);
                }
                return;
            }
            const auto target = window_event_queues().find(event_window_id(event));
            if (target != window_event_queues().end()) {
                target->second->push_back(event);
            } else if (event.type == SDL_DROPFILE) {
                SDL_free(event.drop.file);
            }
            // Untargeted platform/private wake events only wake the application.
        }

        size_t& text_input_user_count() {
            static size_t count = 0;
            return count;
        }

        struct SystemCursorStore {
            std::array<SDL_Cursor*, 9> cursors{};

            ~SystemCursorStore() {
                SDL_SetCursor(SDL_GetDefaultCursor());
                for (SDL_Cursor* cursor : cursors) {
                    if (cursor)
                        SDL_FreeCursor(cursor);
                }
            }
        };

        SystemCursorStore& system_cursor_store() {
            static SystemCursorStore store;
            return store;
        }

        void register_window_event_queue(SDL_Window* window, SDLWindowEventQueue& queue) {
            if (!window)
                return;
            window_event_queues()[SDL_GetWindowID(window)] = &queue;
        }

        void unregister_window_event_queue(SDL_Window* window) {
            if (!window)
                return;
            window_event_queues().erase(SDL_GetWindowID(window));
        }

        bool next_window_event(SDL_Window* window, SDLWindowEventQueue& own_queue, SDL_Event& out_event) {
            (void)window;
            SDL_Event event;
            while (own_queue.empty() && SDL_PollEvent(&event))
                route_window_event(event);
            if (own_queue.empty())
                return false;
            out_event = own_queue.front();
            own_queue.pop_front();
            return true;
        }

        uint32_t translate_modifiers(SDL_Keymod modifiers) {
            uint32_t result = WindowModifierNone;
            if ((modifiers & KMOD_SHIFT) != 0)
                result |= WindowModifierShift;
            if ((modifiers & KMOD_CTRL) != 0)
                result |= WindowModifierControl;
            if ((modifiers & KMOD_ALT) != 0)
                result |= WindowModifierAlt;
            if ((modifiers & KMOD_GUI) != 0)
                result |= WindowModifierSuper;
            return result;
        }

        tcbase::MouseButton translate_pointer_button(uint8_t button) {
            switch (button) {
            case SDL_BUTTON_LEFT:
                return tcbase::MouseButton::LEFT;
            case SDL_BUTTON_RIGHT:
                return tcbase::MouseButton::RIGHT;
            case SDL_BUTTON_MIDDLE:
                return tcbase::MouseButton::MIDDLE;
            default:
                return tcbase::MouseButton::OTHER;
            }
        }

        WindowKey translate_key(SDL_Scancode key) {
            if (key >= SDL_SCANCODE_A && key <= SDL_SCANCODE_Z) {
                return static_cast<WindowKey>(static_cast<uint16_t>(WindowKey::A) +
                                              static_cast<uint16_t>(key - SDL_SCANCODE_A));
            }
            if (key >= SDL_SCANCODE_1 && key <= SDL_SCANCODE_9) {
                return static_cast<WindowKey>(static_cast<uint16_t>(WindowKey::Digit1) +
                                              static_cast<uint16_t>(key - SDL_SCANCODE_1));
            }
            switch (key) {
            case SDL_SCANCODE_0:
                return WindowKey::Digit0;
            case SDL_SCANCODE_TAB:
                return WindowKey::Tab;
            case SDL_SCANCODE_RETURN:
            case SDL_SCANCODE_KP_ENTER:
                return WindowKey::Enter;
            case SDL_SCANCODE_SPACE:
                return WindowKey::Space;
            case SDL_SCANCODE_ESCAPE:
                return WindowKey::Escape;
            case SDL_SCANCODE_BACKSPACE:
                return WindowKey::Backspace;
            case SDL_SCANCODE_DELETE:
                return WindowKey::Delete;
            case SDL_SCANCODE_RIGHT:
                return WindowKey::Right;
            case SDL_SCANCODE_LEFT:
                return WindowKey::Left;
            case SDL_SCANCODE_DOWN:
                return WindowKey::Down;
            case SDL_SCANCODE_UP:
                return WindowKey::Up;
            case SDL_SCANCODE_HOME:
                return WindowKey::Home;
            case SDL_SCANCODE_END:
                return WindowKey::End;
            case SDL_SCANCODE_INSERT:
                return WindowKey::Insert;
            case SDL_SCANCODE_PAGEUP:
                return WindowKey::PageUp;
            case SDL_SCANCODE_PAGEDOWN:
                return WindowKey::PageDown;
            case SDL_SCANCODE_F1:
                return WindowKey::F1;
            case SDL_SCANCODE_F2:
                return WindowKey::F2;
            case SDL_SCANCODE_F3:
                return WindowKey::F3;
            case SDL_SCANCODE_F4:
                return WindowKey::F4;
            case SDL_SCANCODE_F5:
                return WindowKey::F5;
            case SDL_SCANCODE_F6:
                return WindowKey::F6;
            case SDL_SCANCODE_F7:
                return WindowKey::F7;
            case SDL_SCANCODE_F8:
                return WindowKey::F8;
            case SDL_SCANCODE_F9:
                return WindowKey::F9;
            case SDL_SCANCODE_F10:
                return WindowKey::F10;
            case SDL_SCANCODE_F11:
                return WindowKey::F11;
            case SDL_SCANCODE_F12:
                return WindowKey::F12;
            case SDL_SCANCODE_APOSTROPHE:
                return WindowKey::Apostrophe;
            case SDL_SCANCODE_COMMA:
                return WindowKey::Comma;
            case SDL_SCANCODE_MINUS:
                return WindowKey::Minus;
            case SDL_SCANCODE_PERIOD:
                return WindowKey::Period;
            case SDL_SCANCODE_SLASH:
                return WindowKey::Slash;
            case SDL_SCANCODE_SEMICOLON:
                return WindowKey::Semicolon;
            case SDL_SCANCODE_EQUALS:
                return WindowKey::Equals;
            case SDL_SCANCODE_LEFTBRACKET:
                return WindowKey::LeftBracket;
            case SDL_SCANCODE_BACKSLASH:
                return WindowKey::Backslash;
            case SDL_SCANCODE_RIGHTBRACKET:
                return WindowKey::RightBracket;
            case SDL_SCANCODE_GRAVE:
                return WindowKey::Grave;
            default:
                return WindowKey::Unknown;
            }
        }

#ifdef TGFX2_HAS_D3D11
        HWND get_sdl_hwnd(SDL_Window* window) {
            SDL_SysWMinfo info;
            SDL_VERSION(&info.version);
            if (!SDL_GetWindowWMInfo(window, &info)) {
                throw std::runtime_error(std::string("SDL_GetWindowWMInfo failed: ") + SDL_GetError());
            }
            if (!info.info.win.window) {
                throw std::runtime_error("SDL_GetWindowWMInfo returned an empty Win32 window handle");
            }
            return info.info.win.window;
        }
#endif

    } // namespace

    // ---------------------------------------------------------------------------
    // Impl — private backend state. Kept out of the header so apps don't
    // need to know about SDL_GLContext / VkInstance / etc.
    // ---------------------------------------------------------------------------

    struct SDLWindowSystem::Impl {
        tgfx::BackendType backend = tgfx::BackendType::OpenGL;
        std::unique_ptr<tgfx::IRenderDevice> prepared_device;
        tgfx::GraphicsHost* graphics_host = nullptr;
        SDL_Window* gl_bootstrap_window = nullptr;
        SDL_GLContext gl_context = nullptr;
        size_t live_windows = 0;
        bool closed = false;
        std::shared_ptr<SDLWake> wake;
        std::thread::id owner_thread = std::this_thread::get_id();
#ifdef TERMIN_WINDOW_WAYLAND_READER
        std::unique_ptr<WaylandEventReader> reader;
#endif

        ~Impl() {
            if (wake)
                wake->close();
            release_bootstrap_resources();
        }

        void destroy_presentation_window(SDL_Window* window) const {
            // SDL unbinds the context when its current drawable is destroyed.
            // Keep the shared device usable for offscreen rendering and teardown.
            if (gl_context && SDL_GL_GetCurrentWindow() == window &&
                SDL_GL_MakeCurrent(gl_bootstrap_window, gl_context) != 0) {
                tc_log_error("[SDLWindowSystem] could not restore the GL bootstrap drawable: %s", SDL_GetError());
            }
            SDL_DestroyWindow(window);
        }

        void release_bootstrap_resources() noexcept {
#ifdef TERMIN_WINDOW_WAYLAND_READER
            reader.reset();
#endif
            // The device must die while its platform context is still valid.
            prepared_device.reset();
            if (gl_context) {
                SDL_GL_DeleteContext(gl_context);
                gl_context = nullptr;
            }
            if (gl_bootstrap_window) {
                SDL_DestroyWindow(gl_bootstrap_window);
                gl_bootstrap_window = nullptr;
            }
        }

        void abandon_bootstrap_resources() noexcept {
            // A lifetime violation may leave presentation windows referring to
            // these resources. Do not tear their dependencies down underneath
            // them; the error is already terminal and has been logged.
            (void)prepared_device.release();
            gl_context = nullptr;
            gl_bootstrap_window = nullptr;
        }
    };

    struct SDLBackendWindow::Impl {
        SDLWindowSystem* window_system = nullptr;
        tgfx::GraphicsHost* graphics_host = nullptr;
        tgfx::BackendType backend = tgfx::BackendType::OpenGL;
        tgfx::PresentationMode requested_presentation_mode = tgfx::PresentationMode::VSync;
        tgfx::PresentationMode presentation_mode = tgfx::PresentationMode::VSync;
        tgfx::IRenderDevice* device_ref = nullptr;
        tgfx::OutputTransformRenderer output_transform;
        SoftwareCursor cursor;
        tgfx::TextureHandle presentation_texture{};
        tgfx::PixelFormat presentation_texture_format = tgfx::PixelFormat::Undefined;
        uint32_t presentation_texture_width = 0;
        uint32_t presentation_texture_height = 0;
        SDLWindowEventQueue pending_events;
#ifdef TERMIN_WINDOW_HAS_WAYLAND
        WaylandFrameCallback wayland_frame;
        bool refresh_query_failed = false;
#endif

#ifdef TGFX2_HAS_VULKAN
        VkSurfaceKHR surface = VK_NULL_HANDLE;
        std::unique_ptr<tgfx::VulkanSwapchain> swapchain;
#endif

#ifdef TGFX2_HAS_D3D11
        // D3D11 keeps swapchains outside the device so primary and
        // secondary windows share the same device model.
        std::unique_ptr<tgfx::D3D11Swapchain> d3d11_swapchain;
#endif

        tgfx::PixelFormat target_presentation_format() const {
            if (backend == tgfx::BackendType::OpenGL)
                return tgfx::PixelFormat::RGBA8_sRGB;
#ifdef TGFX2_HAS_VULKAN
            if (backend == tgfx::BackendType::Vulkan && swapchain)
                return vulkan_presentation_format(swapchain->format());
#endif
#ifdef TGFX2_HAS_D3D11
            if (backend == tgfx::BackendType::D3D11 && d3d11_swapchain) {
                return device_ref->texture_desc(d3d11_swapchain->backbuffer_texture()).format;
            }
#endif
            return tgfx::PixelFormat::Undefined;
        }

        bool ensure_presentation_texture(uint32_t width, uint32_t height) {
            if (!device_ref || width == 0 || height == 0)
                return false;
            const tgfx::PixelFormat format = target_presentation_format();
            if (format == tgfx::PixelFormat::Undefined) {
                tc_log_error("[BackendWindow] unsupported presentation texture format");
                return false;
            }
            if (presentation_texture && presentation_texture_width == width &&
                presentation_texture_height == height && presentation_texture_format == format) {
                return true;
            }
            if (presentation_texture) {
                device_ref->wait_idle();
                device_ref->destroy(presentation_texture);
                presentation_texture = {};
            }
            tgfx::TextureDesc desc;
            desc.width = width;
            desc.height = height;
            desc.format = format;
            desc.usage = tgfx::TextureUsage::ColorAttachment | tgfx::TextureUsage::Sampled |
                         tgfx::TextureUsage::CopySrc;
            presentation_texture = device_ref->create_texture(desc);
            if (!presentation_texture) {
                tc_log_error("[BackendWindow] failed to allocate presentation texture");
                return false;
            }
            presentation_texture_format = format;
            presentation_texture_width = width;
            presentation_texture_height = height;
            return true;
        }

        void release_presentation_texture() {
            output_transform.close();
            if (presentation_texture && device_ref) {
                device_ref->destroy(presentation_texture);
            }
            presentation_texture = {};
            presentation_texture_format = tgfx::PixelFormat::Undefined;
            presentation_texture_width = 0;
            presentation_texture_height = 0;
        }
    };

    // ---------------------------------------------------------------------------
    // Host graphics runtime
    // ---------------------------------------------------------------------------

    namespace {
        struct VideoReference {
            VideoReference() {
                configure_sdl_window_hints();
                if (SDL_InitSubSystem(SDL_INIT_VIDEO) != 0) {
                    throw std::runtime_error(std::string("SDL video initialization failed: ") + SDL_GetError());
                }
            }
            ~VideoReference() { SDL_QuitSubSystem(SDL_INIT_VIDEO); }
        };
    }

    static std::vector<MonitorInfo> video_monitors() {
        const int count = SDL_GetNumVideoDisplays();
        if (count < 0) {
            throw std::runtime_error(std::string("SDL_GetNumVideoDisplays failed: ") + SDL_GetError());
        }
        std::vector<MonitorInfo> monitors;
        for (int i = 0; i < count; ++i) {
            const char* name = SDL_GetDisplayName(i);
            SDL_Rect bounds;
            if (!name || SDL_GetDisplayBounds(i, &bounds) != 0) {
                throw std::runtime_error(std::string("Cannot read SDL display: ") + SDL_GetError());
            }
            monitors.push_back({name, bounds.x, bounds.y, bounds.w, bounds.h});
        }
        return monitors;
    }

    std::vector<MonitorInfo> list_monitors() {
        VideoReference video;
        return video_monitors();
    }

    std::optional<int> resolve_monitor(const std::string& selector, const std::vector<MonitorInfo>& monitors,
                                       std::optional<std::pair<int, int>> cursor) {
        if (selector == "auto") return std::nullopt;
        if (selector == "cursor") {
            if (cursor) {
                const auto [x, y] = *cursor;
                for (std::size_t i = 0; i < monitors.size(); ++i) {
                    const auto& m = monitors[i];
                    if (x >= m.x && y >= m.y && int64_t(x) - m.x < m.width && int64_t(y) - m.y < m.height) {
                        return static_cast<int>(i);
                    }
                }
            }
            tc_log_warn("Cannot determine the monitor under the cursor. Using automatic monitor selection.");
            return std::nullopt;
        }
        if (selector == "primary") {
            if (monitors.empty()) throw std::invalid_argument("No primary monitor available");
            return 0; // SDL2 lists the primary display first.
        }
        if (!selector.empty() && selector.find_first_not_of("0123456789") == std::string::npos) {
            int index = 0;
            const auto result = std::from_chars(selector.data(), selector.data() + selector.size(), index);
            if (result.ec == std::errc{} && static_cast<std::size_t>(index) < monitors.size()) return index;
        } else {
            const std::string name = selector.starts_with("name:") ? selector.substr(5) : selector;
            std::optional<int> match;
            for (std::size_t i = 0; i < monitors.size(); ++i) {
                if (monitors[i].name != name) continue;
                if (match) {
                    throw std::invalid_argument("Ambiguous monitor '" + name + "'; use an index from --list-monitors");
                }
                match = static_cast<int>(i);
            }
            if (match) return match;
        }
        throw std::invalid_argument("Unknown monitor '" + selector + "'; see --list-monitors");
    }

    std::optional<int> resolve_monitor(const std::string& selector) {
        if (selector == "auto") return std::nullopt;
        VideoReference video;
        std::optional<std::pair<int, int>> cursor;
        if (selector == "cursor") {
            // SDL2 can return (0, 0) when global coordinates are unsupported.
            // On native Wayland this would silently target an unrelated output.
            const std::string driver = SDL_GetCurrentVideoDriver();
            if (driver == "windows" || driver == "x11" || driver == "cocoa") {
                int x = 0, y = 0;
                SDL_ClearError();
                SDL_GetGlobalMouseState(&x, &y);
                if (!*SDL_GetError()) cursor = std::pair{x, y};
            }
        }
        return resolve_monitor(selector, video_monitors(), cursor);
    }

    SDLWindowSystem::SDLWindowSystem()
        : impl_(std::make_unique<Impl>()) {
        // Windows DPI awareness must be selected before the video subsystem
        // initializes. SDL ignores these hints here when an embedding host has
        // already selected a higher-priority policy.
        configure_sdl_window_hints();
        if (tgfx2_interop_get_device() != nullptr) {
            throw std::runtime_error("SDLWindowSystem: an application graphics device is already installed");
        }
        if (SDL_WasInit(SDL_INIT_VIDEO) == 0 && SDL_InitSubSystem(SDL_INIT_VIDEO) != 0) {
            throw std::runtime_error(std::string("SDL_InitSubSystem failed: ") + SDL_GetError());
        }
        tc_log_info("[SDLWindowSystem] video driver: %s", SDL_GetCurrentVideoDriver());
        const Uint32 wake_type = SDL_RegisterEvents(1);
        if (wake_type == static_cast<Uint32>(-1)) {
            tc_log_error("[SDLWindowSystem] cannot reserve wake event");
            throw std::runtime_error("SDL_RegisterEvents failed for window wake");
        }
        impl_->wake = std::make_shared<SDLWake>(wake_type);
        impl_->backend = tgfx::default_backend_from_env();

        if (impl_->backend == tgfx::BackendType::OpenGL) {
#ifdef TGFX2_HAS_OPENGL
            tgfx::GlFeatureTier gl_tier = tgfx::GlFeatureTier::Modern;
            std::string gl_tier_error;
            const char* gl_tier_env = std::getenv("TERMIN_OPENGL_TIER");
            if (!tgfx::parse_desktop_gl_feature_tier(gl_tier_env ? gl_tier_env : "", gl_tier, gl_tier_error)) {
                tc_log_error("[SDLWindowSystem] %s", gl_tier_error.c_str());
                throw std::runtime_error(gl_tier_error);
            }
            const int gl_major = gl_tier == tgfx::GlFeatureTier::Modern ? 4 : 3;
            const int gl_minor = gl_tier == tgfx::GlFeatureTier::Modern ? 5 : 3;
            SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, gl_major);
            SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, gl_minor);
            SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
            SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
            SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
            SDL_GL_SetAttribute(SDL_GL_FRAMEBUFFER_SRGB_CAPABLE, 1);

            const Uint32 flags = SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN;
            impl_->gl_bootstrap_window = SDL_CreateWindow(
                "Termin graphics runtime", SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED, 1, 1, flags);
            if (!impl_->gl_bootstrap_window) {
                throw std::runtime_error(std::string("SDLWindowSystem bootstrap window failed: ") + SDL_GetError());
            }

            impl_->gl_context = SDL_GL_CreateContext(impl_->gl_bootstrap_window);
            if (!impl_->gl_context) {
                SDL_DestroyWindow(impl_->gl_bootstrap_window);
                impl_->gl_bootstrap_window = nullptr;
                throw std::runtime_error(std::string("SDLWindowSystem GL context failed: ") + SDL_GetError());
            }
            SDL_GL_MakeCurrent(impl_->gl_bootstrap_window, impl_->gl_context);

            // OpenGLRenderDevice ctor loads GLAD and validates the live
            // context — it expects MakeCurrent to already have happened.
            tgfx::OpenGLDeviceCreateInfo device_info;
            device_info.feature_tier = gl_tier;
            impl_->prepared_device = std::make_unique<tgfx::OpenGLRenderDevice>(device_info);
#ifdef TERMIN_WINDOW_WAYLAND_READER
            impl_->reader = WaylandEventReader::start(impl_->gl_bootstrap_window);
#endif

#else
            throw std::runtime_error("SDLWindowSystem: OpenGL backend not compiled");
#endif
        }
#ifdef TGFX2_HAS_VULKAN
        else if (impl_->backend == tgfx::BackendType::Vulkan) {
            std::unique_ptr<SDL_Window, decltype(&SDL_DestroyWindow)> bootstrap(
                SDL_CreateWindow("Termin Vulkan bootstrap",
                                 SDL_WINDOWPOS_UNDEFINED,
                                 SDL_WINDOWPOS_UNDEFINED,
                                 1,
                                 1,
                                 SDL_WINDOW_VULKAN | SDL_WINDOW_HIDDEN),
                SDL_DestroyWindow);
            if (!bootstrap) {
                throw std::runtime_error(std::string("SDLWindowSystem Vulkan bootstrap failed: ") + SDL_GetError());
            }

            uint32_t ext_count = 0;
            if (!SDL_Vulkan_GetInstanceExtensions(bootstrap.get(), &ext_count, nullptr)) {
                throw std::runtime_error(std::string("SDL_Vulkan_GetInstanceExtensions(count) failed: ") +
                                         SDL_GetError());
            }
            std::vector<const char*> extensions(ext_count);
            if (!SDL_Vulkan_GetInstanceExtensions(bootstrap.get(), &ext_count, extensions.data())) {
                throw std::runtime_error(std::string("SDL_Vulkan_GetInstanceExtensions(list) failed: ") +
                                         SDL_GetError());
            }

            tgfx::VulkanDeviceCreateInfo info;
            info.pipeline_storage = tgfx::vulkan_pipeline_storage_from_environment();
            const char* validation_env = std::getenv("TGFX2_VULKAN_VALIDATION");
            info.enable_validation = (validation_env && validation_env[0] == '1');
            info.instance_extensions = extensions;
            info.presentation_probe_surface_factory = [window = bootstrap.get()](VkInstance instance) {
                VkSurfaceKHR surface = VK_NULL_HANDLE;
                if (!SDL_Vulkan_CreateSurface(window, instance, &surface)) {
                    throw std::runtime_error(std::string("SDL_Vulkan_CreateSurface(probe) failed: ") + SDL_GetError());
                }
                return surface;
            };
            impl_->prepared_device = std::make_unique<tgfx::VulkanRenderDevice>(info);
#ifdef TERMIN_WINDOW_WAYLAND_READER
            impl_->reader = WaylandEventReader::start(bootstrap.get());
#endif
        }
#endif
#ifdef TGFX2_HAS_D3D11
        else if (impl_->backend == tgfx::BackendType::D3D11) {
            impl_->prepared_device = std::make_unique<tgfx::D3D11RenderDevice>();
        }
#endif
        else {
            throw std::runtime_error("SDLWindowSystem: unsupported backend");
        }
    }

    SDLWindowSystem::~SDLWindowSystem() {
        if (!impl_)
            return;
        if (impl_->live_windows != 0) {
            tc_log_error("[SDLWindowSystem] destroyed with %zu live presentation window(s)", impl_->live_windows);
            // Do not pretend recovery is possible: live windows still contain
            // non-owning device/system references. Their owner violated the
            // WindowedGraphicsSession lifetime contract.
            impl_->abandon_bootstrap_resources();
            return;
        }
        // A host created through create_graphics_host() is externally owned and
        // must already be closed by the session. A merely prepared device is
        // still ours and must die before the GL bootstrap context. Impl repeats
        // this idempotently so partially constructed systems receive the same
        // teardown order during stack unwinding.
        impl_->release_bootstrap_resources();
    }

    std::unique_ptr<tgfx::GraphicsHost> SDLWindowSystem::create_graphics_host() {
        if (impl_->closed || !impl_->prepared_device || impl_->graphics_host) {
            throw std::logic_error("SDLWindowSystem::create_graphics_host requires one fresh prepared device");
        }
        auto graphics = tgfx::GraphicsHost::adopt_application_device(std::move(impl_->prepared_device));
        impl_->graphics_host = graphics.get();
        return graphics;
    }

    BackendWindowPtr SDLWindowSystem::create_window(tgfx::GraphicsHost& graphics, const WindowConfig& config) {
        if (impl_->closed || impl_->graphics_host != &graphics || graphics.is_closed()) {
            throw std::logic_error("SDLWindowSystem::create_window called after close");
        }
        return std::make_unique<SDLBackendWindow>(*this, graphics, config);
    }

    size_t SDLWindowSystem::live_window_count() const {
        return impl_->live_windows;
    }

    std::shared_ptr<WindowEventWake> SDLWindowSystem::wake_handle() {
        return impl_->wake;
    }

    void SDLWindowSystem::wait_events(std::optional<double> timeout) {
        if (impl_->closed || std::this_thread::get_id() != impl_->owner_thread) {
            tc_log_error("[SDLWindowSystem] wait requires an open system on its owner thread");
            throw std::logic_error("invalid SDL event wait owner/lifetime");
        }
        if (timeout && (!std::isfinite(*timeout) || *timeout < 0.0)) {
            tc_log_error("[SDLWindowSystem] invalid event wait timeout");
            throw std::invalid_argument("event wait timeout must be finite and nonnegative");
        }
        if (impl_->wake->consume())
            return;
        for (const auto& [id, queue] : window_event_queues()) {
            (void)id;
            if (!queue->empty())
                return;
        }
        SDL_Event event{};
        SDL_ClearError();
        const int milliseconds = timeout
            ? static_cast<int>(std::min(std::ceil(*timeout * 1000.0),
                                        static_cast<double>(std::numeric_limits<int>::max()))) : -1;
        if (SDL_WaitEventTimeout(&event, milliseconds)) {
            route_window_event(event);
        } else if (*SDL_GetError()) {
            tc_log_error("[SDLWindowSystem] event wait failed: %s", SDL_GetError());
            throw std::runtime_error(std::string("SDL event wait failed: ") + SDL_GetError());
        }
    }

    void SDLWindowSystem::close(tgfx::GraphicsHost& graphics) {
        if (impl_->closed)
            return;
        if (impl_->live_windows != 0) {
            throw std::logic_error("SDLWindowSystem::close requires all presentation windows to be closed");
        }
        if (impl_->graphics_host != &graphics) {
            throw std::invalid_argument("SDLWindowSystem::close received a different GraphicsHost");
        }
        graphics.close();
        impl_->wake->close();
        impl_->graphics_host = nullptr;
        impl_->release_bootstrap_resources();
        impl_->closed = true;
    }

    void SDLWindowSystem::register_window() {
        ++impl_->live_windows;
    }

    void SDLWindowSystem::unregister_window() {
        if (impl_->live_windows == 0) {
            tc_log_error("[SDLWindowSystem] presentation window count underflow");
            return;
        }
        --impl_->live_windows;
    }

    // ---------------------------------------------------------------------------
    // Presentation window
    // ---------------------------------------------------------------------------

    SDLBackendWindow::SDLBackendWindow(SDLWindowSystem& window_system,
                                       tgfx::GraphicsHost& graphics,
                                       const std::string& title,
                                       int width,
                                       int height,
                                       tgfx::PresentationMode presentation_mode)
        : SDLBackendWindow(window_system, graphics, WindowConfig{title, width, height, presentation_mode}) {}

    SDLBackendWindow::SDLBackendWindow(SDLWindowSystem& window_system,
                                       tgfx::GraphicsHost& graphics,
                                       const WindowConfig& config)
        : impl_(std::make_unique<Impl>()) {
        const auto presentation_mode = config.presentation_mode;
        impl_->window_system = &window_system;
        impl_->graphics_host = &graphics;
        impl_->backend = graphics.device().backend_type();
        impl_->requested_presentation_mode = presentation_mode;
        impl_->presentation_mode = presentation_mode;
        impl_->device_ref = &graphics.device();
        configure_sdl_window_hints();

        int position = SDL_WINDOWPOS_UNDEFINED;
        if (config.monitor_index) {
            const int index = *config.monitor_index;
            if (index < 0 || index >= SDL_GetNumVideoDisplays()) {
                throw std::invalid_argument("Monitor index out of range: " + std::to_string(index));
            }
            position = SDL_WINDOWPOS_CENTERED_DISPLAY(index);
            if (!config.fullscreen && std::strcmp(SDL_GetCurrentVideoDriver(), "wayland") == 0) {
                tc_log_warn("Wayland compositor controls windowed placement; use --fullscreen to target a monitor");
            }
        }
        const auto create_window = [&](Uint32 flags) {
            if (config.fullscreen) {
                flags |= SDL_WINDOW_FULLSCREEN_DESKTOP;
            }
#ifdef TERMIN_WINDOW_WAYLAND_READER
            auto* reader = window_system.impl_->reader.get();
            std::unique_lock<std::timed_mutex> guard;
            if (reader)
                guard = reader->guard_window_creation();
#endif
            window_ = SDL_CreateWindow(config.title.c_str(), position, position, config.width, config.height, flags);
#ifdef TERMIN_WINDOW_WAYLAND_READER
            if (reader) {
                guard.unlock();
                reader->check_connection();
            }
#endif
        };

        try {
            if (impl_->backend == tgfx::BackendType::OpenGL) {
#ifdef TGFX2_HAS_OPENGL
                Uint32 flags = SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_SHOWN | SDL_WINDOW_ALLOW_HIGHDPI;
                create_window(flags);
                if (!window_) {
                    throw std::runtime_error(std::string("SDL_CreateWindow(OpenGL) failed: ") + SDL_GetError());
                }
                if (SDL_GL_MakeCurrent(window_, window_system.impl_->gl_context) != 0) {
                    throw std::runtime_error(std::string("SDL_GL_MakeCurrent(window) failed: ") + SDL_GetError());
                }
                const int swap_interval = presentation_mode == tgfx::PresentationMode::VSync ? 1 : 0;
                if (SDL_GL_SetSwapInterval(swap_interval) != 0) {
                    tc_log_warn("SDLBackendWindow: SDL_GL_SetSwapInterval(%d) is unsupported: %s",
                                swap_interval,
                                SDL_GetError());
                }
                const int applied_swap_interval = SDL_GL_GetSwapInterval();
                impl_->presentation_mode =
                    applied_swap_interval == 0 ? tgfx::PresentationMode::Immediate : tgfx::PresentationMode::VSync;
#else
                throw std::runtime_error("SDLBackendWindow: OpenGL backend not compiled");
#endif
            }
#ifdef TGFX2_HAS_VULKAN
            else if (impl_->backend == tgfx::BackendType::Vulkan) {
                Uint32 flags = SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_SHOWN | SDL_WINDOW_ALLOW_HIGHDPI;
                create_window(flags);
                if (!window_) {
                    throw std::runtime_error(std::string("SDL_CreateWindow(Vulkan) failed: ") + SDL_GetError());
                }

                auto* vk_dev = static_cast<tgfx::VulkanRenderDevice*>(impl_->device_ref);
                VkSurfaceKHR surf = VK_NULL_HANDLE;
                if (!SDL_Vulkan_CreateSurface(window_, vk_dev->instance(), &surf)) {
                    SDL_DestroyWindow(window_);
                    window_ = nullptr;
                    throw std::runtime_error(std::string("SDL_Vulkan_CreateSurface(window) failed: ") + SDL_GetError());
                }
                impl_->surface = surf;

                int fb_w = 0, fb_h = 0;
                SDL_Vulkan_GetDrawableSize(window_, &fb_w, &fb_h);
                impl_->swapchain = std::make_unique<tgfx::VulkanSwapchain>(
                    *vk_dev, surf, static_cast<uint32_t>(fb_w), static_cast<uint32_t>(fb_h), impl_->presentation_mode);
#ifdef TERMIN_WINDOW_HAS_WAYLAND
                if (impl_->presentation_mode == tgfx::PresentationMode::VSync)
                    impl_->wayland_frame.attach(window_, window_system.wake_handle());
#endif
            }
#endif
#ifdef TGFX2_HAS_D3D11
            else if (impl_->backend == tgfx::BackendType::D3D11) {
                Uint32 flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_SHOWN | SDL_WINDOW_ALLOW_HIGHDPI;
                create_window(flags);
                if (!window_) {
                    throw std::runtime_error(std::string("SDL_CreateWindow(D3D11) failed: ") + SDL_GetError());
                }

                int fb_w = 0, fb_h = 0;
                get_sdl_window_size_in_pixels(window_, &fb_w, &fb_h);
                if (fb_w <= 0 || fb_h <= 0) {
                    fb_w = config.width;
                    fb_h = config.height;
                }
                auto* d3d_dev = static_cast<tgfx::D3D11RenderDevice*>(impl_->device_ref);
                impl_->d3d11_swapchain = std::make_unique<tgfx::D3D11Swapchain>(*d3d_dev,
                                                                                get_sdl_hwnd(window_),
                                                                                static_cast<uint32_t>(fb_w),
                                                                                static_cast<uint32_t>(fb_h),
                                                                                impl_->requested_presentation_mode);
                impl_->presentation_mode = impl_->d3d11_swapchain->presentation_mode();
            }
#endif
            else {
                SDL_DestroyWindow(window_);
                window_ = nullptr;
                throw std::runtime_error("SDLBackendWindow: unsupported backend");
            }
            register_window_event_queue(window_, impl_->pending_events);
            window_system.register_window();
        } catch (...) {
#ifdef TGFX2_HAS_D3D11
            impl_->d3d11_swapchain.reset();
#endif
#ifdef TGFX2_HAS_VULKAN
            impl_->swapchain.reset();
            if (impl_->surface != VK_NULL_HANDLE) {
                auto* vk_dev = static_cast<tgfx::VulkanRenderDevice*>(impl_->device_ref);
                vkDestroySurfaceKHR(vk_dev->instance(), impl_->surface, nullptr);
                impl_->surface = VK_NULL_HANDLE;
            }
#endif
            if (window_) {
                window_system.impl_->destroy_presentation_window(window_);
                window_ = nullptr;
            }
            impl_->device_ref = nullptr;
            impl_->graphics_host = nullptr;
            impl_->window_system = nullptr;
            throw;
        }
    }

    tgfx::GraphicsHost& SDLBackendWindow::graphics_host() const {
        if (!impl_ || !impl_->graphics_host || impl_->graphics_host->is_closed()) {
            throw std::logic_error("SDLBackendWindow: graphics host is unavailable");
        }
        return *impl_->graphics_host;
    }

    void SDLBackendWindow::maximize() {
        if (window_) {
            SDL_MaximizeWindow(window_);
        }
    }

    void SDLBackendWindow::set_title(const std::string& title) {
        if (window_) {
            SDL_SetWindowTitle(window_, title.c_str());
        }
    }

    void SDLBackendWindow::set_size(int width, int height) {
        if (window_ && width > 0 && height > 0) {
            SDL_SetWindowSize(window_, width, height);
        }
    }

    void SDLBackendWindow::set_icon_bmp(const std::string& path) {
        if (!window_) {
            tc_log_error("[SDLBackendWindow] cannot set icon on a closed window");
            throw std::runtime_error("SDLBackendWindow::set_icon_bmp: window is closed");
        }

        std::unique_ptr<SDL_Surface, decltype(&SDL_FreeSurface)> icon(SDL_LoadBMP(path.c_str()), SDL_FreeSurface);
        if (!icon) {
            const std::string message = "SDLBackendWindow::set_icon_bmp failed for '" + path + "': " + SDL_GetError();
            tc_log_error("[SDLBackendWindow] %s", message.c_str());
            throw std::runtime_error(message);
        }

        SDL_SetWindowIcon(window_, icon.get());
    }

    void SDLBackendWindow::set_fullscreen(bool enabled) {
        if (!window_) {
            return;
        }
        const Uint32 flags = enabled ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0;
        if (SDL_SetWindowFullscreen(window_, flags) != 0) {
            tc_log(TC_LOG_ERROR, "[BackendWindow] SDL_SetWindowFullscreen failed: %s", SDL_GetError());
        }
    }

    void SDLBackendWindow::set_text_input_enabled(bool enabled) {
        if (enabled == text_input_enabled_)
            return;
        text_input_enabled_ = enabled;
        size_t& users = text_input_user_count();
        if (enabled) {
            if (users++ == 0)
                SDL_StartTextInput();
            return;
        }
        if (users > 0 && --users == 0)
            SDL_StopTextInput();
    }

    bool SDLBackendWindow::software_cursor() const {
        return impl_->cursor.enabled;
    }

    void SDLBackendWindow::set_software_cursor(bool enabled) {
        if (!window_ || enabled == impl_->cursor.enabled)
            return;
        impl_->cursor.enabled = enabled;
        impl_->cursor.sync_visibility(window_);
        if (!enabled && SDL_GetMouseFocus() == window_)
            set_cursor(impl_->cursor.shape);
    }

    void SDLBackendWindow::register_cursor_image(const std::string& name, int width, int height,
                                                 std::span<const uint8_t> rgba, int hot_x, int hot_y) {
        impl_->cursor.register_image(name, width, height, rgba, hot_x, hot_y);
    }

    void SDLBackendWindow::set_cursor_image(const std::string& name) {
        impl_->cursor.select_image(name);
    }

    void SDLBackendWindow::set_cursor(WindowCursor cursor) {
        static constexpr std::array<SDL_SystemCursor, 9> sdl_cursors{
            SDL_SYSTEM_CURSOR_ARROW,
            SDL_SYSTEM_CURSOR_IBEAM,
            SDL_SYSTEM_CURSOR_HAND,
            SDL_SYSTEM_CURSOR_CROSSHAIR,
            SDL_SYSTEM_CURSOR_SIZEALL,
            SDL_SYSTEM_CURSOR_SIZEWE,
            SDL_SYSTEM_CURSOR_SIZENS,
            SDL_SYSTEM_CURSOR_SIZENWSE,
            SDL_SYSTEM_CURSOR_SIZENESW,
        };
        const size_t index = static_cast<size_t>(cursor);
        if (index >= sdl_cursors.size()) {
            tc_log_error("[SDLBackendWindow] invalid cursor value: %zu", index);
            return;
        }
        impl_->cursor.shape = cursor;
        if (impl_->cursor.enabled)
            return;
        SDL_Cursor*& handle = system_cursor_store().cursors[index];
        if (!handle) {
            handle = SDL_CreateSystemCursor(sdl_cursors[index]);
            if (!handle) {
                tc_log_error("[SDLBackendWindow] SDL_CreateSystemCursor failed: %s", SDL_GetError());
                return;
            }
        }
        SDL_SetCursor(handle);
    }

    std::string SDLBackendWindow::clipboard_text() const {
        if (SDL_HasClipboardText() != SDL_TRUE)
            return {};
        char* text = SDL_GetClipboardText();
        if (!text) {
            tc_log_error("[SDLBackendWindow] SDL_GetClipboardText failed: %s", SDL_GetError());
            return {};
        }
        std::string result(text);
        SDL_free(text);
        return result;
    }

    bool SDLBackendWindow::set_clipboard_text(const std::string& text) {
        if (SDL_SetClipboardText(text.c_str()) == 0)
            return true;
        tc_log_error("[SDLBackendWindow] SDL_SetClipboardText failed: %s", SDL_GetError());
        return false;
    }

    void SDLBackendWindow::set_always_on_top(bool enabled) {
        if (!window_) {
            return;
        }
#if SDL_VERSION_ATLEAST(2, 0, 16)
        SDL_SetWindowAlwaysOnTop(window_, enabled ? SDL_TRUE : SDL_FALSE);
#else
        (void)enabled;
#endif
    }

    void SDLBackendWindow::close() {
        // Idempotent teardown — callers (both the dtor and Python
        // `window.close()`) can invoke this without checking state first.
        if (!window_ && !impl_->device_ref) {
            return;
        }
        set_text_input_enabled(false);
        unregister_window_event_queue(window_);
#ifdef TERMIN_WINDOW_HAS_WAYLAND
        impl_->wayland_frame.cancel();
#endif
        impl_->pending_events.clear();
        if (impl_->device_ref) {
            impl_->device_ref->wait_idle();
            impl_->cursor.close(window_, *impl_->device_ref);
        }
        impl_->release_presentation_texture();

        // Teardown only this window's presentation resources. The shared device
        // and context belong to SDLWindowSystem and remain available to every
        // other window regardless of creation or destruction order.
#ifdef TGFX2_HAS_D3D11
        if (impl_->d3d11_swapchain) {
            if (impl_->device_ref) {
                impl_->device_ref->wait_idle();
            }
            impl_->d3d11_swapchain.reset();
        }
#endif
#ifdef TGFX2_HAS_VULKAN
        if (impl_->swapchain) {
            if (impl_->device_ref) {
                impl_->device_ref->wait_idle();
            }
            impl_->swapchain.reset();
        }
        if (impl_->surface != VK_NULL_HANDLE && impl_->device_ref) {
            auto* vk_dev = static_cast<tgfx::VulkanRenderDevice*>(impl_->device_ref);
            vkDestroySurfaceKHR(vk_dev->instance(), impl_->surface, nullptr);
            impl_->surface = VK_NULL_HANDLE;
        }
#endif
        impl_->device_ref = nullptr;
        impl_->graphics_host = nullptr;
        if (window_) {
            impl_->window_system->impl_->destroy_presentation_window(window_);
            window_ = nullptr;
        }
        if (impl_->window_system) {
            impl_->window_system->unregister_window();
            impl_->window_system = nullptr;
        }
        should_close_ = true;
    }

    SDLBackendWindow::~SDLBackendWindow() {
        close();
    }

    // ---------------------------------------------------------------------------
    // Accessors
    // ---------------------------------------------------------------------------

    tgfx::BackendType SDLBackendWindow::backend_type() const {
        return impl_->backend;
    }

    tgfx::PresentationMode SDLBackendWindow::requested_presentation_mode() const {
        return impl_->requested_presentation_mode;
    }

    tgfx::PresentationMode SDLBackendWindow::presentation_mode() const {
        return impl_->presentation_mode;
    }

    std::pair<int, int> SDLBackendWindow::framebuffer_size() const {
        if (!window_)
            return {0, 0};
        int w = 0, h = 0;
        if (impl_->backend == tgfx::BackendType::OpenGL) {
            SDL_GL_GetDrawableSize(window_, &w, &h);
        }
#ifdef TGFX2_HAS_VULKAN
        else if (impl_->backend == tgfx::BackendType::Vulkan) {
            SDL_Vulkan_GetDrawableSize(window_, &w, &h);
            // VkSurfaceCapabilitiesKHR::currentExtent is the physical
            // presentation extent when fixed. KDE Wayland can report a
            // different SDL drawable size persistently; expose the Vulkan
            // extent so render targets and DPI metadata follow the surface.
            if (impl_->swapchain && impl_->swapchain->surface_extent_authoritative()) {
                w = static_cast<int>(impl_->swapchain->width());
                h = static_cast<int>(impl_->swapchain->height());
            }
        }
#endif
        else {
            get_sdl_window_size_in_pixels(window_, &w, &h);
        }
        return {w, h};
    }

    std::pair<int, int> SDLBackendWindow::window_size() const {
        if (!window_)
            return {0, 0};
        int width = 0;
        int height = 0;
        SDL_GetWindowSize(window_, &width, &height);
        return {width, height};
    }

    float SDLBackendWindow::content_scale() const {
        const auto [logical_width, logical_height] = window_size();
        const auto [pixel_width, pixel_height] = framebuffer_size();
        if (logical_width <= 0 || logical_height <= 0 || pixel_width <= 0 || pixel_height <= 0) {
            return 1.0f;
        }

        // The two ratios can differ by a pixel after fractional desktop scaling.
        // Average them, then quantize to 1/64 so ordinary resizes do not produce
        // spurious scale changes while 1.25/1.5/1.75 remain exact.
        const double horizontal = static_cast<double>(pixel_width) / static_cast<double>(logical_width);
        const double vertical = static_cast<double>(pixel_height) / static_cast<double>(logical_height);
        const double quantized = std::round((horizontal + vertical) * 32.0) / 64.0;
        return quantized > 0.0 ? static_cast<float>(quantized) : 1.0f;
    }

    // ---------------------------------------------------------------------------
    // Events
    // ---------------------------------------------------------------------------

    bool SDLBackendWindow::poll_event(WindowEvent& out_event) {
        SDL_Event ev;
        while (next_window_event(window_, impl_->pending_events, ev)) {
            if (ev.type == SDL_QUIT) {
                should_close_ = true;
                out_event = {};
                out_event.type = WindowEventType::CloseRequested;
                return true;
            }

            const uint32_t own_window_id = window_ ? SDL_GetWindowID(window_) : 0;
            const uint32_t ev_window_id = event_window_id(ev);
            if (ev_window_id != 0 && own_window_id != 0 && ev_window_id != own_window_id) {
                continue;
            }

            if (ev.type == SDL_WINDOWEVENT && ev.window.event == SDL_WINDOWEVENT_CLOSE) {
                should_close_ = true;
                out_event = {};
                out_event.type = WindowEventType::CloseRequested;
                return true;
            }

            out_event = {};
            switch (ev.type) {
            case SDL_WINDOWEVENT:
                if (ev.window.event == SDL_WINDOWEVENT_ENTER || ev.window.event == SDL_WINDOWEVENT_LEAVE) {
                    impl_->cursor.sync_visibility(window_);
                    out_event.type = WindowEventType::PresentationChanged;
                    return true;
                }
#ifdef TERMIN_WINDOW_HAS_WAYLAND
                // Unmapping a surface may discard its last commit. Do not
                // wait for that callback before the first frame after remap.
                if (ev.window.event == SDL_WINDOWEVENT_HIDDEN || ev.window.event == SDL_WINDOWEVENT_MINIMIZED)
                    impl_->wayland_frame.cancel();
#endif
                if (ev.window.event == SDL_WINDOWEVENT_EXPOSED ||
                    ev.window.event == SDL_WINDOWEVENT_MINIMIZED ||
                    ev.window.event == SDL_WINDOWEVENT_RESTORED ||
                    ev.window.event == SDL_WINDOWEVENT_SHOWN ||
                    ev.window.event == SDL_WINDOWEVENT_HIDDEN) {
                    out_event.type = WindowEventType::PresentationChanged;
                    return true;
                }
                if (ev.window.event == SDL_WINDOWEVENT_FOCUS_LOST) {
                    out_event.type = WindowEventType::FocusLost;
                    return true;
                }
#if SDL_VERSION_ATLEAST(2, 0, 18)
                if (ev.window.event == SDL_WINDOWEVENT_DISPLAY_CHANGED) {
                    out_event.type = WindowEventType::DisplayScaleChanged;
                    const auto [logical_width, logical_height] = window_size();
                    const auto [pixel_width, pixel_height] = framebuffer_size();
                    out_event.resize.width = logical_width;
                    out_event.resize.height = logical_height;
                    out_event.resize.framebuffer_width = pixel_width;
                    out_event.resize.framebuffer_height = pixel_height;
                    out_event.resize.content_scale = content_scale();
                    return true;
                }
#endif
                if (ev.window.event != SDL_WINDOWEVENT_RESIZED && ev.window.event != SDL_WINDOWEVENT_SIZE_CHANGED) {
                    continue;
                }
                out_event.type = WindowEventType::Resized;
                out_event.resize.width = ev.window.data1;
                out_event.resize.height = ev.window.data2;
                {
                    const auto [width, height] = framebuffer_size();
                    out_event.resize.framebuffer_width = width;
                    out_event.resize.framebuffer_height = height;
                }
                out_event.resize.content_scale = content_scale();
                return true;

            case SDL_MOUSEMOTION:
                out_event.type = WindowEventType::PointerMoved;
                out_event.pointer.logical_position = {static_cast<float>(ev.motion.x), static_cast<float>(ev.motion.y)};
                break;

            case SDL_MOUSEBUTTONDOWN:
            case SDL_MOUSEBUTTONUP:
                out_event.type = ev.type == SDL_MOUSEBUTTONDOWN ? WindowEventType::PointerButtonPressed
                                                                : WindowEventType::PointerButtonReleased;
                out_event.pointer.logical_position = {static_cast<float>(ev.button.x), static_cast<float>(ev.button.y)};
                out_event.pointer.button = translate_pointer_button(ev.button.button);
                out_event.pointer.clicks = ev.button.clicks;
                break;

            case SDL_MOUSEWHEEL: {
                out_event.type = WindowEventType::PointerWheel;
                int x = 0;
                int y = 0;
                SDL_GetMouseState(&x, &y);
                out_event.pointer.logical_position = {static_cast<float>(x), static_cast<float>(y)};
                const float direction = ev.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -1.0f : 1.0f;
                out_event.pointer.wheel_x = direction * static_cast<float>(ev.wheel.x);
                out_event.pointer.wheel_y = direction * static_cast<float>(ev.wheel.y);
                break;
            }

            case SDL_KEYDOWN:
            case SDL_KEYUP:
                out_event.type = ev.type == SDL_KEYDOWN ? WindowEventType::KeyPressed : WindowEventType::KeyReleased;
                out_event.key.key = translate_key(ev.key.keysym.scancode);
                out_event.key.native_key = static_cast<int32_t>(ev.key.keysym.sym);
                out_event.key.native_scancode = static_cast<int32_t>(ev.key.keysym.scancode);
                out_event.key.modifiers = translate_modifiers(static_cast<SDL_Keymod>(ev.key.keysym.mod));
                out_event.key.repeat = ev.key.repeat != 0;
                return true;

            case SDL_TEXTINPUT:
                out_event.type = WindowEventType::TextInput;
                {
                    const size_t length = std::min(std::strlen(ev.text.text), out_event.text.utf8.size() - 1);
                    std::copy_n(ev.text.text, length, out_event.text.utf8.data());
                    out_event.text.utf8[length] = '\0';
                }
                return true;

            case SDL_DROPFILE: {
                out_event.type = WindowEventType::FileDropped;
                if (ev.drop.file) {
                    out_event.file_drop.path = ev.drop.file;
                    SDL_free(ev.drop.file);
                }
                int x = 0;
                int y = 0;
                SDL_GetMouseState(&x, &y);
                out_event.file_drop.logical_position = {static_cast<float>(x), static_cast<float>(y)};
                out_event.file_drop.modifiers = translate_modifiers(SDL_GetModState());
                return true;
            }

            default:
                continue;
            }

            out_event.pointer.modifiers = translate_modifiers(SDL_GetModState());
            const auto [window_width, window_height] = window_size();
            const auto [framebuffer_width, framebuffer_height] = framebuffer_size();
            out_event.pointer.framebuffer_position = out_event.pointer.logical_position;
            if (window_width > 0 && window_height > 0) {
                out_event.pointer.framebuffer_position.x *=
                    static_cast<float>(framebuffer_width) / static_cast<float>(window_width);
                out_event.pointer.framebuffer_position.y *=
                    static_cast<float>(framebuffer_height) / static_cast<float>(window_height);
            }
            return true;
        }
        return false;
    }

    // ---------------------------------------------------------------------------
    // Present
    // ---------------------------------------------------------------------------

    bool SDLBackendWindow::presentable() const {
#ifdef TERMIN_WINDOW_HAS_WAYLAND
        if (impl_->wayland_frame.pending())
            return false;
#endif
        return window_ && !(SDL_GetWindowFlags(window_) & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_HIDDEN)) &&
               BackendWindow::presentable();
    }

    void SDLBackendWindow::wait_for_events(double timeout) {
        impl_->window_system->wait_events(timeout);
    }

    std::optional<PresentationTiming> SDLBackendWindow::take_presentation_timing() {
#ifdef TERMIN_WINDOW_HAS_WAYLAND
        const auto interval = impl_->wayland_frame.take_ready_interval();
        if (window_ && interval) {
            SDL_DisplayMode mode{};
            const int index = SDL_GetWindowDisplayIndex(window_);
            if (index >= 0 && SDL_GetCurrentDisplayMode(index, &mode) == 0) {
                impl_->refresh_query_failed = false;
                if (mode.refresh_rate > 0)
                    return PresentationTiming{1.0 / mode.refresh_rate, *interval};
            } else if (!impl_->refresh_query_failed) {
                impl_->refresh_query_failed = true;
                tc_log_error("[SDLBackendWindow] Cannot query display mode: %s", SDL_GetError());
            }
        }
#endif
        return std::nullopt;
    }

    void SDLBackendWindow::present(tgfx::TextureHandle color_tex) {
        if (!impl_->device_ref || !window_)
            return;
#ifdef TERMIN_WINDOW_HAS_WAYLAND
        if (impl_->wayland_frame.pending())
            return;
#endif

        auto [w, h] = framebuffer_size();
        if (w <= 0 || h <= 0)
            return;

#ifdef TGFX2_HAS_VULKAN
        if (impl_->backend == tgfx::BackendType::Vulkan && impl_->swapchain &&
            impl_->swapchain->requested_extent_requires_recreate(static_cast<uint32_t>(w), static_cast<uint32_t>(h))) {
            impl_->swapchain->recreate(static_cast<uint32_t>(w), static_cast<uint32_t>(h));
        }
#endif
#ifdef TGFX2_HAS_D3D11
        if (impl_->backend == tgfx::BackendType::D3D11 && impl_->d3d11_swapchain &&
            (impl_->d3d11_swapchain->width() != static_cast<uint32_t>(w) ||
             impl_->d3d11_swapchain->height() != static_cast<uint32_t>(h))) {
            impl_->d3d11_swapchain->resize(static_cast<uint32_t>(w), static_cast<uint32_t>(h));
        }
#endif

        if (!impl_->ensure_presentation_texture(static_cast<uint32_t>(w), static_cast<uint32_t>(h)))
            return;

        tgfx::RenderContext2& output_context = impl_->graphics_host->context();
        const tgfx::TextureDesc presentation_desc =
            impl_->device_ref->texture_desc(impl_->presentation_texture);
        const bool low_precision_target = tgfx::is_rgba8_family(presentation_desc.format);
        const auto overlay = impl_->cursor.overlay(window_, *impl_->device_ref, w, h);
        bool transformed;
        {
            const tc::ProfilerScope scope("Presentation output transform (wall)");
            output_context.begin_frame();
            transformed = impl_->output_transform.record(
                output_context,
                color_tex,
                impl_->presentation_texture,
                tgfx::OutputTransformParams{
                    .sampled_input_encoding = tgfx::TextureEncoding::Linear,
                    .target_encoding = tgfx::texture_encoding_for_format(presentation_desc.format),
                    .dither = low_precision_target ? tgfx::OutputDitherMode::StableSpatial
                                                   : tgfx::OutputDitherMode::Disabled,
                    .target_rgb_bits = static_cast<uint8_t>(low_precision_target ? 8 : 0),
                    .overlay = overlay,
                });
            output_context.end_frame();
        }
        if (!transformed) {
            return;
        }
        [[maybe_unused]] const tgfx::TextureHandle presentation_texture = impl_->presentation_texture;

        if (impl_->backend == tgfx::BackendType::OpenGL) {
#ifdef TGFX2_HAS_OPENGL
            SDL_GLContext gl_ctx = impl_->window_system ? impl_->window_system->impl_->gl_context : nullptr;
            if (!gl_ctx) {
                tc_log(TC_LOG_ERROR, "[BackendWindow] present: no GL context");
                return;
            }
            if (SDL_GL_MakeCurrent(window_, gl_ctx) != 0) {
                tc_log_error("[BackendWindow] present: SDL_GL_MakeCurrent failed: %s", SDL_GetError());
                return;
            }

            auto* gl_dev = static_cast<tgfx::OpenGLRenderDevice*>(impl_->device_ref);
            gl_dev->present_to_default_framebuffer(presentation_texture, w, h);
            SDL_GL_SwapWindow(window_);
#endif
        }
#ifdef TGFX2_HAS_VULKAN
        else if (impl_->backend == tgfx::BackendType::Vulkan) {
            tgfx::VulkanSwapchain* sc = impl_->swapchain.get();
            if (!sc) {
                tc_log(TC_LOG_ERROR, "[BackendWindow] present: no Vulkan swapchain");
                return;
            }

#ifdef TERMIN_WINDOW_HAS_WAYLAND
            impl_->wayland_frame.request();
#endif
            if (sc->compose_and_present(presentation_texture)) {
#ifdef TERMIN_WINDOW_HAS_WAYLAND
                // Acquire/present can fail before the surface is committed.
                impl_->wayland_frame.cancel();
#endif
                // OUT_OF_DATE / SUBOPTIMAL after present — schedule
                // recreate for next frame by resampling current size.
                int nw = 0, nh = 0;
                SDL_Vulkan_GetDrawableSize(window_, &nw, &nh);
                sc->recreate(static_cast<uint32_t>(nw), static_cast<uint32_t>(nh));
            }
        }
#endif
#ifdef TGFX2_HAS_D3D11
        else if (impl_->backend == tgfx::BackendType::D3D11) {
            tgfx::D3D11Swapchain* sc = impl_->d3d11_swapchain.get();
            if (!sc) {
                tc_log(TC_LOG_ERROR, "[BackendWindow] present: no D3D11 swapchain");
                return;
            }

            if (!sc->compose_and_present(presentation_texture)) {
                tc_log(TC_LOG_ERROR, "[BackendWindow] present: D3D11 present failed");
            }
        }
#endif
    }

} // namespace termin
