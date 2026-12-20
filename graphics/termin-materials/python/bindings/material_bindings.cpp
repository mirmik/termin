#include "termin/materials/shader_parser.hpp"
#include "termin/materials/slang_vertex_inputs.hpp"
#include <termin/materials/bake_surface.hpp>
#include "tgfx/render_state.hpp"
#include <algorithm>
#include <cstring>
#include <memory>
#include <tuple>
#include <type_traits>
#include <nanobind/nanobind.h>
#include <nanobind/ndarray.h>
#include <nanobind/stl/optional.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/tuple.h>
#include <nanobind/stl/vector.h>
#include <tcbase/tc_log.hpp>
#include <termin/geom/color.hpp>
#include <termin/geom/vec2.hpp>
#include <tgfx/tgfx_material_handle.hpp>
#include <tgfx/tgfx_material_phase_handle.hpp>
#include <tgfx/tgfx_shader_handle.hpp>
#include <tgfx/tgfx_shader_program_edit.hpp>
extern "C" {
#include <tgfx/resources/tc_material_registry.h>
#include <tgfx/resources/tc_shader.h>
#include <tgfx/resources/tc_shader_abi.h>
}

namespace termin {

    namespace nb = nanobind;

    namespace {

        constexpr uint32_t STAGE_ALL_GRAPHICS =
            TC_SHADER_STAGE_VERTEX | TC_SHADER_STAGE_FRAGMENT | TC_SHADER_STAGE_GEOMETRY;

        void require_texture_record(const TcTexture& texture) {
            if (texture.is_pinned()) {
                tc::Log::error("Material bindings require a texture record, got a pinned version");
                throw nb::value_error("Cannot bind a pinned texture to a material");
            }
        }

        TcTexture require_tc_texture(nb::object value, const std::string& context) {
            if (nb::isinstance<TcTexture>(value)) {
                const auto& texture = nb::cast<const TcTexture&>(value);
                require_texture_record(texture);
                return texture;
            }
            tc::Log::error("%s expects TcTexture; asset-layer lookups must resolve to TcTexture", context.c_str());
            throw std::runtime_error(context + " expects TcTexture");
        }

        TcTexture optional_tc_texture(nb::object value, const std::string& context) {
            if (value.is_none()) {
                return TcTexture();
            }
            return require_tc_texture(value, context);
        }

        bool supports_python_buffer(nb::handle value) {
            return PyObject_CheckBuffer(value.ptr()) != 0;
        }

        tc_shader_language shader_language_from_string(const std::string& language) {
            if (language == "glsl") {
                return TC_SHADER_LANGUAGE_GLSL;
            }
            if (language == "slang") {
                return TC_SHADER_LANGUAGE_SLANG;
            }
            if (language == "hlsl") {
                return TC_SHADER_LANGUAGE_HLSL;
            }
            tc::Log::error("Unsupported shader language '%s'", language.c_str());
            throw std::runtime_error("Unsupported shader language: " + language);
        }

        tc_shader_artifact_policy artifact_policy_for_language(tc_shader_language language) {
            return language == TC_SHADER_LANGUAGE_SLANG ? TC_SHADER_ARTIFACT_REQUIRED : TC_SHADER_ARTIFACT_OPTIONAL;
        }

        uint32_t surface_input_value_type(const std::string& value_type) {
            if (value_type == "float")
                return TC_SHADER_CONTRACT_VALUE_FLOAT;
            if (value_type == "float2")
                return TC_SHADER_CONTRACT_VALUE_FLOAT2;
            if (value_type == "float3")
                return TC_SHADER_CONTRACT_VALUE_FLOAT3;
            if (value_type == "float4")
                return TC_SHADER_CONTRACT_VALUE_FLOAT4;
            if (value_type == "float4x4")
                return TC_SHADER_CONTRACT_VALUE_MATRIX4;
            if (value_type == "uint")
                return TC_SHADER_CONTRACT_VALUE_UINT;
            tc::Log::error("Unsupported parsed surface input type '%s'", value_type.c_str());
            throw std::runtime_error("Unsupported parsed surface input type: " + value_type);
        }

        void put_uniform_value(nb::dict& result, const std::string& name, const tc_uniform_value& u) {
            switch (u.type) {
            case TC_UNIFORM_BOOL:
                result[nb::cast(name)] = u.data.i != 0;
                break;
            case TC_UNIFORM_INT:
                result[nb::cast(name)] = u.data.i;
                break;
            case TC_UNIFORM_FLOAT:
                result[nb::cast(name)] = u.data.f;
                break;
            case TC_UNIFORM_VEC2:
                result[nb::cast(name)] = nb::make_tuple(u.data.v2[0], u.data.v2[1]);
                break;
            case TC_UNIFORM_VEC3:
                result[nb::cast(name)] = Vec3{u.data.v3[0], u.data.v3[1], u.data.v3[2]};
                break;
            case TC_UNIFORM_VEC4:
                result[nb::cast(name)] = Vec4{u.data.v4[0], u.data.v4[1], u.data.v4[2], u.data.v4[3]};
                break;
            case TC_UNIFORM_SRGB_COLOR:
                result[nb::cast(name)] =
                    SrgbColor{u.data.srgb_color.r, u.data.srgb_color.g, u.data.srgb_color.b, u.data.srgb_color.a};
                break;
            case TC_UNIFORM_LINEAR_COLOR:
                result[nb::cast(name)] = LinearColor{
                    u.data.linear_color.r, u.data.linear_color.g, u.data.linear_color.b, u.data.linear_color.a};
                break;
            case TC_UNIFORM_MAT4: {
                Mat44f value;
                std::memcpy(value.data, u.data.m4, sizeof(value.data));
                result[nb::cast(name)] = value;
                break;
            }
            default:
                break;
            }
        }

        void commit_or_throw(TcMaterialEdit& draft) {
            if (!draft.commit())
                throw std::runtime_error("failed to publish material content");
        }

        using PhaseOption = std::tuple<std::string, int, tc_render_state>;

        void require_phase_name(const std::string& mark) {
            if (!tc_phase_name_is_valid(mark.data(), mark.size()))
                throw nb::value_error(("invalid material phase name (maximum " + std::to_string(TC_PHASE_MARK_MAX - 1) +
                                       " ASCII letters, digits or _.-)").c_str());
        }

        std::vector<PhaseOption> parsed_phase_options(const ShaderPhase& phase) {
            std::vector<PhaseOption> options;
            auto append = [&](const std::string& mark, const auto& settings) {
                auto state = mark == "transparent" ? tc_render_state_transparent()
                             : mark == "wireframe" ? tc_render_state_wireframe() : tc_render_state_opaque();
                state.depth_write = settings.gl_depth_mask.value_or(state.depth_write);
                state.depth_test = settings.gl_depth_test.value_or(state.depth_test);
                state.blend = settings.gl_blend.value_or(state.blend);
                state.cull = settings.gl_cull.value_or(state.cull);
                options.emplace_back(mark, settings.priority, state);
            };
            append(phase.phase_mark, phase);
            for (size_t i = 0; i < phase.available_marks.size(); ++i) {
                const auto& mark = phase.available_marks[i];
                if (i == 0 && mark == phase.phase_mark)
                    continue;
                auto settings = phase.mark_settings.find(mark);
                if (settings != phase.mark_settings.end())
                    append(mark, settings->second);
                else
                    append(mark, phase);
            }
            return options;
        }

        void set_options(tc_material_phase& phase, const std::vector<PhaseOption>& options, const std::string& mark) {
            for (const auto& [name, priority, state] : options) {
                if (name.find('\0') != std::string::npos ||
                    !tc_phase_options_add(&phase.options, name.c_str(), priority, state))
                    throw std::runtime_error("invalid material phase option '" + name + "'");
            }
            if (options.empty() || mark.find('\0') != std::string::npos ||
                !tc_material_phase_select_mark(&phase, mark.c_str()))
                throw std::runtime_error("unavailable material phase mark '" + mark + "'");
        }

        std::vector<std::string> get_marks(const TcMaterialPhaseRef& ref) {
            auto held = ref.read();
            const auto& phase = held->phases[ref.index];
            std::vector<std::string> result;
            for (size_t i = 0; i < phase.options.count; ++i)
                result.emplace_back(phase.options.entries[i].mark);
            return result;
        }

        void write_uniform(const TcMaterialPhaseRef& target, const char* name, tc_uniform_type type, const void* value) {
            if (!target.set_uniform(name, type, value)) {
                const char* kind = type == TC_UNIFORM_SRGB_COLOR ? "sRGB color uniform"
                                   : type == TC_UNIFORM_LINEAR_COLOR ? "linear color uniform"
                                                                     : "uniform";
                throw std::runtime_error(std::string("failed to set ") + kind + " '" + name + "'");
            }
        }

        template <class Set> void visit_param(const std::string& name, nb::handle value, Set&& set) {
            if (nb::isinstance<nb::bool_>(value)) {
                const int v = nb::cast<bool>(value) ? 1 : 0;
                set(TC_UNIFORM_BOOL, &v, sizeof(v));
            } else if (nb::isinstance<nb::int_>(value)) {
                const int v = nb::cast<int>(value);
                set(TC_UNIFORM_INT, &v, sizeof(v));
            } else if (nb::isinstance<nb::float_>(value)) {
                const float v = nb::cast<float>(value);
                set(TC_UNIFORM_FLOAT, &v, sizeof(v));
            } else if (nb::isinstance<Vec2>(value)) {
                const auto v = nb::cast<Vec2>(value);
                const float arr[] = {(float)v.x, (float)v.y};
                set(TC_UNIFORM_VEC2, arr, sizeof(arr));
            } else if (nb::isinstance<Vec3>(value)) {
                const auto v = nb::cast<Vec3>(value);
                const float arr[] = {(float)v.x, (float)v.y, (float)v.z};
                set(TC_UNIFORM_VEC3, arr, sizeof(arr));
            } else if (nb::isinstance<Vec4>(value)) {
                const auto v = nb::cast<Vec4>(value);
                const float arr[] = {(float)v.x, (float)v.y, (float)v.z, (float)v.w};
                set(TC_UNIFORM_VEC4, arr, sizeof(arr));
            } else if (nb::isinstance<SrgbColor>(value)) {
                const auto c = nb::cast<SrgbColor>(value);
                const tc_srgb_color packed{c.r, c.g, c.b, c.a};
                set(TC_UNIFORM_SRGB_COLOR, &packed, sizeof(packed));
            } else if (nb::isinstance<LinearColor>(value)) {
                const auto c = nb::cast<LinearColor>(value);
                const tc_linear_color packed{c.r, c.g, c.b, c.a};
                set(TC_UNIFORM_LINEAR_COLOR, &packed, sizeof(packed));
            } else if (nb::isinstance<Mat44f>(value)) {
                const auto matrix = nb::cast<Mat44f>(value);
                set(TC_UNIFORM_MAT4, matrix.data, sizeof(matrix.data));
            } else if (nb::isinstance<Mat44>(value)) {
                const auto matrix = nb::cast<Mat44>(value).to_float();
                set(TC_UNIFORM_MAT4, matrix.data, sizeof(matrix.data));
            } else if (supports_python_buffer(value)) {
                const auto arr = nb::cast<nb::ndarray<float, nb::c_contig, nb::device::cpu>>(value);
                switch (arr.size()) {
                case 2: set(TC_UNIFORM_VEC2, arr.data(), 2 * sizeof(float)); break;
                case 3: set(TC_UNIFORM_VEC3, arr.data(), 3 * sizeof(float)); break;
                case 4: set(TC_UNIFORM_VEC4, arr.data(), 4 * sizeof(float)); break;
                case 16:
                    tc::Log::error("set_param('%s') rejects raw 16-element buffers, use Mat44f or Mat44",
                                   name.c_str());
                    throw std::runtime_error("set_param rejects raw 16-element buffers for Mat4, use Mat44f or Mat44");
                default:
                    tc::Log::error("set_param('%s') requires 2, 3 or 4 floats", name.c_str());
                    throw std::runtime_error("set_param expects float32 buffer size 2, 3, or 4");
                }
            } else {
                throw nb::type_error("unsupported material parameter type");
            }
        }

        void apply_phase_uniforms(tc_material_phase* phase, const nb::dict& uniforms) {
            for (auto [key, value] : uniforms) {
                const auto name = nb::cast<std::string>(key);
                visit_param(name, value, [&](tc_uniform_type type, const void* data, size_t) {
                    if (!tc_material_phase_set_uniform(phase, name.c_str(), type, data))
                        throw std::runtime_error("failed to set uniform '" + name + "'");
                });
            }
        }

        bool declare_texture(tc_material_phase* phase, const char* name, const std::optional<std::string>& encoding) {
            if (std::strlen(name) >= TC_UNIFORM_NAME_MAX)
                throw nb::value_error("texture slot name exceeds fixed capacity");
            if (!encoding)
                return tc_material_phase_declare_texture_slot(phase, name);
            if (*encoding != "srgb" && *encoding != "linear")
                throw nb::value_error("texture slot encoding must be 'srgb' or 'linear'");
            return tc_material_phase_declare_texture(
                phase, name, *encoding == "srgb" ? TC_TEXTURE_ENCODING_SRGB : TC_TEXTURE_ENCODING_LINEAR);
        }

        using MaterialPhaseInput = std::tuple<TcShader, std::string, std::vector<PhaseOption>>;

        void publish_material(const TcMaterial& material, uint32_t expected_version, const char* name,
                              const char* source_path, const char* shader_name, const char* program_uuid,
                              uint32_t program_version, const std::vector<MaterialPhaseInput>& phases,
                              nb::dict uniforms, nb::dict textures, nb::dict sources,
                              std::optional<nb::dict> texture_slots) try {
            auto edit = material.edit_empty(expected_version);
            if (!edit)
                throw std::runtime_error("cannot publish material to a stale or invalid destination");
            // Commit copies both strings while the call arguments are still alive.
            edit->header.name = name;
            edit->source_path = *source_path ? source_path : nullptr;
            detail::copy_c_string_truncated(edit->shader_name, shader_name);
            detail::copy_c_string_truncated(edit->shader_program_uuid, program_uuid);
            edit->shader_program_version = program_version;

            for (const auto& [shader, mark, options] : phases) {
                require_phase_name(mark);
                // Program phases supply snapshots. add_phase acquires their live
                // shader records for the edit, which releases them on all exits.
                if (!shader.is_valid() || tc_shader_handle_is_invalid(shader.handle))
                    throw std::runtime_error("cannot add a phase with an invalid shader");
                auto* phase = edit.add_phase(shader, mark.c_str());
                if (!phase)
                    throw std::runtime_error("failed to add material phase '" + mark + "'");
                set_options(*phase, options, mark);
            }
            for (auto [key, value] : uniforms) {
                const auto slot = nb::cast<std::string>(key);
                visit_param(slot, value, [&](tc_uniform_type type, const void* data, size_t) {
                    if (!tc_material_set_uniform(edit.get(), slot.c_str(), type, data))
                        throw std::runtime_error("failed to set uniform '" + slot + "'");
                });
            }
            if (texture_slots) {
                for (auto [key, value] : *texture_slots) {
                    const auto slot = nb::cast<std::string>(key);
                    const auto encoding = nb::cast<std::optional<std::string>>(value);
                    for (size_t i = 0; i < edit->phase_count; ++i)
                        if (!declare_texture(edit.get_phase(i), slot.c_str(), encoding))
                            throw std::runtime_error("failed to declare texture slot '" + slot + "'");
                }
            }
            // Phase setters borrow texture handles until commit retains the
            // distinct records. Import also permits user-defined texture slots.
            std::vector<TcTexture> owners;
            owners.reserve(nb::len(textures));
            for (auto [key, value] : textures) {
                const auto slot = nb::cast<std::string>(key);
                const auto& texture = owners.emplace_back(nb::cast<const TcTexture&>(value));
                require_texture_record(texture);
                if (!texture.is_valid() || slot.size() >= TC_UNIFORM_NAME_MAX || !edit->phase_count)
                    throw std::invalid_argument("failed to bind texture '" + slot + "'");
                for (size_t i = 0; i < edit->phase_count; ++i)
                    if (!tc_material_phase_set_texture(edit.get_phase(i), slot.c_str(), texture.handle))
                        throw std::invalid_argument("failed to bind texture '" + slot + "'");
            }
            for (auto [key, value] : sources) {
                const auto slot = nb::cast<std::string>(key);
                const auto source = nb::cast<nb::dict>(value);
                const auto kind = nb::cast<std::string>(source["kind"]);
                const auto target = nb::cast<std::string>(source["target"]);
                const auto channel = nb::cast<std::string>(source["channel"]);
                if (!tc_material_set_texture_source(edit.get(), slot.c_str(), kind.c_str(), target.c_str(),
                                                    channel.c_str()))
                    throw std::runtime_error("failed to set texture source for '" + slot + "'");
            }
            commit_or_throw(edit);
        } catch (const std::exception& error) {
            tc::Log::error("Cannot publish material '%s': %s", name, error.what());
            throw;
        }

        nb::list read_phases(const TcMaterialRead& held, tc_phase_mask phase) {
            nb::list result;
            if (held) {
                for (size_t i = 0; i < held->phase_count; ++i)
                    if (!phase || held->phases[i].phase == phase)
                        result.append(nb::cast(TcMaterialPhaseRef{{}, i, held}));
            }
            return result;
        }

        // Debug drawables submit the same small set of values on most frames.
        // Clone the material only on the first change and publish at most once.
        nb::list set_params(TcMaterial& material, nb::dict params, tc_phase_mask phase,
                            std::optional<nb::dict> textures, std::optional<uint32_t> expected,
                            std::optional<bool> cull) {
            auto held = material.read_loaded();
            if (!held)
                throw std::runtime_error("cannot set parameters on an unloaded material");
            if (expected && held->header.version != *expected)
                throw std::runtime_error("material changed before parameter update");
            std::optional<TcMaterialEdit> draft;
            auto begin = [&]() -> TcMaterialEdit& {
                if (!draft) {
                    draft.emplace(material.handle);
                    if (!*draft || (*draft)->header.version != held->header.version)
                        throw std::runtime_error("material changed before parameter update");
                }
                return *draft;
            };
            for (auto [key, value] : params) {
                auto name = nb::cast<std::string>(key);
                visit_param(name, value, [&](tc_uniform_type type, const void* data, size_t size) {
                    for (size_t i = 0; i < held->phase_count; ++i) {
                        const auto& current = held->phases[i];
                        if (phase && current.phase != phase)
                            continue;
                        const auto* old = tc_material_phase_find_uniform(&current, name.c_str());
                        if (old && old->type == type && std::memcmp(&old->data, data, size) == 0)
                            continue;
                        if (!tc_material_phase_set_uniform(begin().get_phase(i), name.c_str(), type, data))
                            throw std::runtime_error("failed to set uniform '" + name + "'");
                    }
                });
            }
            if (textures) {
                if (phase)
                    throw nb::value_error("texture overrides require all phases");
                for (auto [key, value] : *textures) {
                    auto name = nb::cast<std::string>(key);
                    const auto& texture = nb::cast<const TcTexture&>(value);
                    require_texture_record(texture);
                    if (tc_material_texture_unchanged(held.get(), name.c_str(), texture.handle))
                        continue;
                    if (!tc_material_set_texture(begin().get(), name.c_str(), texture.handle))
                        throw std::runtime_error("failed to set texture '" + name + "'");
                }
            }
            if (cull) {
                for (size_t i = 0; i < held->phase_count; ++i) {
                    const auto& current = held->phases[i];
                    if ((phase && current.phase != phase) || tc_material_phase_has_cull(&current, *cull))
                        continue;
                    tc_material_phase_set_cull(begin().get_phase(i), *cull);
                }
            }
            if (draft) {
                held = draft->commit_read();
                if (!held)
                    throw std::runtime_error("failed to publish material parameters");
            }
            return read_phases(held, phase);
        }

        // Fall through to update() for read-only, retired or missing slots so
        // an identical value cannot turn a rejected write into a success.
        template <class Matches> bool phase_unchanged(const TcMaterialPhaseRef& ref, Matches matches) {
            if (ref.snapshot)
                return false;
            auto held = ref.material.read();
            const auto* phase = held.get_phase(ref.index);
            return phase && matches(*phase) && tc_material_still_published(held.get());
        }

        void bind_phase_writes(nb::class_<TcMaterialPhaseRef>& cls) {
            using Target = TcMaterialPhaseRef;
            cls.def("set_uniform_float", [](Target& target, const char* name, float v) {
                    write_uniform(target, name, TC_UNIFORM_FLOAT, &v);
                })
                .def("set_uniform_bool", [](Target& target, const char* name, bool value) {
                    const int v = value ? 1 : 0;
                    write_uniform(target, name, TC_UNIFORM_BOOL, &v);
                })
                .def("set_uniform_int", [](Target& target, const char* name, int v) {
                    write_uniform(target, name, TC_UNIFORM_INT, &v);
                })
                .def("set_uniform_vec2", [](Target& target, const char* name, const Vec2& v) {
                    const float arr[] = {(float)v.x, (float)v.y};
                    write_uniform(target, name, TC_UNIFORM_VEC2, arr);
                })
                .def("set_uniform_vec3", [](Target& target, const char* name, const Vec3& v) {
                    const float arr[] = {(float)v.x, (float)v.y, (float)v.z};
                    write_uniform(target, name, TC_UNIFORM_VEC3, arr);
                })
                .def("set_uniform_vec4", [](Target& target, const char* name, const Vec4& v) {
                    const float arr[] = {(float)v.x, (float)v.y, (float)v.z, (float)v.w};
                    write_uniform(target, name, TC_UNIFORM_VEC4, arr);
                })
                .def("set_uniform_srgb_color", [](Target& target, const char* name, const SrgbColor& value) {
                    const tc_srgb_color c{value.r, value.g, value.b, value.a};
                    write_uniform(target, name, TC_UNIFORM_SRGB_COLOR, &c);
                })
                .def("set_uniform_linear_color", [](Target& target, const char* name, const LinearColor& value) {
                    const tc_linear_color c{value.r, value.g, value.b, value.a};
                    write_uniform(target, name, TC_UNIFORM_LINEAR_COLOR, &c);
                })
                .def("set_texture", [](Target& target, const char* name, const TcTexture& tex) {
                    require_texture_record(tex);
                    if (phase_unchanged(target, [&](const tc_material_phase& phase) {
                            return tc_material_phase_has_texture(&phase, name, tex.handle) && tex.is_valid();
                        }))
                        return true;
                    return target.update([&](tc_material_phase* phase) {
                        return tc_material_phase_set_texture(phase, name, tex.handle);
                    });
                })
                .def("declare_texture",
                     [](Target& target, const char* name, const std::optional<std::string>& encoding) {
                         if (!target.update([&](tc_material_phase* phase) {
                                 return declare_texture(phase, name, encoding);
                             }))
                             throw std::runtime_error("failed to declare texture slot '" + std::string(name) + "'");
                     },
                     nb::arg("name"), nb::arg("expected_encoding") = nb::none())
                .def("set_param",
                     [](Target& target, const std::string& name, nb::object value) {
                         visit_param(name, value, [&](tc_uniform_type type, const void* data, size_t) {
                             write_uniform(target, name.c_str(), type, data);
                         });
                     },
                     nb::arg("name"), nb::arg("value"),
                     "Set a phase uniform. Mat4 values must be typed Mat44f or Mat44.");
        }

        nb::dict phase_uniforms(const tc_material_phase* phases, size_t count) {
            nb::dict result;
            for (size_t p = 0; p < count; ++p)
                for (size_t i = 0; i < phases[p].uniform_count; ++i) {
                    const auto& value = phases[p].uniforms[i];
                    put_uniform_value(result, value.name, value);
                }
            return result;
        }

        nb::dict phase_textures(const tc_material_phase* phases, size_t count) {
            nb::dict result;
            for (size_t p = 0; p < count; ++p)
                for (size_t i = 0; i < phases[p].texture_count; ++i) {
                    const auto& binding = phases[p].textures[i];
                    if (!tc_texture_handle_is_invalid(binding.texture))
                        result[binding.name] = TcTexture(binding.texture);
                }
            return result;
        }

        nb::dict texture_sources(const TcMaterialRead& held) {
            nb::dict result;
            if (!held)
                return result;
            for (size_t i = 0; i < held->texture_source_count; ++i) {
                const auto& source = held->texture_sources[i];
                nb::dict value;
                value["kind"] = source.kind;
                value["target"] = source.source_name;
                value["channel"] = source.channel;
                result[source.uniform_name] = std::move(value);
            }
            return result;
        }

        const tc_shader_abi_resource_decl& require_shader_abi_resource(uint32_t id, const char* context) {
            const tc_shader_abi_resource_decl* abi = tc_shader_abi_resource(id);
            if (!abi) {
                tc::Log::error("%s references unknown shader ABI resource id %u", context, id);
                throw std::runtime_error("Unknown shader ABI resource id");
            }
            return *abi;
        }

        struct ResourceRequirementInfo {
            std::string name;
            uint32_t kind = 0;
            uint32_t scope = 0;
            uint32_t stage_mask = 0;
            uint32_t size = 0;
            const tc_shader_resource_field* fields = nullptr;
            uint32_t field_count = 0;
        };

        void append_resource_requirement(std::vector<tc_shader_resource_requirement>& requirements,
                                         const ResourceRequirementInfo& info) {
            tc_shader_resource_requirement requirement{};
            std::strncpy(requirement.name, info.name.c_str(), TC_SHADER_RESOURCE_NAME_MAX - 1);
            requirement.name[TC_SHADER_RESOURCE_NAME_MAX - 1] = '\0';
            requirement.kind = info.kind;
            requirement.scope = info.scope;
            requirement.stage_mask = info.stage_mask;
            requirement.size = info.size;
            requirement.element_stride = 0;
            requirement.fields = const_cast<tc_shader_resource_field*>(info.fields);
            requirement.field_count = info.field_count;
            requirements.push_back(requirement);
        }

        void append_abi_resource_requirement(std::vector<tc_shader_resource_requirement>& requirements,
                                             uint32_t id,
                                             uint32_t stage_mask,
                                             uint32_t size = 0,
                                             const tc_shader_resource_field* fields = nullptr,
                                             uint32_t field_count = 0) {
            const tc_shader_abi_resource_decl& abi = require_shader_abi_resource(id, "append_abi_resource_requirement");
            ResourceRequirementInfo info;
            info.name = abi.canonical_name;
            info.kind = abi.kind;
            info.scope = abi.scope;
            info.stage_mask = stage_mask;
            info.size = size;
            info.fields = fields;
            info.field_count = field_count;
            append_resource_requirement(requirements, info);
        }

        std::vector<tc_shader_resource_field> material_fields_from_layout(const MaterialUboLayout& layout) {
            std::vector<tc_shader_resource_field> fields;
            fields.reserve(layout.entries.size());
            for (const MaterialUboEntry& entry : layout.entries) {
                tc_shader_resource_field field{};
                std::strncpy(field.name, entry.name.c_str(), TC_SHADER_RESOURCE_NAME_MAX - 1);
                field.name[TC_SHADER_RESOURCE_NAME_MAX - 1] = '\0';
                std::strncpy(field.type, entry.property_type.c_str(), TC_MATERIAL_UBO_TYPE_MAX - 1);
                field.type[TC_MATERIAL_UBO_TYPE_MAX - 1] = '\0';
                field.offset = entry.offset;
                field.size = entry.size;
                fields.push_back(field);
            }
            return fields;
        }

        std::vector<tc_shader_resource_requirement>
        parser_shader_resource_requirements(const ShaderPhase& shader_phase,
                                            const MaterialUboLayout& layout,
                                            const std::vector<tc_shader_resource_field>& material_fields) {
            std::vector<tc_shader_resource_requirement> requirements;
            requirements.reserve((layout.empty() ? 0u : 1u) + (shader_phase.uses_engine_per_frame ? 1u : 0u) +
                                 (shader_phase.uses_engine_draw_data ? 1u : 0u) +
                                 shader_phase.material_texture_resources.size());

            if (!layout.empty()) {
                append_abi_resource_requirement(requirements,
                                                TC_SHADER_ABI_RESOURCE_MATERIAL,
                                                STAGE_ALL_GRAPHICS,
                                                layout.block_size,
                                                material_fields.empty() ? nullptr : material_fields.data(),
                                                static_cast<uint32_t>(material_fields.size()));
            }
            if (shader_phase.uses_engine_per_frame) {
                append_abi_resource_requirement(requirements, TC_SHADER_ABI_RESOURCE_PER_FRAME, STAGE_ALL_GRAPHICS);
            }
            if (shader_phase.uses_engine_draw_data) {
                append_abi_resource_requirement(requirements, TC_SHADER_ABI_RESOURCE_DRAW_DATA, STAGE_ALL_GRAPHICS, 64);
            }
            for (const std::string& texture_name : shader_phase.material_texture_resources) {
                ResourceRequirementInfo info;
                info.name = texture_name;
                info.kind = TC_SHADER_RESOURCE_TEXTURE;
                info.scope = TC_SHADER_RESOURCE_SCOPE_MATERIAL;
                info.stage_mask = STAGE_ALL_GRAPHICS;
                append_resource_requirement(requirements, info);
            }

            return requirements;
        }

        tc_shader_surface_producer_desc
        parser_surface_producer_desc(const ShaderPhase& shader_phase,
                                     const std::vector<tc_shader_resource_field>& material_fields,
                                     std::vector<tc_shader_fragment_input>& fragment_inputs,
                                     std::vector<tc_shader_resource_requirement>& resources) {
            if (!shader_phase.surface_producer.has_value()) {
                return {};
            }
            const MaterialSurfaceProducer& producer = *shader_phase.surface_producer;

            fragment_inputs.clear();
            fragment_inputs.reserve(producer.required_fragment_inputs.size());
            for (const SurfaceFragmentInput& parsed_input : producer.required_fragment_inputs) {
                tc_shader_fragment_input input{};
                std::strncpy(input.semantic, parsed_input.semantic.c_str(), TC_SHADER_RESOURCE_NAME_MAX - 1);
                input.semantic[TC_SHADER_RESOURCE_NAME_MAX - 1] = '\0';
                input.type = surface_input_value_type(parsed_input.value_type);
                fragment_inputs.push_back(input);
            }

            resources.clear();
            resources.reserve(producer.resources.size());
            for (const SurfaceProducerResourceDecl& parsed_resource : producer.resources) {
                ResourceRequirementInfo info;
                info.name = parsed_resource.name;
                info.kind = parsed_resource.kind;
                info.scope = parsed_resource.scope;
                info.stage_mask = parsed_resource.stage_mask;
                info.size = parsed_resource.size;
                if (parsed_resource.name == TC_SHADER_RESOURCE_MATERIAL) {
                    info.fields = material_fields.empty() ? nullptr : material_fields.data();
                    info.field_count = static_cast<uint32_t>(material_fields.size());
                }
                append_resource_requirement(resources, info);
            }

            tc_shader_surface_producer_desc desc{};
            desc.schema_version = TC_SHADER_SURFACE_PRODUCER_SCHEMA_VERSION;
            desc.contract_id = producer.contract_id.c_str();
            desc.contract_version = producer.contract_version;
            desc.surface_type_name = producer.surface_type_name.c_str();
            desc.evaluator_entry = producer.evaluator_entry.c_str();
            desc.evaluator_source = producer.evaluator_source.c_str();
            desc.source_identity = producer.source_identity.c_str();
            desc.fragment_inputs = fragment_inputs.empty() ? nullptr : fragment_inputs.data();
            desc.fragment_input_count = static_cast<uint32_t>(fragment_inputs.size());
            desc.resources = resources.empty() ? nullptr : resources.data();
            desc.resource_count = static_cast<uint32_t>(resources.size());
            return desc;
        }

        void apply_parser_shader_contract(tc_shader* shader,
                                          const ShaderPhase& shader_phase,
                                          const MaterialUboLayout& layout) {
            if (!shader) {
                tc::Log::error("apply_parser_shader_contract called with null shader");
                throw std::runtime_error("Shader edit is invalid");
            }

            std::vector<tc_shader_contract_vertex_input> vertex_inputs;
            if (const auto vertex = shader_phase.stages.find("vertex"); vertex != shader_phase.stages.end())
                vertex_inputs = slang_vertex_inputs(vertex->second.source, vertex->second.entry);
            std::vector<tc_shader_resource_field> material_fields = material_fields_from_layout(layout);
            std::vector<tc_shader_resource_requirement> resources =
                parser_shader_resource_requirements(shader_phase, layout, material_fields);

            tc_shader_contract_desc desc{};
            desc.schema_version = TC_SHADER_CONTRACT_SCHEMA_VERSION;
            desc.source_kind = TC_SHADER_CONTRACT_SOURCE_DECLARED;
            desc.vertex_inputs = vertex_inputs.empty() ? nullptr : vertex_inputs.data();
            desc.vertex_input_count = static_cast<uint32_t>(vertex_inputs.size());
            desc.resources = resources.empty() ? nullptr : resources.data();
            desc.resource_count = static_cast<uint32_t>(resources.size());
            desc.debug_name = shader->name ? shader->name : shader->uuid;
            desc.source_debug_name = "termin-materials shader parser";

            if (!tc_shader_set_contract(shader, &desc)) {
                tc::Log::error("Failed to attach shader parser contract to material shader '%s'",
                               shader->name ? shader->name : shader->uuid);
                throw std::runtime_error("Failed to attach parsed shader contract");
            }
        }

        void apply_parser_resource_layout(tc_shader* shader,
                                          const ShaderPhase& shader_phase,
                                          const MaterialUboLayout& layout) {
            std::vector<tc_material_ubo_entry> entries;
            if (!layout.empty()) {
                entries.reserve(layout.entries.size());
                for (const auto& src : layout.entries) {
                    tc_material_ubo_entry entry{};
                    std::strncpy(entry.name, src.name.c_str(), TC_MATERIAL_UBO_NAME_MAX - 1);
                    entry.name[TC_MATERIAL_UBO_NAME_MAX - 1] = '\0';
                    std::strncpy(entry.property_type, src.property_type.c_str(), TC_MATERIAL_UBO_TYPE_MAX - 1);
                    entry.property_type[TC_MATERIAL_UBO_TYPE_MAX - 1] = '\0';
                    entry.offset = src.offset;
                    entry.size = src.size;
                    entries.push_back(entry);
                }
            }
            if (!tc_shader_set_material_ubo_layout(shader, entries.data(), static_cast<uint32_t>(entries.size()),
                                                   entries.empty() ? 0 : layout.block_size)) {
                tc::Log::error("Failed to set material UBO for phase '%s'", shader_phase.phase_mark.c_str());
                throw std::runtime_error("Failed to set parsed shader material UBO");
            }

            apply_parser_shader_contract(shader, shader_phase, layout);
        }

        void configure_shader_from_parsed(tc_shader* raw,
                                          const ShaderMultyPhaseProgramm& program,
                                          const ShaderPhase& phase,
                                          const std::string& name,
                                          const std::string& source_path) {
            if (!raw) {
                tc::Log::error("Failed to prepare shader phase '%s'", phase.phase_mark.c_str());
                throw std::runtime_error("Cannot prepare shader phase");
            }

            const auto vertex = phase.stages.find("vertex");
            const auto fragment = phase.stages.find("fragment");
            const auto geometry = phase.stages.find("geometry");
            if (vertex == phase.stages.end() || fragment == phase.stages.end()) {
                tc::Log::error("Shader phase '%s' has no complete vertex/fragment stage pair",
                               phase.phase_mark.c_str());
                throw std::runtime_error("Shader phase has no complete vertex/fragment stage pair");
            }

            const tc_shader_language language = shader_language_from_string(program.language);
            TcShaderCreateInfo info{};
            info.language = language;
            info.artifact_policy = artifact_policy_for_language(language);
            auto& sources = info.sources;
            sources.vertex = vertex->second.source;
            sources.fragment = fragment->second.source;
            sources.geometry = geometry == phase.stages.end() ? "" : geometry->second.source;
            sources.name = name;
            sources.source_path = source_path;
            sources.vertex_entry = vertex->second.entry;
            sources.fragment_entry = fragment->second.entry;
            sources.geometry_entry = geometry == phase.stages.end() ? "" : geometry->second.entry;
            auto desc = info.to_c_desc();
            if (!tc_shader_edit_set_desc(raw, &desc)) {
                tc::Log::error("Failed to prepare sources for shader phase '%s'", phase.phase_mark.c_str());
                throw std::runtime_error("Failed to prepare parsed shader sources");
            }
            raw->features = 0;
            for (const std::string& feature : program.features) {
                if (feature == "lighting_ubo")
                    tc_shader_set_feature(raw, TC_SHADER_FEATURE_LIGHTING_UBO);
            }

            apply_parser_resource_layout(raw, phase, phase.material_ubo_layout);
            if (phase.surface_producer.has_value()) {
                std::vector<tc_shader_resource_field> producer_material_fields =
                    material_fields_from_layout(phase.material_ubo_layout);
                std::vector<tc_shader_fragment_input> producer_fragment_inputs;
                std::vector<tc_shader_resource_requirement> producer_resources;
                const tc_shader_surface_producer_desc producer_desc = parser_surface_producer_desc(
                    phase, producer_material_fields, producer_fragment_inputs, producer_resources);
                if (!tc_shader_set_surface_producer(raw, &producer_desc)) {
                    tc::Log::error("Failed to publish surface producer for shader phase '%s'",
                                   phase.phase_mark.c_str());
                    throw std::runtime_error("Failed to publish parsed surface producer");
                }
            } else {
                tc_shader_clear_surface_producer(raw);
            }
            if (!tc_shader_has_contract(raw)) {
                tc::Log::error("Failed to publish interface contract for shader phase '%s'", phase.phase_mark.c_str());
                throw std::runtime_error("Failed to publish parsed shader contract");
            }
        }

        tc_shader_program_property_desc parsed_property(const MaterialProperty& prop, tc_uniform_value& value) {
            tc_shader_program_property_desc out{};
            out.name = prop.name.c_str();
            out.property_type = prop.property_type.c_str();
            out.label = prop.label ? prop.label->c_str() : nullptr;
            out.has_range_min = prop.range_min.has_value();
            out.has_range_max = prop.range_max.has_value();
            out.range_min = prop.range_min.value_or(0);
            out.range_max = prop.range_max.value_or(0);
            if (prop.expected_texture_encoding) {
                out.has_expected_encoding = 1;
                out.expected_encoding = tgfx::to_tc_texture_encoding(*prop.expected_texture_encoding);
            }

            const auto& type = prop.property_type;
            const auto& source = prop.default_value;
            if (std::holds_alternative<std::monostate>(source))
                return out;
            if ((type == "Texture" || type == "Texture2D") && std::holds_alternative<std::string>(source)) {
                out.default_text = std::get<std::string>(source).c_str();
                return out;
            }
            if (type == "Bool" && std::holds_alternative<bool>(source)) {
                value.type = TC_UNIFORM_BOOL;
                value.data.i = std::get<bool>(source);
            } else if (type == "Int" && std::holds_alternative<int>(source)) {
                value.type = TC_UNIFORM_INT;
                value.data.i = std::get<int>(source);
            } else if (type == "Float" && (std::holds_alternative<double>(source) || std::holds_alternative<int>(source))) {
                value.type = TC_UNIFORM_FLOAT;
                value.data.f = static_cast<float>(std::holds_alternative<int>(source)
                                                      ? std::get<int>(source) : std::get<double>(source));
            } else if (const auto* v = std::get_if<std::vector<double>>(&source)) {
                if (type == "Vec2" && v->size() == 2) {
                    value.type = TC_UNIFORM_VEC2;
                    std::copy(v->begin(), v->end(), value.data.v2);
                } else if (type == "Vec3" && v->size() == 3) {
                    value.type = TC_UNIFORM_VEC3;
                    std::copy(v->begin(), v->end(), value.data.v3);
                } else if (type == "Vec4" && v->size() == 4) {
                    value.type = TC_UNIFORM_VEC4;
                    std::copy(v->begin(), v->end(), value.data.v4);
                } else if (type == "Mat4" && v->size() == 16) {
                    value.type = TC_UNIFORM_MAT4;
                    std::copy(v->begin(), v->end(), value.data.m4);
                } else if (type == "SrgbColor" && v->size() == 4) {
                    value.type = TC_UNIFORM_SRGB_COLOR;
                    value.data.srgb_color = {float((*v)[0]), float((*v)[1]), float((*v)[2]), float((*v)[3])};
                } else if (type == "LinearColor" && v->size() == 4) {
                    value.type = TC_UNIFORM_LINEAR_COLOR;
                    value.data.linear_color = {float((*v)[0]), float((*v)[1]), float((*v)[2]), float((*v)[3])};
                }
            }
            if (value.type == TC_UNIFORM_NONE) {
                tc::Log::error("Invalid default for shader property '%s' (%s)", out.name, out.property_type);
                throw std::invalid_argument("Invalid shader property default for " + prop.name);
            }
            out.default_value = &value;
            return out;
        }

        void publish_parsed_program(const TcShaderProgram& target, uint32_t expected,
                                    const ShaderMultyPhaseProgramm& program, const std::string& name,
                                    const std::string& source_path) {
            if (program.phases.empty())
                throw std::invalid_argument("Shader program has no phases");
            std::vector<tc_uniform_value> defaults(program.material_properties.size());
            std::vector<tc_shader_program_property_desc> properties;
            properties.reserve(defaults.size());
            for (size_t i = 0; i < defaults.size(); ++i)
                properties.push_back(parsed_property(program.material_properties[i], defaults[i]));

            std::vector<tc_shader_program_phase_desc> phases(program.phases.size());
            for (size_t i = 0; i < phases.size(); ++i) {
                const auto& phase = program.phases[i];
                require_phase_name(phase.phase_mark);
                auto& desc = phases[i];
                const auto options = parsed_phase_options(phase);
                desc.phase_mark = phase.phase_mark.c_str();
                desc.priority = std::get<1>(options.front());
                desc.state = std::get<2>(options.front());
                for (size_t j = 1; j < options.size(); ++j) {
                    const auto& [mark, priority, state] = options[j];
                    require_phase_name(mark);
                    if (!tc_phase_options_add(&desc.alternatives, mark.c_str(), priority, state))
                        throw std::invalid_argument("Invalid shader phase alternative " + mark);
                }
            }
            tc_shader_program_payload_desc desc{};
            desc.name = name.c_str();
            desc.source_path = source_path.empty() ? nullptr : source_path.c_str();
            desc.language = program.language.c_str();
            desc.features = program.has_feature("lighting_ubo") ? TC_SHADER_FEATURE_LIGHTING_UBO : 0;
            desc.properties = properties.data();
            desc.property_count = static_cast<uint32_t>(properties.size());
            desc.phases = phases.data();
            desc.phase_count = static_cast<uint32_t>(phases.size());
            TcShaderProgramEdit edit(target, expected, desc);
            if (!edit) {
                tc::Log::error("Cannot prepare shader program '%s' at version %u", name.c_str(), expected);
                throw std::runtime_error("Cannot prepare shader program edit");
            }
            for (uint32_t i = 0; i < desc.phase_count; ++i) {
                const auto& phase = program.phases[i];
                configure_shader_from_parsed(edit.phase(i), program, phase, name + "/" + phase.phase_mark, source_path);
            }
            if (!edit.commit()) {
                tc::Log::error("Failed to publish shader program '%s'", name.c_str());
                throw std::runtime_error("Failed to publish shader program");
            }
        }

        struct ParsedMaterialCreateOptions {
            nb::object color = nb::none();
            nb::object textures = nb::none();
            nb::object uniforms = nb::none();
            nb::object name = nb::none();
            nb::object source_path = nb::none();
            std::string shader_uuid;
            nb::object default_white_texture = nb::none();
            nb::object default_normal_texture = nb::none();
        };

        TcMaterial create_material_from_parsed(const ShaderMultyPhaseProgramm& program,
                                               const ParsedMaterialCreateOptions& options) {
            if (program.phases.empty()) {
                throw std::runtime_error("Program has no phases");
            }
            const auto name = options.name.is_none() ? program.program : nb::cast<std::string>(options.name);
            if (name.empty())
                throw std::invalid_argument("material name is required");
            // A caller may already hold a lazy declaration for this UUID.
            // A failed parse must leave it unloaded and available for retry.
            TcMaterial mat = options.shader_uuid.empty()
                                 ? TcMaterial::create(name)
                                 : TcMaterial::adopt(tc_material_declare(options.shader_uuid.c_str(), nullptr));
            if (!mat.is_valid())
                throw std::runtime_error("Failed to create TcMaterial");
            auto draft = mat.edit_empty(options.shader_uuid.empty() ? mat.version() : 0);
            if (!draft)
                throw std::runtime_error("cannot edit material");
            draft->header.name = name.c_str();
            detail::copy_c_string_truncated(draft->shader_name, program.program.c_str());
            if (!options.source_path.is_none()) {
                draft->source_path = tc_intern_string(nb::cast<std::string>(options.source_path).c_str());
            }

            TcTexture white_tex = optional_tc_texture(options.default_white_texture,
                                                      "create_material_from_parsed(default_white_texture)");
            TcTexture normal_tex = optional_tc_texture(options.default_normal_texture,
                                                       "create_material_from_parsed(default_normal_texture)");
            if (!white_tex.is_valid()) {
                white_tex = TcTexture::white_1x1();
            }
            if (!normal_tex.is_valid()) {
                normal_tex = TcTexture::normal_1x1();
            }
            TcTexture srgb_white_tex = TcTexture::white_1x1_srgb();

            for (const auto& shader_phase : program.phases) {
                // Build shader name
                require_phase_name(shader_phase.phase_mark);
                std::string shader_name;
                if (!program.program.empty()) {
                    shader_name = program.program;
                    if (!shader_phase.phase_mark.empty()) {
                        shader_name += "/" + shader_phase.phase_mark;
                    }
                } else if (!shader_phase.phase_mark.empty()) {
                    shader_name = shader_phase.phase_mark;
                }

                auto shader = TcShader::adopt(tc_shader_create(nullptr));
                auto edit = shader.edit_empty(shader.version());
                configure_shader_from_parsed(edit.get(), program, shader_phase, shader_name,
                                             draft->source_path ? draft->source_path : "");
                if (!edit.commit()) {
                    tc::Log::error("Failed to publish parsed phase '%s'", shader_phase.phase_mark.c_str());
                    throw std::runtime_error("Failed to publish parsed shader");
                }
                auto* phase = draft.add_phase(shader, shader_phase.phase_mark.c_str(), shader_phase.priority);
                if (!phase) {
                    tc::Log::error("Failed to add phase '%s' to material", shader_phase.phase_mark.c_str());
                    throw std::runtime_error("failed to add parsed material phase");
                }
                set_options(*phase, parsed_phase_options(shader_phase), shader_phase.phase_mark);

                std::vector<MaterialProperty> shader_uniforms = shader_phase.uniforms;
                shader_uniforms.insert(shader_uniforms.end(),
                                       shader_phase.material_uniforms.begin(),
                                       shader_phase.material_uniforms.end());
                const auto set_uniform_or_throw =
                    [phase](const std::string& name, tc_uniform_type type, const void* value) {
                        if (!tc_material_phase_set_uniform(phase, name.c_str(), type, value)) {
                            tc::Log::error("create_material_from_parsed failed to set uniform '%s'", name.c_str());
                            throw std::runtime_error("failed to set uniform '" + name + "'");
                        }
                    };

                // Apply uniforms from defaults
                for (const auto& prop : shader_uniforms) {
                    if (std::holds_alternative<std::monostate>(prop.default_value))
                        continue;

                    if (std::holds_alternative<bool>(prop.default_value)) {
                        int val = std::get<bool>(prop.default_value) ? 1 : 0;
                        set_uniform_or_throw(prop.name, TC_UNIFORM_BOOL, &val);
                    } else if (std::holds_alternative<int>(prop.default_value)) {
                        int val = std::get<int>(prop.default_value);
                        set_uniform_or_throw(prop.name, TC_UNIFORM_INT, &val);
                    } else if (std::holds_alternative<double>(prop.default_value)) {
                        float val = static_cast<float>(std::get<double>(prop.default_value));
                        set_uniform_or_throw(prop.name, TC_UNIFORM_FLOAT, &val);
                    } else if (std::holds_alternative<std::vector<double>>(prop.default_value)) {
                        const auto& vec = std::get<std::vector<double>>(prop.default_value);
                        if (vec.size() == 3) {
                            float arr[3] = {(float)vec[0], (float)vec[1], (float)vec[2]};
                            set_uniform_or_throw(prop.name, TC_UNIFORM_VEC3, arr);
                        } else if (vec.size() == 4) {
                            float arr[4] = {(float)vec[0], (float)vec[1], (float)vec[2], (float)vec[3]};
                            const tc_uniform_type type = prop.property_type == "SrgbColor"     ? TC_UNIFORM_SRGB_COLOR
                                                         : prop.property_type == "LinearColor" ? TC_UNIFORM_LINEAR_COLOR
                                                                                               : TC_UNIFORM_VEC4;
                            set_uniform_or_throw(prop.name, type, arr);
                        }
                    }
                }

                if (!options.uniforms.is_none())
                    apply_phase_uniforms(phase, nb::cast<nb::dict>(options.uniforms));

                // Declare encoding-checked slots and set symbolic defaults.
                for (const auto& prop : shader_uniforms) {
                    if (prop.property_type == "Texture") {
                        const bool has_expected_encoding = prop.expected_texture_encoding.has_value();
                        const tc_texture_encoding expected =
                            has_expected_encoding ? tgfx::to_tc_texture_encoding(*prop.expected_texture_encoding)
                                                  : TC_TEXTURE_ENCODING_LINEAR;
                        const bool declared =
                            has_expected_encoding
                                ? tc_material_phase_declare_texture(phase, prop.name.c_str(), expected)
                                : tc_material_phase_declare_texture_slot(phase, prop.name.c_str());
                        if (!declared) {
                            throw std::runtime_error("Failed to declare texture property '" + prop.name + "'");
                        }

                        std::string default_tex_name = "white";
                        if (std::holds_alternative<std::string>(prop.default_value)) {
                            default_tex_name = std::get<std::string>(prop.default_value);
                        }
                        if (default_tex_name != "white" && default_tex_name != "normal") {
                            throw std::runtime_error("Texture property '" + prop.name + "' has unsupported default '" +
                                                     default_tex_name + "'");
                        }
                        if (default_tex_name == "normal" && has_expected_encoding &&
                            expected != TC_TEXTURE_ENCODING_LINEAR) {
                            throw std::runtime_error("Texture property '" + prop.name +
                                                     "' cannot use normal default with sRGB encoding");
                        }

                        TcTexture& default_texture =
                            default_tex_name == "normal"
                                ? normal_tex
                                : (expected == TC_TEXTURE_ENCODING_SRGB ? srgb_white_tex : white_tex);
                        if (default_texture.is_valid() &&
                            !tc_material_phase_set_texture(phase, prop.name.c_str(), default_texture.handle)) {
                            throw std::runtime_error("Failed to bind default texture for '" + prop.name + "'");
                        }
                    }
                }

                // Override with provided textures
                if (!options.textures.is_none()) {
                    nb::dict tex_dict = nb::cast<nb::dict>(options.textures);
                    for (auto item : tex_dict) {
                        std::string key = nb::cast<std::string>(item.first);
                        nb::object val = nb::borrow<nb::object>(item.second);
                        TcTexture tex = require_tc_texture(val, "create_material_from_parsed(textures)");
                        if (!tc_material_phase_set_texture(phase, key.c_str(), tex.handle))
                            throw std::runtime_error("Failed to bind texture '" + key + "'");
                    }
                }

                // Set the authored color only through its explicit semantic type.
                if (!options.color.is_none()) {
                    if (!nb::isinstance<SrgbColor>(options.color))
                        throw std::invalid_argument("material color expects SrgbColor; numeric Vec4/tuples are rejected");
                    const SrgbColor c = nb::cast<SrgbColor>(options.color);
                    if (!tc_material_phase_set_srgb_color(phase, "u_color", tc_srgb_color{c.r, c.g, c.b, c.a}))
                        throw std::runtime_error("failed to set typed u_color uniform");
                }
            }

            commit_or_throw(draft);
            return mat;
        }

        // NOLINTNEXTLINE(readability-function-size): preserves the Python API; implementation uses
        // ParsedMaterialCreateOptions.
        TcMaterial create_material_from_parsed_py(const ShaderMultyPhaseProgramm& program,
                                                  nb::object color,
                                                  nb::object textures,
                                                  nb::object uniforms,
                                                  nb::object name,
                                                  nb::object source_path,
                                                  const std::string& shader_uuid,
                                                  nb::object default_white_texture,
                                                  nb::object default_normal_texture) {
            ParsedMaterialCreateOptions options;
            options.color = color;
            options.textures = textures;
            options.uniforms = uniforms;
            options.name = name;
            options.source_path = source_path;
            options.shader_uuid = shader_uuid;
            options.default_white_texture = default_white_texture;
            options.default_normal_texture = default_normal_texture;
            return create_material_from_parsed(program, options);
        }

    } // namespace

    void bind_material(nb::module_& m) {
        // Old MaterialPhase and Material classes removed - use TcMaterialPhase and TcMaterial
    }

    void bind_tc_material(nb::module_& m) {
        m.def("validate_bake_surface", [](const TcShader& shader) {
                  auto held = shader.read();
                  validate_bake_surface(held.get());
              },
              nb::arg("shader"), "Reject camera or lighting dependencies in an offline surface evaluator.");
        // tc_render_state struct
        nb::class_<tc_render_state>(m, "TcRenderState")
            .def(nb::init<>())
            .def_rw("polygon_mode", &tc_render_state::polygon_mode)
            .def_rw("cull", &tc_render_state::cull)
            .def_rw("depth_test", &tc_render_state::depth_test)
            .def_rw("depth_write", &tc_render_state::depth_write)
            .def_rw("blend", &tc_render_state::blend)
            .def_rw("blend_src", &tc_render_state::blend_src)
            .def_rw("blend_dst", &tc_render_state::blend_dst)
            .def_rw("depth_func", &tc_render_state::depth_func)
            .def_static("opaque", &tc_render_state_opaque)
            .def_static("transparent", &tc_render_state_transparent)
            .def_static("wireframe", &tc_render_state_wireframe);

        // Live references follow the current slot. Snapshot references retain
        // their exact publication and reject all writes.
        nb::class_<TcMaterialPhaseRef> phase_class(m, "TcMaterialPhase");
        bind_phase_writes(phase_class);
        phase_class
            .def("__eq__", [](const TcMaterialPhaseRef& a, const TcMaterialPhaseRef& b) {
                return tc_material_handle_eq(a.handle(), b.handle()) && a.index == b.index && a.version() == b.version();
            }, nb::is_operator())
            .def("__hash__", [](const TcMaterialPhaseRef& ref) {
                const auto owner = ref.handle();
                return nb::hash(nb::make_tuple(owner.index, owner.generation, ref.index, ref.version()));
            })
            .def_prop_ro("phase_mark", [](const TcMaterialPhaseRef& ref) {
                auto held = ref.read();
                return std::string(held->phases[ref.index].phase_mark);
            })
            .def_prop_ro("phase", [](const TcMaterialPhaseRef& ref) {
                auto held = ref.read();
                return held->phases[ref.index].phase;
            })
            .def_prop_ro("priority", [](const TcMaterialPhaseRef& ref) {
                auto held = ref.read();
                return held->phases[ref.index].priority;
            })
            .def_prop_ro("texture_count", [](const TcMaterialPhaseRef& ref) {
                auto held = ref.read();
                return held->phases[ref.index].texture_count;
            })
            .def_prop_ro("uniform_count", [](const TcMaterialPhaseRef& ref) {
                auto held = ref.read();
                return held->phases[ref.index].uniform_count;
            })
            .def_prop_ro("shader", [](const TcMaterialPhaseRef& ref) {
                auto held = ref.read();
                return TcShader(held->phases[ref.index].shader);
            })
            .def_prop_ro("textures", [](const TcMaterialPhaseRef& ref) {
                auto held = ref.read();
                return phase_textures(held.get_phase(ref.index), 1);
            })
            .def_prop_ro("uniforms", [](const TcMaterialPhaseRef& ref) {
                auto held = ref.read();
                return phase_uniforms(held.get_phase(ref.index), 1);
            })
            .def_prop_rw("state",
                         [](const TcMaterialPhaseRef& ref) {
                             auto held = ref.read();
                             return held->phases[ref.index].state;
                         },
                         [](const TcMaterialPhaseRef& ref, const tc_render_state& state) {
                             static_assert(std::has_unique_object_representations_v<tc_render_state>);
                             if (phase_unchanged(ref, [&](const tc_material_phase& phase) {
                                     return std::memcmp(&phase.state, &state, sizeof(state)) == 0;
                                 }))
                                 return;
                             ref.update([&](tc_material_phase* phase) {
                                 phase->state = state;
                                 return true;
                             });
                         })
            .def("get_uniform_srgb_color",
                 [](const TcMaterialPhaseRef& ref, const char* name) -> nb::object {
                     auto held = ref.read();
                     tc_srgb_color value;
                     if (!tc_material_phase_get_srgb_color(held.get_phase(ref.index), name, &value))
                         return nb::none();
                     return nb::cast(SrgbColor{value.r, value.g, value.b, value.a});
                 })
            .def("get_uniform_linear_color",
                 [](const TcMaterialPhaseRef& ref, const char* name) -> nb::object {
                     auto held = ref.read();
                     tc_linear_color value;
                     if (!tc_material_phase_get_linear_color(held.get_phase(ref.index), name, &value))
                         return nb::none();
                     return nb::cast(LinearColor{value.r, value.g, value.b, value.a});
                 })
            .def("set_available_marks", [](const TcMaterialPhaseRef& ref, const std::vector<std::string>& marks) {
                ref.update([&](tc_material_phase* phase) {
                    tc_phase_options options{};
                    for (const auto& mark : marks) {
                        require_phase_name(mark);
                        // Keep settings by name when a caller reorders or filters
                        // the list. Only newly added marks inherit the live state.
                        const tc_phase_option* previous = nullptr;
                        for (size_t i = 0; i < phase->options.count; ++i) {
                            if (mark == phase->options.entries[i].mark) {
                                previous = &phase->options.entries[i];
                                break;
                            }
                        }
                        if (!tc_phase_options_add(&options, mark.c_str(),
                                                  previous ? previous->priority : phase->priority,
                                                  previous ? previous->state : phase->state))
                            throw nb::value_error("invalid material phase mark");
                    }
                    phase->options = options;
                    return true;
                });
            })
            .def("get_available_marks", &get_marks)
            .def_prop_ro("available_marks", &get_marks)
            .def("set_phase_mark",
                 [](const TcMaterialPhaseRef& ref, const std::string& mark) {
                     require_phase_name(mark);
                     if (!ref.update([&](tc_material_phase* p) {
                             return tc_material_phase_select_mark(p, mark.c_str());
                         }))
                         throw nb::value_error("phase mark is not available for this phase");
                 },
                 nb::arg("mark"));

        nb::class_<TcMaterialRead>(m, "TcMaterialData")
            .def_prop_ro("uuid", [](const TcMaterialRead& held) { return std::string(held->header.uuid); })
            .def_prop_ro("name", [](const TcMaterialRead& held) {
                return std::string(held->header.name ? held->header.name : "");
            })
            .def_prop_ro("version", [](const TcMaterialRead& held) { return held->header.version; })
            .def_prop_ro("version_key", [](const TcMaterialRead& held) {
                return nb::make_tuple(held->self_handle.index, held->self_handle.generation, held->header.version);
            })
            .def_prop_ro("shader_name", [](const TcMaterialRead& held) { return std::string(held->shader_name); })
            .def_prop_ro("shader_program_uuid", [](const TcMaterialRead& held) {
                return std::string(held->shader_program_uuid);
            })
            .def_prop_ro("shader_program_version", [](const TcMaterialRead& held) {
                return held->shader_program_version;
            })
            .def_prop_ro("source_path", [](const TcMaterialRead& held) {
                return std::string(held->source_path ? held->source_path : "");
            })
            .def_prop_ro("active_phase_mark", [](const TcMaterialRead& held) {
                return std::string(held->active_phase_mark);
            })
            .def_prop_ro("phase_count", [](const TcMaterialRead& held) { return held->phase_count; })
            .def("get_phase", [](const TcMaterialRead& held, size_t index) -> std::optional<TcMaterialPhaseRef> {
                if (!held.get_phase(index))
                    return std::nullopt;
                return TcMaterialPhaseRef{{}, index, held};
            }, nb::arg("index"))
            .def_prop_ro("phases", [](const TcMaterialRead& held) { return read_phases(held, 0); })
            .def_prop_ro("texture_sources", &texture_sources)
            .def_prop_ro("uniforms", [](const TcMaterialRead& held) {
                return phase_uniforms(held->phases, held->phase_count);
            })
            .def_prop_ro("textures", [](const TcMaterialRead& held) {
                return phase_textures(held->phases, held->phase_count);
            });

        nb::class_<TcMaterial>(m, "TcMaterial")
            .def(nb::init<>())
            // kwargs constructor for Material API compatibility
            .def("__init__",
                 [](TcMaterial* self, nb::kwargs kwargs) {
                     // Create material - name is required
                     if (!kwargs.contains("name")) {
                         throw std::runtime_error("TcMaterial requires 'name' argument");
                     }
                     std::string mat_name = nb::cast<std::string>(kwargs["name"]);

                     TcMaterial mat = TcMaterial::create(mat_name, "");
                     if (!mat.is_valid()) {
                         throw std::runtime_error("Failed to create TcMaterial");
                     }

                     // Get shader
                     TcShader shader;
                     if (kwargs.contains("shader")) {
                         shader = nb::cast<TcShader>(kwargs["shader"]);
                     } else if (kwargs.contains("shader_programm")) {
                         shader = nb::cast<TcShader>(kwargs["shader_programm"]);
                     }

                     // Get render state
                     tc_render_state rs = tc_render_state_opaque();
                     if (kwargs.contains("render_state")) {
                         nb::object rs_obj = nb::borrow<nb::object>(kwargs["render_state"]);
                         if (nb::isinstance<tc_render_state>(rs_obj)) {
                             rs = nb::cast<tc_render_state>(rs_obj);
                         } else if (nb::isinstance<RenderState>(rs_obj)) {
                             RenderState old_rs = nb::cast<RenderState>(rs_obj);
                             rs.depth_test = old_rs.depth_test;
                             rs.depth_write = old_rs.depth_write;
                             rs.blend = old_rs.blend;
                             rs.cull = old_rs.cull;
                         }
                     }

                     std::string phase_mark = "opaque";
                     if (kwargs.contains("phase_mark")) {
                         phase_mark = nb::cast<std::string>(kwargs["phase_mark"]);
                         require_phase_name(phase_mark);
                     }

                     int priority = 0;
                     if (kwargs.contains("priority")) {
                         priority = nb::cast<int>(kwargs["priority"]);
                     }

                     auto draft = mat.edit();
                     if (!draft)
                         throw std::runtime_error("cannot edit material");
                     // Add phase with shader
                     tc_material_phase* phase = nullptr;
                     if (shader.is_valid()) {
                         phase = draft.add_phase(shader, phase_mark.c_str(), priority);
                         if (!phase)
                             throw std::runtime_error("failed to add material phase");
                         phase->state = rs;
                     }

                     // Set other properties
                     if (kwargs.contains("source_path")) {
                         draft->source_path = tc_intern_string(nb::cast<std::string>(kwargs["source_path"]).c_str());
                     }
                     if (kwargs.contains("shader_name")) {
                         detail::copy_c_string_truncated(draft->shader_name,
                                                         nb::cast<std::string>(kwargs["shader_name"]).c_str());
                     }

                     // Set color
                     if (kwargs.contains("color") && !kwargs["color"].is_none() && phase) {
                         nb::object color_obj = nb::borrow<nb::object>(kwargs["color"]);
                         if (!nb::isinstance<SrgbColor>(color_obj)) {
                             tc::Log::error(
                                 "TcMaterial(color) expects SrgbColor; Vec4, tuples, and buffers are rejected");
                             throw std::invalid_argument("TcMaterial(color) expects SrgbColor");
                         }
                         const SrgbColor c = nb::cast<SrgbColor>(color_obj);
                         if (!tc_material_phase_set_srgb_color(phase, "u_color", tc_srgb_color{c.r, c.g, c.b, c.a}))
                             throw std::runtime_error("failed to set typed u_color uniform");
                     }

                     // Set textures
                     if (kwargs.contains("textures") && !kwargs["textures"].is_none() && phase) {
                         nb::dict tex_dict = nb::cast<nb::dict>(kwargs["textures"]);
                         for (auto item : tex_dict) {
                             std::string key = nb::cast<std::string>(item.first);
                             nb::object val = nb::borrow<nb::object>(item.second);
                             TcTexture tex = require_tc_texture(val, "TcMaterial(textures)");
                             if (!tc_material_phase_set_texture(phase, key.c_str(), tex.handle))
                                 throw std::runtime_error("failed to set texture '" + key + "'");
                         }
                     }

                     if (kwargs.contains("uniforms") && !kwargs["uniforms"].is_none() && phase)
                         apply_phase_uniforms(phase, nb::cast<nb::dict>(kwargs["uniforms"]));

                     commit_or_throw(draft);
                     // Use placement new to construct in-place
                     new (self) TcMaterial(std::move(mat));
                 })
            .def_static("from_uuid", &TcMaterial::from_uuid, nb::arg("uuid"))
            .def_static("declare", [](const std::string& uuid, const std::string& name) {
                return TcMaterial::adopt(tc_material_declare(uuid.c_str(), name.c_str()));
            }, nb::arg("uuid"), nb::arg("name") = "")
            .def_static("from_name", &TcMaterial::from_name, nb::arg("name"))
            .def_static("get_or_create", &TcMaterial::get_or_create, nb::arg("uuid"), nb::arg("name"))
            .def_static("create", &TcMaterial::create, nb::arg("name"), nb::arg("uuid_hint") = "")
            .def(
                "copy",
                [](const TcMaterial& self, const std::string& new_uuid) { return TcMaterial::copy(self, new_uuid); },
                nb::arg("new_uuid") = "")
            .def_prop_ro("is_valid", &TcMaterial::is_valid)
            .def_prop_ro("is_loaded", &TcMaterial::is_loaded)
            .def("read", [](const TcMaterial& self) -> std::optional<TcMaterialRead> {
                auto held = self.read_loaded();
                if (!held)
                    return std::nullopt;
                return held;
            }, "Retain the current publication, loading it if necessary. Uniforms remain live within it.")
            .def("read_phases", [](const TcMaterial& self, tc_phase_mask phase) {
                return read_phases(self.read_loaded(), phase);
            }, nb::arg("phase") = 0, "Take read-only snapshots of all matching phases in one version.")
            .def("set_params", &set_params, nb::arg("params"), nb::arg("phase") = 0,
                 nb::arg("textures") = nb::none(), nb::arg("expected_version") = nb::none(),
                 nb::arg("cull") = nb::none(),
                 "Update matching phases atomically and return their read-only snapshots. Zero selects all phases. "
                 "An explicit cull value applies to all marks of each selected phase.")
            .def("_same_record", [](const TcMaterial& self, const TcMaterial& other) {
                return self.is_valid() && tc_material_handle_eq(self.handle, other.handle);
            })
            .def("_unpublish", [](const TcMaterial& self) { return tc_material_unpublish(self.handle); })
            .def_prop_ro("uuid", &TcMaterial::uuid)
            .def_prop_rw("name", &TcMaterial::name, &TcMaterial::set_name)
            .def_prop_ro("version", &TcMaterial::version)
            .def_prop_rw("shader_name", &TcMaterial::shader_name, &TcMaterial::set_shader_name)
            .def_prop_ro("shader_program_uuid", &TcMaterial::shader_program_uuid)
            .def_prop_ro("shader_program_version", &TcMaterial::shader_program_version)
            .def("set_shader_program_dependency",
                 [](TcMaterial& self, const char* uuid, uint32_t version, std::optional<uint32_t> expected) {
                     auto draft = self.edit();
                     if (!draft || (expected && draft->header.version != *expected))
                         throw std::runtime_error("material changed before shader dependency update");
                     detail::copy_c_string_truncated(draft->shader_program_uuid, uuid);
                     draft->shader_program_version = version;
                     commit_or_throw(draft);
                 },
                 nb::arg("uuid"),
                 nb::arg("version"),
                 nb::arg("expected_version") = nb::none())
            .def_prop_rw("source_path", &TcMaterial::source_path, &TcMaterial::set_source_path)
            .def_prop_ro("phase_count", &TcMaterial::phase_count)
            .def(
                "get_phase",
                [](const TcMaterial& self, size_t index) -> std::optional<TcMaterialPhaseRef> {
                    auto held = self.read_loaded();
                    if (!held.get_phase(index))
                        return std::nullopt;
                    return TcMaterialPhaseRef{self, index};
                },
                nb::arg("index"))
            .def_prop_ro("phases",
                         [](TcMaterial& self) {
                             nb::list result;
                             const size_t count = self.phase_count();
                             for (size_t i = 0; i < count; ++i)
                                 result.append(nb::cast(TcMaterialPhaseRef{self, i}));
                             return result;
                         })
            .def(
                "default_phase",
                [](const TcMaterial& self) -> std::optional<TcMaterialPhaseRef> {
                    auto held = self.read_loaded();
                    if (!held.default_phase())
                        return std::nullopt;
                    return TcMaterialPhaseRef{self, 0};
                })
            .def("clear_phases", &TcMaterial::clear_phases)
            .def("replace_content", [](TcMaterial& self, const TcMaterial& source, std::optional<uint32_t> expected) {
                return self.replace_content(source, expected.value_or(self.version()));
            }, nb::arg("source"), nb::arg("expected_version") = nb::none())
            .def(
                "add_phase",
                [](TcMaterial& self, TcShader& shader, const std::string& phase_mark, int priority) {
                    require_phase_name(phase_mark);
                    if (!shader.is_valid()) {
                        tc::Log::error("Failed to add phase '%s' to material '%s': shader is invalid",
                                       phase_mark.c_str(),
                                       self.name());
                        throw std::runtime_error("TcMaterial.add_phase requires a valid TcShader");
                    }

                    auto draft = self.edit();
                    tc_material_phase* phase = draft.add_phase(shader, phase_mark.c_str(), priority);
                    if (!phase) {
                        tc::Log::error("Failed to add phase '%s' to material '%s'", phase_mark.c_str(), self.name());
                        throw std::runtime_error("Failed to add material phase");
                    }
                    const size_t index = phase->owner_phase_index;
                    commit_or_throw(draft);
                    return TcMaterialPhaseRef{self, index};
                },
                nb::arg("shader"),
                nb::arg("phase_mark") = "opaque",
                nb::arg("priority") = 0)
            .def(
                "add_phase_from_sources",
                [](TcMaterial& self,
                   const std::string& vertex_source,
                   const std::string& fragment_source,
                   const std::string& geometry_source,
                   const std::string& shader_name,
                   const std::string& phase_mark,
                   int priority,
                   const tc_render_state& state,
                   const std::string& shader_uuid,
                   std::optional<int> language,
                   int artifact_policy,
                   const std::string& vertex_entry,
                   const std::string& fragment_entry,
                   const std::string& geometry_entry) {
                    require_phase_name(phase_mark);
                    if (!language.has_value()) {
                        tc::Log::error("TcMaterial.add_phase_from_sources requires an explicit shader language");
                        throw std::invalid_argument(
                            "TcMaterial.add_phase_from_sources requires an explicit shader language");
                    }
                    tc_shader_language shader_language = static_cast<tc_shader_language>(*language);
                    tc_shader_artifact_policy shader_artifact_policy =
                        static_cast<tc_shader_artifact_policy>(artifact_policy);
                    std::string vs = vertex_source;
                    std::string fs = fragment_source;
                    std::string gs;
                    const char* gs_ptr = nullptr;
                    if (!geometry_source.empty()) {
                        gs = geometry_source;
                        gs_ptr = gs.c_str();
                    }
                    TcMaterialPhaseFromSourcesInfo phase_info;
                    phase_info.shader.sources.vertex = vs;
                    phase_info.shader.sources.fragment = fs;
                    if (gs_ptr) {
                        phase_info.shader.sources.geometry = gs;
                    }
                    phase_info.shader.sources.name = shader_name;
                    phase_info.shader.sources.vertex_entry = vertex_entry;
                    phase_info.shader.sources.fragment_entry = fragment_entry;
                    phase_info.shader.sources.geometry_entry = geometry_entry;
                    phase_info.shader.uuid = shader_uuid;
                    phase_info.shader.language = shader_language;
                    phase_info.shader.artifact_policy = shader_artifact_policy;
                    phase_info.phase_mark = phase_mark;
                    phase_info.priority = priority;
                    phase_info.state = state;

                    auto draft = self.edit();
                    const auto* phase = draft.add_phase_from_sources(phase_info);
                    if (!phase)
                        throw std::runtime_error("failed to add material phase from sources");
                    const size_t index = phase->owner_phase_index;
                    commit_or_throw(draft);
                    return TcMaterialPhaseRef{self, index};
                },
                nb::arg("vertex_source"),
                nb::arg("fragment_source"),
                nb::arg("geometry_source") = "",
                nb::arg("shader_name") = "",
                nb::arg("phase_mark") = "opaque",
                nb::arg("priority") = 0,
                nb::arg("state") = tc_render_state_opaque(),
                nb::arg("shader_uuid") = "",
                nb::arg("language") = nb::none(),
                nb::arg("artifact_policy") = static_cast<int>(TC_SHADER_ARTIFACT_OPTIONAL),
                nb::arg("vertex_entry") = "",
                nb::arg("fragment_entry") = "",
                nb::arg("geometry_entry") = "")
            .def("bump_version", &TcMaterial::bump_version)
            // Color
            .def_prop_rw(
                "color",
                [](const TcMaterial& self) -> nb::object {
                    auto c = self.uniform_srgb_color("u_color");
                    if (!c.has_value())
                        return nb::none();
                    return nb::cast(c.value());
                },
                [](TcMaterial& self, nb::object val) {
                    if (val.is_none())
                        return;
                    if (!nb::isinstance<SrgbColor>(val)) {
                        tc::Log::error("TcMaterial.color expects SrgbColor; Vec4, tuples, and buffers are rejected");
                        throw std::invalid_argument("TcMaterial.color expects SrgbColor");
                    }
                    const SrgbColor c = nb::cast<SrgbColor>(val);
                    if (!self.set_uniform_srgb_color("u_color", c)) {
                        tc::Log::error("TcMaterial.color failed to set typed u_color uniform");
                        throw std::runtime_error("failed to set TcMaterial.color");
                    }
                })
            .def("set_uniform_srgb_color",
                 [](TcMaterial& self, const char* name, const SrgbColor& c) {
                     if (!self.set_uniform_srgb_color(name, c))
                         throw std::runtime_error(std::string("failed to set sRGB color uniform '") + name + "'");
                 })
            .def("set_uniform_linear_color",
                 [](TcMaterial& self, const char* name, const LinearColor& c) {
                     if (!self.set_uniform_linear_color(name, c))
                         throw std::runtime_error(std::string("failed to set linear color uniform '") + name + "'");
                 })
            // Uniforms
            .def("set_uniform_float", &TcMaterial::set_uniform_float)
            .def("set_uniform_bool", &TcMaterial::set_uniform_bool)
            .def("set_uniform_int", &TcMaterial::set_uniform_int)
            .def("set_uniform_vec3", &TcMaterial::set_uniform_vec3)
            .def("set_uniform_vec4", &TcMaterial::set_uniform_vec4)
            .def("set_uniform_mat4",
                 [](TcMaterial& self, const char* name, const Mat44f& mat) { self.set_uniform_mat4(name, mat); })
            .def("set_uniform_mat4",
                 [](TcMaterial& self, const char* name, const Mat44& mat) {
                     self.set_uniform_mat4(name, mat.to_float());
                 })
            .def(
                "set_texture",
                [](TcMaterial& self, const char* name, TcTexture& tex, const char* target, const char* channel) -> size_t {
                    require_texture_record(tex);
                    if (!*target)
                        return self.set_texture(name, tex);
                    auto draft = self.edit();
                    const auto count = tc_material_set_texture(draft.get(), name, tex.handle);
                    if (!count || !tc_material_set_texture_source(draft.get(), name, "render_target", target, channel))
                        return 0;
                    commit_or_throw(draft);
                    return count;
                },
                nb::arg("name"),
                nb::arg("texture"),
                nb::arg("render_target") = "",
                nb::arg("channel") = "color",
                "Set a texture and optional symbolic render target atomically across all phases.")
            .def(
                "set_texture_source",
                [](TcMaterial& self,
                   const char* uniform_name,
                   const char* kind,
                   const char* source_name,
                   const char* channel) {
                    if (!self.set_texture_source(uniform_name, kind, source_name, channel)) {
                        throw std::runtime_error(std::string("failed to set texture source for '") + uniform_name +
                                                 "'");
                    }
                },
                nb::arg("uniform_name"),
                nb::arg("kind"),
                nb::arg("source_name"),
                nb::arg("channel"))
            .def("clear_texture_source", &TcMaterial::clear_texture_source, nb::arg("uniform_name"))
            .def_prop_ro("texture_sources", [](const TcMaterial& self) {
                return texture_sources(self.read_loaded());
            })
            .def_prop_rw("active_phase_mark", &TcMaterial::active_phase_mark,
                         [](TcMaterial& self, const std::string& mark) {
                             if (!mark.empty())
                                 require_phase_name(mark);
                             if (!self.set_active_phase_mark(mark.c_str()))
                                 throw std::runtime_error("failed to set active material phase");
                         })
            .def_prop_ro("uniforms", [](const TcMaterial& self) {
                auto held = self.read_loaded();
                return held ? phase_uniforms(held->phases, held->phase_count) : nb::dict();
            })
            .def_prop_ro("textures", [](const TcMaterial& self) {
                auto held = self.read_loaded();
                return held ? phase_textures(held->phases, held->phase_count) : nb::dict();
            })
            .def_prop_ro("shader", [](const TcMaterial& self) {
                auto held = self.read_loaded();
                const auto* phase = held.default_phase();
                return phase ? TcShader(phase->shader) : TcShader{};
            })
            // Serialization
            .def("serialize", [](const TcMaterial& self) {
                nb::dict d;
                if (!self.is_valid()) {
                    d["type"] = "none";
                    return d;
                }
                d["uuid"] = self.uuid();
                d["name"] = self.name();
                d["type"] = "uuid";
                return d;
            });

        m.def("_publish_material", &publish_material,
              nb::arg("material"), nb::arg("expected_version"), nb::arg("name"), nb::arg("source_path"),
              nb::arg("shader_name"), nb::arg("program_uuid"), nb::arg("program_version"), nb::arg("phases"),
              nb::arg("uniforms"), nb::arg("textures"), nb::arg("sources"),
              nb::kw_only(), nb::arg("texture_slots") = nb::none(),
              "Publish all phases and their shared parameter values if the material version still matches.");

        m.def("create_material_from_parsed",
              &create_material_from_parsed_py,
              nb::arg("program"),
              nb::arg("color") = nb::none(),
              nb::arg("textures") = nb::none(),
              nb::arg("uniforms") = nb::none(),
              nb::arg("name") = nb::none(),
              nb::arg("source_path") = nb::none(),
              nb::arg("shader_uuid") = "",
              nb::arg("default_white_texture") = nb::none(),
              nb::arg("default_normal_texture") = nb::none(),
              "Create a TcMaterial from a parsed ShaderMultyPhaseProgramm");

        m.def("configure_shader_from_parsed",
              &publish_parsed_program, nb::arg("target"), nb::arg("expected_version"),
              nb::arg("program").lock(), nb::arg("name"), nb::arg("source_path") = "",
              "Build and atomically publish a parsed program and its phases at the expected version.");

        // Material registry info functions
        m.def(
            "tc_material_get_all_info",
            []() -> nb::list {
                nb::list result;
                size_t count = 0;
                std::unique_ptr<tc_material_info[], decltype(&tc_material_free_all_info)> infos(
                    tc_material_get_all_info(&count), &tc_material_free_all_info);
                if (!infos)
                    return result;

                for (size_t i = 0; i < count; i++) {
                    nb::dict d;
                    d["uuid"] = infos[i].uuid;
                    d["name"] = infos[i].name ? infos[i].name : "";
                    d["ref_count"] = infos[i].ref_count;
                    d["version"] = infos[i].version;
                    d["phase_count"] = infos[i].phase_count;
                    d["texture_count"] = infos[i].texture_count;
                    d["is_loaded"] = infos[i].is_loaded != 0;
                    result.append(d);
                }

                return result;
            },
            "Get info for all materials in the registry");

        m.def(
            "tc_material_count",
            []() -> size_t { return tc_material_count(); },
            "Get number of materials in the registry");
    }

} // namespace termin
