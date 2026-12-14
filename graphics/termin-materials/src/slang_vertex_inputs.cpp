#include <termin/materials/slang_vertex_inputs.hpp>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <span>
#include <string>
#include <unordered_map>

namespace termin {
    namespace {
        using Tokens = std::span<const std::string_view>;
        using Inputs = std::vector<tc_shader_contract_vertex_input>;

        // Keep identifiers and punctuation. Comments and string literals (e.g.
        // shader attributes) cannot contribute declarations or delimiters.
        std::vector<std::string_view> tokenize(std::string_view src) {
            std::vector<std::string_view> result;
            for (size_t i = 0; i < src.size();) {
                if (std::isspace(static_cast<unsigned char>(src[i]))) {
                    ++i;
                } else if (src.substr(i, 2) == "//") {
                    i = src.find('\n', i + 2);
                } else if (src.substr(i, 2) == "/*") {
                    const auto end = src.find("*/", i + 2);
                    if (end == src.npos)
                        break;
                    i = end + 2;
                } else if (src[i] == '"' || src[i] == '\'') {
                    const char quote = src[i++];
                    while (i < src.size() && src[i] != quote)
                        i += src[i] == '\\' ? 2 : 1;
                    ++i;
                } else {
                    const auto identifier = [](unsigned char c) {
                        return std::isalnum(c) || c == '_';
                    };
                    const size_t start = i++;
                    if (identifier(src[start]))
                        while (i < src.size() && identifier(src[i]))
                            ++i;
                    result.push_back(src.substr(start, i - start));
                }
            }
            return result;
        }

        // Find a delimiter at the current nesting level, skipping parameter
        // attributes, function bodies and other nested declarations.
        size_t delimiter(Tokens tokens, std::string_view end) {
            size_t depth = 0;
            for (size_t i = 0; i < tokens.size(); ++i) {
                const auto t = tokens[i];
                if (depth == 0 && t == end)
                    return i;
                if (t == "(" || t == "{" || t == "[")
                    ++depth;
                else if (t == ")" || t == "}" || t == "]") {
                    if (!depth)
                        break;
                    --depth;
                }
            }
            return tokens.size();
        }

        void append_semantic(Inputs& inputs, std::string_view semantic, std::string_view type) {
            std::string key(semantic);
            for (char& c : key)
                c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
            if (key.ends_with('0'))
                key.pop_back();
            static constexpr struct {
                std::string_view slang;
                const char* mesh;
                tc_shader_contract_value_type type;
            } attributes[] = {
                {"POSITION", "position", TC_SHADER_CONTRACT_VALUE_FLOAT3},
                {"NORMAL", "normal", TC_SHADER_CONTRACT_VALUE_FLOAT3},
                {"TEXCOORD", "uv", TC_SHADER_CONTRACT_VALUE_FLOAT2},
                {"TANGENT", "tangent", TC_SHADER_CONTRACT_VALUE_FLOAT4},
                {"BLENDINDICES", "joints", TC_SHADER_CONTRACT_VALUE_FLOAT4},
                {"BLENDWEIGHT", "weights", TC_SHADER_CONTRACT_VALUE_FLOAT4},
                {"COLOR", "color", TC_SHADER_CONTRACT_VALUE_FLOAT4},
            };
            for (const auto& attr : attributes) {
                if (key != attr.slang)
                    continue;
                for (const auto& input : inputs)
                    if (std::string_view(input.semantic) == attr.mesh)
                        return;
                tc_shader_contract_vertex_input input{};
                std::snprintf(input.semantic, sizeof(input.semantic), "%s", attr.mesh);
                input.type = key == "COLOR" && type == "float3" ? TC_SHADER_CONTRACT_VALUE_FLOAT3 : attr.type;
                input.required = 1;
                inputs.push_back(input);
                return;
            }
        }

        void read_input(Inputs& inputs, Tokens decl, const std::unordered_map<std::string_view, Tokens>& structs) {
            if (std::find(decl.begin(), decl.end(), "out") != decl.end() ||
                std::find(decl.begin(), decl.end(), "uniform") != decl.end())
                return;
            const size_t colon = delimiter(decl, ":");
            if (colon >= 2 && colon + 1 < decl.size()) {
                append_semantic(inputs, decl[colon + 1], decl[colon - 2]);
                return;
            }
            if (decl.size() < 2)
                return;
            const auto it = structs.find(decl[decl.size() - 2]);
            if (it == structs.end())
                return;
            auto fields = it->second;
            while (!fields.empty()) {
                const size_t end = delimiter(fields, ";");
                if (end == fields.size())
                    break;
                const size_t field_colon = delimiter(fields.first(end), ":");
                if (field_colon >= 2 && field_colon + 1 < end)
                    append_semantic(inputs, fields[field_colon + 1], fields[field_colon - 2]);
                fields = fields.subspan(end + 1);
            }
        }
    } // namespace

    std::vector<tc_shader_contract_vertex_input> slang_vertex_inputs(std::string_view source, std::string_view entry) {
        const auto tokens = tokenize(source);
        std::unordered_map<std::string_view, Tokens> structs;
        Tokens params;
        Tokens rest(tokens);
        while (!rest.empty()) {
            const auto open = rest.front();
            if (open != "{" && open != "(" && open != "[") {
                rest = rest.subspan(1);
                continue;
            }
            const auto body = rest.subspan(1);
            const auto end = delimiter(body, open == "{" ? "}" : open == "(" ? ")" : "]");
            if (end == body.size())
                break;
            const size_t i = tokens.size() - rest.size();
            if (open == "{" && i >= 2 && tokens[i - 2] == "struct")
                structs[tokens[i - 1]] = body.first(end);
            if (open == "(" && i >= 1 && tokens[i - 1] == entry)
                params = body.first(end);
            rest = body.subspan(end + 1);
        }
        Inputs inputs;
        while (!params.empty()) {
            const size_t end = delimiter(params, ",");
            read_input(inputs, params.first(end), structs);
            if (end == params.size())
                break;
            params = params.subspan(end + 1);
        }
        return inputs;
    }
} // namespace termin
