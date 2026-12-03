#include "slang_reflection.hpp"

#include "backend_patchers.hpp"
#include "compiler_support.hpp"

#include <tcbase/trent/json.h>
#include <tgfx/resources/tc_shader_abi.h>

#include <algorithm>
#include <iostream>
#include <limits>

namespace termin_shaderc::internal {

    bool reflect_program_source(const std::string& source, const std::string& slangc,
                                const std::vector<std::string>& common_slang_args,
                                const std::string& output, std::string& json) {
        const std::string path = output + ".program.reflection.json";
        std::vector<std::string> args{slangc, source, "-no-codegen", "-reflection-json", path};
        args.insert(args.end(), common_slang_args.begin(), common_slang_args.end());
        const int rc = run_command(args);
        const bool ok = rc == 0 && read_file(path, json);
        std::error_code ec;
        std::filesystem::remove(path, ec);
        if (ec) {
            std::cerr << "termin_shaderc: failed to remove " << path << ": " << ec.message() << "\n";
            return false;
        }
        if (rc != 0)
            std::cerr << "termin_shaderc: Slang reflection for " << source << " failed with exit code " << rc << "\n";
        return ok;
    }

    static bool read_array_counts(const std::string& json, const std::filesystem::path& path,
                                  std::unordered_map<std::string, uint32_t>& counts) {
        try {
            const nos::trent layout = nos::json::parse(json);
            const nos::trent& parameters = layout["parameters"];
            if (!parameters.is_list()) {
                std::cerr << "termin_shaderc: Slang reflection lacks parameters in " << path << "\n";
                return false;
            }
            for (const nos::trent& parameter : parameters.as_list()) {
                if (!parameter["name"].is_string()) {
                    continue;
                }
                const std::string& name = parameter["name"].as_string();
                const auto* abi = tc_shader_abi_find_resource(name.c_str());
                auto requested = counts.find(abi ? abi->canonical_name : name);
                if (requested == counts.end() || requested->second != 0) {
                    continue;
                }
                const nos::trent* type = &parameter["type"];
                if (!(*type)["kind"].is_string() || (*type)["kind"].as_string() != "array") {
                    continue;
                }
                uint32_t extent = 1;
                do {
                    const nos::trent& size = (*type)["elementCount"];
                    const auto count = size.is_numer() ? size.as_integer() : 0;
                    if (count <= 0 || count > std::numeric_limits<uint32_t>::max() / extent) {
                        std::cerr << "termin_shaderc: invalid resource array size for '" << name
                                  << "' in " << path << "\n";
                        return false;
                    }
                    extent *= static_cast<uint32_t>(count);
                    type = &(*type)["elementType"];
                } while ((*type)["kind"].is_string() && (*type)["kind"].as_string() == "array");
                requested->second = extent;
            }
        } catch (const std::exception& error) {
            std::cerr << "termin_shaderc: failed to read Slang reflection in " << path << ": " << error.what() << "\n";
            return false;
        }
        return true;
    }

    bool collect_program_array_counts(const CompileOptions& options,
                                      const std::vector<std::string>& common_slang_args,
                                      const std::filesystem::path& stage_reflection_path,
                                      const std::string& slangc,
                                      std::unordered_map<std::string, uint32_t>& counts) {
        auto all_resolved = [&]() {
            return std::all_of(counts.begin(), counts.end(), [](const auto& item) { return item.second != 0; });
        };
        if (all_resolved()) {
            return true;
        }
        std::string json;
        if (!read_file(stage_reflection_path.string(), json) || !read_array_counts(json, stage_reflection_path, counts)) {
            return false;
        }
        for (const std::string& source : options.program_sources) {
            if (all_resolved()) {
                return true;
            }
            std::error_code ec;
            if (std::filesystem::equivalent(source, options.input, ec)) {
                continue;
            }
            if (!reflect_program_source(source, slangc, common_slang_args, options.output, json) ||
                !read_array_counts(json, source, counts)) {
                return false;
            }
        }
        for (const auto& [name, count] : counts) {
            if (!count) {
                std::cerr << "termin_shaderc: could not resolve resource array extent for '" << name << "'\n";
                return false;
            }
        }
        return true;
    }

} // namespace termin_shaderc::internal
