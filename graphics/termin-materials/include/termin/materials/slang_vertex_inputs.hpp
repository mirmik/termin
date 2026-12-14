#pragma once

#include <string_view>
#include <vector>
#include <termin/materials/termin_materials_api.h>
#include <tgfx/resources/tc_shader.h>

namespace termin {
    // Mesh semantics declared by the selected Slang entry, before artifact reflection.
    TERMIN_MATERIALS_API std::vector<tc_shader_contract_vertex_input>
    slang_vertex_inputs(std::string_view source, std::string_view entry);
}
