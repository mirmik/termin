#include "tgfx2/opengl/gl_platform_operations.hpp"
#include "tgfx2/opengl/opengl_render_device.hpp"

#include <cstring>
#include <sstream>
#include <stdexcept>
#include <utility>
#include <vector>

#include <tcbase/tc_log.hpp>

#ifndef GL_UPPER_LEFT
#define GL_UPPER_LEFT 0x8CA2
#endif
#ifndef GL_ZERO_TO_ONE
#define GL_ZERO_TO_ONE 0x935F
#endif
#ifndef GL_CLIP_ORIGIN
#define GL_CLIP_ORIGIN 0x935C
#endif
#ifndef GL_CLIP_DEPTH_MODE
#define GL_CLIP_DEPTH_MODE 0x935D
#endif

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace {
    template <class T> T gl_proc(const char* name) {
        PROC proc = wglGetProcAddress(name);
        if (!proc || proc == reinterpret_cast<PROC>(1) || proc == reinterpret_cast<PROC>(2) ||
            proc == reinterpret_cast<PROC>(3) || proc == reinterpret_cast<PROC>(-1)) {
            return nullptr;
        }
        return reinterpret_cast<T>(proc);
    }

    using ClipControlProc = void(APIENTRY*)(GLenum, GLenum);
    ClipControlProc clip_control_proc = nullptr;

    bool load_clip_control() {
        if (!clip_control_proc)
            clip_control_proc = gl_proc<ClipControlProc>("glClipControl");
        return clip_control_proc != nullptr;
    }
} // namespace
#elif !defined(__EMSCRIPTEN__)
#include <dlfcn.h>
extern "C" void glClipControl(GLenum origin, GLenum depth);
namespace {
    template <class T> T gl_proc(const char* name) {
        return reinterpret_cast<T>(dlsym(RTLD_DEFAULT, name));
    }
} // namespace
#endif

namespace tgfx {

    namespace {
        const char* tier_name(const GlFeatureSet& features) {
            return gl_feature_tier_name(features.tier);
        }
    } // namespace

#if defined(__EMSCRIPTEN__)
    // WebGL links GLSL ES through the browser. No desktop shader queries.
    struct GlPlatformOperations::VaryingQuery {};

    GlPlatformOperations::GlPlatformOperations(const GlFeatureSet& features) : features_(features) {}

    bool GlPlatformOperations::validate_varyings(GLShaderModule&, GLShaderModule&, std::string&) const {
        return true;
    }
#else
    namespace {
        bool has_extension(const char* expected) {
            if (!glGetStringi)
                return false;
            GLint count = 0;
            glGetIntegerv(GL_NUM_EXTENSIONS, &count);
            for (GLint index = 0; index < count; ++index) {
                const auto* extension = reinterpret_cast<const char*>(
                    glGetStringi(GL_EXTENSIONS, static_cast<GLuint>(index)));
                if (extension && std::strcmp(extension, expected) == 0)
                    return true;
            }
            return false;
        }

        struct TemporaryProgram {
            GLuint id = glCreateProgram();
            ~TemporaryProgram() {
                glDeleteProgram(id);
            }
        };

        // Some GL 3.3 linkers (including NVIDIA 595) silently widen vec3 to
        // vec4 even under glValidateProgram. Probe once per device so only
        // affected implementations pay for separate stage reflection.
        bool links_mismatched_varyings() {
            TemporaryProgram probe;
            const auto attach = [&](GLenum stage, const char* source) {
                GLuint shader = glCreateShader(stage);
                glShaderSource(shader, 1, &source, nullptr);
                glCompileShader(shader);
                GLint compiled = 0;
                glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
                if (compiled)
                    glAttachShader(probe.id, shader);
                glDeleteShader(shader);
                return compiled != 0;
            };
            if (!attach(GL_VERTEX_SHADER,
                        "#version 330\nout vec3 v; void main(){v=vec3(1); gl_Position=vec4(0,0,0,1);}") ||
                !attach(GL_FRAGMENT_SHADER,
                        "#version 330\nin vec4 v; out vec4 color; void main(){color=v;}")) {
                tc::Log::error("OpenGL 3.3 varying validation probe failed to compile");
                return false;
            }
            glLinkProgram(probe.id);
            GLint linked = 0;
            glGetProgramiv(probe.id, GL_LINK_STATUS, &linked);
            return linked != 0;
        }

    } // namespace

    // The shared GLAD table stops at 3.3. These two ARB extensions are
    // optional, and the pointers belong to the current desktop GL context.
    struct GlPlatformOperations::VaryingQuery {
        using Parameter = void(GLAD_API_PTR*)(GLuint, GLenum, GLint);
        using Interface = void(GLAD_API_PTR*)(GLuint, GLenum, GLenum, GLint*);
        using Resource = void(GLAD_API_PTR*)(GLuint, GLenum, GLuint, GLsizei, const GLenum*, GLsizei, GLsizei*, GLint*);
        using Name = void(GLAD_API_PTR*)(GLuint, GLenum, GLuint, GLsizei, GLsizei*, GLchar*);
        Parameter parameter = gl_proc<Parameter>("glProgramParameteri");
        Interface query = gl_proc<Interface>("glGetProgramInterfaceiv");
        Resource resource = gl_proc<Resource>("glGetProgramResourceiv");
        Name name = gl_proc<Name>("glGetProgramResourceName");

        bool reflect(GLShaderModule& stage, std::string& error) const {
            if (stage.named_varyings)
                return true;
            constexpr GLenum program_separable = 0x8258;
            constexpr GLenum program_input = 0x92E3, program_output = 0x92E4;
            constexpr GLenum active_resources = 0x92F5, max_name_length = 0x92F6;
            constexpr GLenum type = 0x92FA, location = 0x930E;
            const GLenum iface = stage.stage == ShaderStage::Fragment ? program_input : program_output;
            TemporaryProgram program;
            parameter(program.id, program_separable, GL_TRUE);
            glAttachShader(program.id, stage.gl_shader);
            glLinkProgram(program.id);
            GLint linked = 0;
            glGetProgramiv(program.id, GL_LINK_STATUS, &linked);
            if (!linked) {
                GLint size = 0;
                glGetProgramiv(program.id, GL_INFO_LOG_LENGTH, &size);
                std::vector<char> log(size + 1);
                glGetProgramInfoLog(program.id, size, nullptr, log.data());
                error = "cannot reflect '" + stage.debug_name + "': " + log.data();
                return false;
            }

            GLint count = 0, capacity = 0;
            query(program.id, iface, active_resources, &count);
            query(program.id, iface, max_name_length, &capacity);
            std::vector<char> symbol(capacity);
            auto varyings = std::make_unique<GLShaderModule::Varyings>();
            for (GLint index = 0; index < count; ++index) {
                const GLenum properties[] = {type, location};
                GLint values[2]{};
                GLsizei read = 0;
                resource(program.id, iface, index, 2, properties, 2, &read, values);
                if (read != 2) {
                    error = "cannot read varying type in '" + stage.debug_name + "'";
                    return false;
                }
                // Explicit locations can match different names. Array sizes
                // here describe active elements, not the declaration.
                if (values[1] >= 0)
                    continue;
                GLsizei length = 0;
                name(program.id, iface, index, capacity, &length, symbol.data());
                if (!length) {
                    error = "cannot read varying name in '" + stage.debug_name + "'";
                    return false;
                }
                std::string key(symbol.data(), length);
                if (!key.starts_with("gl_"))
                    varyings->emplace(std::move(key), static_cast<GLenum>(values[0]));
            }
            stage.named_varyings = std::move(varyings);
            return true;
        }
    };

    GlPlatformOperations::GlPlatformOperations(const GlFeatureSet& features) : features_(features) {
        if (features.tier != GlFeatureTier::Constrained33 || !has_extension("GL_ARB_separate_shader_objects") ||
            !has_extension("GL_ARB_program_interface_query") || !links_mismatched_varyings())
            return;
        auto api = std::make_unique<VaryingQuery>();
        if (!api->parameter || !api->query || !api->resource || !api->name) {
            tc::Log::error("OpenGL 3.3 cannot load the advertised shader interface query functions");
            throw std::runtime_error("OpenGL 3.3 shader interface query is unavailable");
        }
        varying_query_ = std::move(api);
    }

    bool GlPlatformOperations::validate_varyings(GLShaderModule& producer, GLShaderModule& fragment,
                                                  std::string& error) const {
        if (!varying_query_)
            return true;
        if (!varying_query_->reflect(fragment, error))
            return false;
        if (fragment.named_varyings->empty())
            return true;
        if (!varying_query_->reflect(producer, error))
            return false;
        for (const auto& [name, input] : *fragment.named_varyings) {
            const auto output = producer.named_varyings->find(name);
            if (output != producer.named_varyings->end() && output->second != input) {
                std::ostringstream message;
                message << "varying '" << name << "' has incompatible types: output=0x" << std::hex
                        << output->second << " fragment input=0x" << input;
                error = message.str();
                return false;
            }
        }
        return true;
    }
#endif

    GlPlatformOperations::~GlPlatformOperations() = default;

    bool GlPlatformOperations::runtime_has_clip_control(uint32_t major, uint32_t minor) {
#if defined(__EMSCRIPTEN__)
        (void)major;
        (void)minor;
        return false;
#else
        const bool core_45 = major > 4 || (major == 4 && minor >= 5);
        if (!core_45 && !has_extension("GL_ARB_clip_control"))
            return false;
#if defined(_WIN32)
        return load_clip_control();
#else
        return true;
#endif
#endif
    }

    bool GlPlatformOperations::apply_clip_space_contract(std::string& error) const {
        error.clear();
        if (!features_.uses_clip_control)
            return true;

        for (GLenum stale = glGetError(); stale != GL_NO_ERROR; stale = glGetError()) {
            tc::Log::warn("GL clip-space setup observed a pre-existing error: 0x%04x",
                          static_cast<unsigned>(stale));
        }

#if defined(_WIN32)
        if (!load_clip_control()) {
            error = "wglGetProcAddress(glClipControl) failed";
            tc::Log::error("GL clip-space contract failed: %s", error.c_str());
            return false;
        }
        clip_control_proc(GL_UPPER_LEFT, GL_ZERO_TO_ONE);
#elif !defined(__EMSCRIPTEN__)
        glClipControl(GL_UPPER_LEFT, GL_ZERO_TO_ONE);
#else
        error = "clip-control is unavailable in WebGL 2";
        tc::Log::error("GL clip-space contract failed: %s", error.c_str());
        return false;
#endif

        const GLenum apply_error = glGetError();
        GLint origin = 0;
        GLint depth_mode = 0;
        glGetIntegerv(GL_CLIP_ORIGIN, &origin);
        glGetIntegerv(GL_CLIP_DEPTH_MODE, &depth_mode);
        const GLenum query_error = glGetError();
        if (apply_error == GL_NO_ERROR && query_error == GL_NO_ERROR && origin == GL_UPPER_LEFT &&
            depth_mode == GL_ZERO_TO_ONE) {
            return true;
        }

        std::ostringstream message;
        message << "apply_error=0x" << std::hex << static_cast<unsigned>(apply_error)
                << " query_error=0x" << static_cast<unsigned>(query_error) << " origin=0x"
                << static_cast<unsigned>(origin) << " depth_mode=0x" << static_cast<unsigned>(depth_mode);
        error = message.str();
        tc::Log::error("GL clip-space contract failed: %s", error.c_str());
        return false;
    }

    bool GlPlatformOperations::apply_polygon_mode(GLenum mode) const {
        if (features_.supports_polygon_mode) {
            glPolygonMode(GL_FRONT_AND_BACK, mode);
            return true;
        }
        // WebGL rasterization is permanently fill mode, so requesting Fill is
        // already satisfied without an entry-point call.
        if (mode == GL_FILL)
            return true;
        tc::Log::error("GL tier '%s' does not support polygon mode 0x%04x",
                       tier_name(features_),
                       static_cast<unsigned>(mode));
        return false;
    }

    bool GlPlatformOperations::draw_elements(GLenum topology,
                                              GLsizei index_count,
                                              GLenum index_type,
                                              const void* index_offset,
                                              GLint base_vertex) const {
        if (base_vertex == 0) {
            glDrawElements(topology, index_count, index_type, index_offset);
            return true;
        }
        if (!features_.supports_base_vertex_draws) {
            tc::Log::error("GL tier '%s' cannot draw with base_vertex=%d", tier_name(features_), base_vertex);
            return false;
        }
        glDrawElementsBaseVertex(topology, index_count, index_type, index_offset, base_vertex);
        return true;
    }

    bool GlPlatformOperations::draw_elements_instanced(GLenum topology,
                                                        GLsizei index_count,
                                                        GLenum index_type,
                                                        const void* index_offset,
                                                        GLsizei instance_count,
                                                        GLint base_vertex) const {
        if (base_vertex == 0) {
            glDrawElementsInstanced(topology, index_count, index_type, index_offset, instance_count);
            return true;
        }
        if (!features_.supports_base_vertex_draws) {
            tc::Log::error("GL tier '%s' cannot draw instanced with base_vertex=%d",
                           tier_name(features_),
                           base_vertex);
            return false;
        }
        glDrawElementsInstancedBaseVertex(
            topology, index_count, index_type, index_offset, instance_count, base_vertex);
        return true;
    }

    bool GlPlatformOperations::allocate_multisample_texture_2d(GLenum target,
                                                                GLsizei samples,
                                                                GLenum internal_format,
                                                                GLsizei width,
                                                                GLsizei height,
                                                                bool fixed_sample_locations) const {
        if (!features_.supports_multisample_textures) {
            tc::Log::error("GL tier '%s' does not support multisample texture allocation", tier_name(features_));
            return false;
        }
        glTexImage2DMultisample(target,
                                samples,
                                internal_format,
                                width,
                                height,
                                fixed_sample_locations ? GL_TRUE : GL_FALSE);
        return true;
    }

    bool GlPlatformOperations::issue_timestamp(GLuint query) const {
        if (!features_.supports_timestamp_queries) {
            tc::Log::error("GL tier '%s' does not support timestamp queries", tier_name(features_));
            return false;
        }
        glQueryCounter(query, GL_TIMESTAMP);
        return true;
    }

    bool GlPlatformOperations::read_timestamp(GLuint query,
                                               bool wait,
                                               uint64_t& timestamp,
                                               bool& available) const {
        timestamp = 0;
        available = false;
        if (!features_.supports_timestamp_queries) {
            tc::Log::error("GL tier '%s' does not support timestamp query results", tier_name(features_));
            return false;
        }
        if (!wait) {
            GLint ready = GL_FALSE;
            glGetQueryObjectiv(query, GL_QUERY_RESULT_AVAILABLE, &ready);
            if (ready != GL_TRUE)
                return true;
        }
        GLuint64 value = 0;
        glGetQueryObjectui64v(query, GL_QUERY_RESULT, &value);
        timestamp = static_cast<uint64_t>(value);
        available = true;
        return true;
    }

} // namespace tgfx
