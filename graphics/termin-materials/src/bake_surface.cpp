#include <termin/materials/bake_surface.hpp>
#include <termin/materials/surface_contract_registry.h>

#include <tcbase/tc_log.h>
#include <tgfx/resources/tc_shader.h>

#include <cctype>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace termin {
    namespace {
        [[noreturn]] void reject(const std::string& reason) {
            tc_log_error("[SurfaceBake] %s", reason.c_str());
            throw std::invalid_argument(reason);
        }

        // Surface metadata describes the material-owned resources. Imported
        // engine modules can introduce implicit dependencies outside that list.
        // Screen position may appear in a standard FragmentInput declaration,
        // but the evaluator must not read it as a material parameter.
        std::vector<std::string_view> tokens(std::string_view source) {
            std::vector<std::string_view> result;
            while (!source.empty()) {
                if (source.starts_with("//") || source.starts_with("/*")) {
                    const auto end = source.starts_with("//") ? std::string_view("\n") : std::string_view("*/");
                    const auto i = source.find(end, 2);
                    if (i == source.npos)
                        break;
                    source.remove_prefix(i + end.size());
                } else if (source.front() == '"') {
                    source.remove_prefix(1);
                    while (!source.empty()) {
                        const char c = source.front();
                        source.remove_prefix(1);
                        if (c == '"')
                            break;
                        if (c == '\\' && !source.empty())
                            source.remove_prefix(1);
                    }
                } else if (std::isspace(static_cast<unsigned char>(source.front()))) {
                    source.remove_prefix(1);
                } else {
                    size_t length = 0;
                    while (length < source.size() &&
                           (std::isalnum(static_cast<unsigned char>(source[length])) || source[length] == '_')) {
                        ++length;
                    }
                    if (!length)
                        length = 1;
                    result.push_back(source.substr(0, length));
                    source.remove_prefix(length);
                }
            }
            return result;
        }
    } // namespace

    void validate_bake_surface(const tc_shader* shader) {
        tc_shader_surface_producer_view surface{};
        if (!shader || !tc_shader_get_surface_producer_view(shader, &surface) || !surface.contract_id ||
            std::string_view(surface.contract_id) != TC_STANDARD_PBR_SURFACE_CONTRACT_ID ||
            surface.contract_version != TC_STANDARD_PBR_SURFACE_CONTRACT_VERSION || !surface.evaluator_source) {
            reject("Diffuse baking requires an opaque @surface termin.surface.standard-pbr:1 material. "
                   "Use CookTorrancePBR or disable bounce lighting.");
        }
        for (uint32_t i = 0; i < surface.resource_count; ++i) {
            const auto& resource = surface.resources[i];
            if (resource.scope != TC_SHADER_RESOURCE_SCOPE_MATERIAL)
                reject(std::string("Bake surface depends on non-material resource: ") + resource.name);
        }

        const auto words = tokens(surface.evaluator_source);
        std::vector<std::string_view> screen_inputs;
        for (size_t i = 2; i < words.size(); ++i) {
            if (words[i - 1] == ":" && (words[i] == "SV_Position" || words[i] == "SV_POSITION"))
                screen_inputs.push_back(words[i - 2]);
        }
        for (size_t i = 0; i < words.size(); ++i) {
            const auto word = words[i];
            if (word == "get_camera_position" || word == "u_view" || word == "u_projection" ||
                word == "u_model" || word == "per_frame" || word == "u_camera_light_count" ||
                word == "termin_lighting" || word == "termin_shadows" || word == "termin_sky_visibility" ||
                word == "termin_ibl" || word == "termin_ibl_specular" || word == "termin_lightmap" ||
                word == "termin_standard_pbr") {
                reject("Bake surface must be independent of camera and lighting: " + std::string(word));
            }
            if (i > 0 && words[i - 1] == ".") {
                for (auto input : screen_inputs) {
                    if (word == input)
                        reject("Bake surface cannot read screen position: " + std::string(word));
                }
            }
        }
    }
} // namespace termin
