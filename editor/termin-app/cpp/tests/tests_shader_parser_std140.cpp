#include "guard_main.h"
#include "termin/materials/shader_parser.hpp"
#include "termin/render/shader_skinning.hpp"
#include <termin/geom/color.hpp>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

using termin::compute_std140_layout;
using termin::get_skinned_shader;
using termin::MaterialProperty;
using termin::parse_shader_text;
using termin::std140_pack;
using termin::std140_size_align;
using termin::strip_uniform_decls;
using termin::synthesize_material_ubo_slang;
using termin::TcShader;

static MaterialProperty mk(const char* name, const char* type) {
    return MaterialProperty(name, type, std::monostate{});
}

static MaterialProperty mk_float(const char* name, double v) {
    return MaterialProperty(name, "Float", v);
}

static MaterialProperty mk_vec(const char* name, const char* type, std::vector<double> values) {
    return MaterialProperty(name, type, std::move(values));
}

// Read a float from a packed buffer at a byte offset.
static float read_float_at(const std::vector<uint8_t>& buf, uint32_t offset) {
    float v = 0.0f;
    std::memcpy(&v, buf.data() + offset, sizeof(float));
    return v;
}

static int32_t read_int_at(const std::vector<uint8_t>& buf, uint32_t offset) {
    int32_t v = 0;
    std::memcpy(&v, buf.data() + offset, sizeof(int32_t));
    return v;
}

TEST_CASE("std140: field sizes and base alignment") {
    const auto check = [](const char* type, uint32_t size, uint32_t alignment) {
        const auto [actual_size, actual_alignment] = std140_size_align(type);
        if (actual_size != size || actual_alignment != alignment)
            FAIL(std::string(type) + " size/alignment: " + std::to_string(actual_size) + "/" +
                 std::to_string(actual_alignment));
    };
    for (const char* scalar : {"Float", "Int", "Bool"})
        check(scalar, 4, 4);
    check("Vec2", 8, 8);
    check("Vec3", 12, 16);
    for (const char* vec4 : {"Vec4", "SrgbColor", "LinearColor"})
        check(vec4, 16, 16);
    check("Mat4", 64, 16);
    check("Texture", 0, 0);
    check("Color", 0, 0);
}

TEST_CASE("synthesize: emits Slang MaterialParams block with correct types and order") {
    std::vector<MaterialProperty> props = {
        mk("u_strength", "Float"),
        mk("u_tint", "SrgbColor"),
        mk("u_enabled", "Bool"),
        mk("u_view", "Mat4"),
    };
    const auto layout = compute_std140_layout(props);
    std::string slang = synthesize_material_ubo_slang(layout);

    CHECK(slang.find("struct MaterialParams") != std::string::npos);
    CHECK(slang.find("[[TerminScope(\"material\")]]") != std::string::npos);
    CHECK(slang.find("ConstantBuffer<MaterialParams> material;") != std::string::npos);
    CHECK(slang.find("register(") == std::string::npos);
    CHECK(slang.find("float u_strength;") != std::string::npos);
    CHECK(slang.find("float4 u_tint;") != std::string::npos);
    CHECK(slang.find("int u_enabled;") != std::string::npos);
    CHECK(slang.find("column_major float4x4 u_view;") != std::string::npos);
    CHECK(slang.find("u_strength") < slang.find("u_tint"));
    CHECK(slang.find("u_tint") < slang.find("u_enabled"));
}

TEST_CASE("synthesize: empty layout yields empty string") {
    CHECK(synthesize_material_ubo_slang({}).empty());
}

TEST_CASE("tc_shader: material UBO layout stores pack metadata without resource binding") {
    const tc_shader_create_desc shader_desc = {
        {"#version 450 core\nvoid main() { gl_Position = vec4(0.0); }\n",
         "#version 450 core\nlayout(location=0) out vec4 FragColor; void main() { FragColor = vec4(1.0); }\n",
         nullptr,
         "resource-layout-test",
         nullptr,
         nullptr,
         nullptr,
         nullptr},
        "00000000-0000-0000-0001-000000000099",
        TC_SHADER_LANGUAGE_GLSL,
        TC_SHADER_ARTIFACT_OPTIONAL};
    auto owner = TcShader::adopt(tc_shader_from_sources_desc(&shader_desc));
    REQUIRE(owner.is_valid());
    auto draft = owner.edit();
    tc_shader* shader = draft.get();
    REQUIRE(shader != nullptr);

    const tc_material_ubo_entry entries[] = {
        {"srgb_tint", "SrgbColor", 0, 16},
        {"linear_tint", "LinearColor", 16, 16},
        {"raw_value", "Vec4", 32, 16},
    };
    REQUIRE(tc_shader_set_material_ubo_layout(shader, entries, 3, 48));
    // Rejected descriptors must leave the published layout intact.
    for (const char* type : {"Color", "Unknown"}) {
        auto invalid = entries[0];
        std::strncpy(invalid.property_type, type, TC_MATERIAL_UBO_TYPE_MAX - 1);
        CHECK_FALSE(tc_shader_set_material_ubo_layout(shader, &invalid, 1, 16));
        REQUIRE_EQ(tc_shader_material_ubo_entry_count(shader), 3u);
        CHECK_EQ(tc_shader_material_ubo_block_size(shader), 48u);
        const auto* reflected = tc_shader_material_ubo_entries(shader);
        REQUIRE(reflected != nullptr);
        for (size_t i = 0; i < 3; ++i) {
            CHECK_EQ(std::string(reflected[i].property_type), entries[i].property_type);
            CHECK_EQ(reflected[i].offset, entries[i].offset);
            CHECK_EQ(reflected[i].size, entries[i].size);
        }
    }

    CHECK_EQ(tc_shader_resource_binding_count(shader), 0u);
    CHECK(tc_shader_find_resource_binding(shader, TC_SHADER_RESOURCE_MATERIAL) == nullptr);

    tc_shader_set_material_ubo_layout(shader, nullptr, 0, 0);
    CHECK_EQ(tc_shader_resource_binding_count(shader), 0u);
    CHECK(tc_shader_find_resource_binding(shader, TC_SHADER_RESOURCE_MATERIAL) == nullptr);

    REQUIRE(draft.commit());
}

TEST_CASE("strip_uniform_decls removes only exact uniform names") {
    const auto out = strip_uniform_decls("uniform float strength;\n"
                                         "uniform float strength2;\n"
                                         "uniform sampler2D input_tex;\n"
                                         "uniform vec4 tint;\n"
                                         "void main() {}\n", {"strength", "tint"});
    CHECK(out.find("strength;") == std::string::npos);
    CHECK(out.find("tint") == std::string::npos);
    CHECK(out.find("strength2") != std::string::npos);
    CHECK(out.find("input_tex") != std::string::npos);
    CHECK(out.find("void main()") != std::string::npos);
}

TEST_CASE("skinned shader variants reject parser-owned GLSL skinning injection") {
    std::string vertex = "#version 330 core\n"
                         "layout(location = 0) in vec3 a_position;\n"
                         "layout(location = 1) in vec3 a_normal;\n"
                         "layout(location = 2) in vec2 a_uv;\n"
                         "uniform mat4 u_model;\n"
                         "uniform mat4 u_view;\n"
                         "uniform mat4 u_projection;\n"
                         "out vec3 v_normal;\n"
                         "void main() {\n"
                         "    vec4 world = u_model * vec4(a_position, 1.0);\n"
                         "    v_normal = mat3(transpose(inverse(u_model))) * a_normal;\n"
                         "    gl_Position = u_projection * u_view * world;\n"
                         "}\n";
    std::string fragment = "#version 330 core\n"
                           "out vec4 FragColor;\n"
                           "void main() { FragColor = vec4(1.0); }\n";

    const tc_shader_create_desc original_desc = {
        {vertex.c_str(), fragment.c_str(), nullptr, "CookTorrancePBR/opaque", nullptr, nullptr, nullptr, nullptr},
        "skinning-rewrite-original",
        TC_SHADER_LANGUAGE_GLSL,
        TC_SHADER_ARTIFACT_OPTIONAL};
    const auto original = TcShader::adopt(tc_shader_from_sources_desc(&original_desc));
    REQUIRE(original.is_valid());
    CHECK(!get_skinned_shader(original).is_valid());
}

TEST_CASE("skinned shader variants create shader-contract assembler output") {
    std::string vertex = "struct VIn { float3 position : POSITION; };\n"
                         "struct VOut { float4 position : SV_Position; };\n"
                         "[shader(\"vertex\")]\n"
                         "VOut main(VIn input) {\n"
                         "    VOut output;\n"
                         "    output.position = float4(input.position, 1.0);\n"
                         "    return output;\n"
                         "}\n";
    std::string fragment = "struct FOut { float4 color : SV_Target0; };\n"
                           "[shader(\"fragment\")]\n"
                           "FOut main() {\n"
                           "    FOut output;\n"
                           "    output.color = float4(1.0);\n"
                           "    return output;\n"
                           "}\n";

    const tc_shader_create_desc original_desc = {
        {vertex.c_str(), fragment.c_str(), nullptr, "SlangPBR/opaque", nullptr, nullptr, nullptr, nullptr},
        "skinning-rewrite-slang-original",
        TC_SHADER_LANGUAGE_SLANG,
        TC_SHADER_ARTIFACT_REQUIRED};
    auto original = TcShader::adopt(tc_shader_from_sources_desc(&original_desc));
    REQUIRE(original.is_valid());
    auto draft = original.edit();
    REQUIRE(draft.get() != nullptr);

    tc_shader_resource_binding original_bindings[2]{};
    std::strncpy(original_bindings[0].name, TC_SHADER_RESOURCE_MATERIAL, TC_SHADER_RESOURCE_NAME_MAX - 1);
    original_bindings[0].kind = TC_SHADER_RESOURCE_CONSTANT_BUFFER;
    original_bindings[0].scope = TC_SHADER_RESOURCE_SCOPE_MATERIAL;
    original_bindings[0].set = TC_SHADER_RESOURCE_SET_DEFAULT;
    original_bindings[0].binding = 1u;
    original_bindings[0].stage_mask = TC_SHADER_STAGE_FRAGMENT;
    original_bindings[0].size = 16u;
    std::strncpy(original_bindings[1].name, "lighting", TC_SHADER_RESOURCE_NAME_MAX - 1);
    original_bindings[1].kind = TC_SHADER_RESOURCE_CONSTANT_BUFFER;
    original_bindings[1].scope = TC_SHADER_RESOURCE_SCOPE_PASS;
    original_bindings[1].set = TC_SHADER_RESOURCE_SET_DEFAULT;
    original_bindings[1].binding = 0u;
    original_bindings[1].stage_mask = TC_SHADER_STAGE_FRAGMENT;
    original_bindings[1].size = 64u;
    tc_shader_set_resource_layout(draft.get(), original_bindings, 2u);
    REQUIRE(draft.commit());

    {
        TcShader skinned = get_skinned_shader("opaque", original);
        CHECK(skinned.is_valid());
        CHECK(skinned.language() == TC_SHADER_LANGUAGE_SLANG);
        CHECK(skinned.is_variant());
        CHECK(skinned.variant_op() == TC_SHADER_VARIANT_SKINNING);

        tc_shader_contract_view contract{};
        const auto version = skinned.read();
        REQUIRE(tc_shader_get_contract_view(version.get(), &contract));
        CHECK_EQ(contract.source_kind, TC_SHADER_CONTRACT_SOURCE_ASSEMBLED);

        const tc_shader_resource_requirement* bone = nullptr;
        for (uint32_t i = 0; i < contract.resource_count; ++i) {
            if (std::strcmp(contract.resources[i].name, TC_SHADER_RESOURCE_BONE_BLOCK) == 0) {
                bone = &contract.resources[i];
                break;
            }
        }
        REQUIRE(bone != nullptr);
        CHECK_EQ(bone->scope, static_cast<uint32_t>(TC_SHADER_RESOURCE_SCOPE_DRAW));
        CHECK(!tc_shader_has_resource_layout(version.get()));
        CHECK(tc_shader_find_resource_binding(version.get(), TC_SHADER_RESOURCE_BONE_BLOCK) == nullptr);
    }
}

TEST_CASE("shader DSL requires an explicit Slang language") {
    const auto reject = [](const std::string& language, const char* reason) {
        const std::string source = "@program Legacy\n" + language +
            "@phase opaque\n@stage fragment\nvoid main() {}\n@endstage\n@endphase\n";
        try {
            parse_shader_text(source);
        } catch (const std::runtime_error& error) {
            const std::string message = error.what();
            CHECK(message.find("@language slang") != std::string::npos);
            CHECK(message.find(reason) != std::string::npos);
            return;
        }
        FAIL(std::string("Accepted ") + reason);
    };
    reject("", "implicit GLSL");
    reject("@language glsl\n", "GLSL");
}

TEST_CASE("Slang material buffer and texture declarations precede the stage that uses them") {
    const auto program = parse_shader_text(R"(@program Tint
@language slang
@phase opaque
@property LinearColor tint = LinearColor(1.0, 0.5, 0.25, 1.0)
@property Texture2D albedo = "white" encoding(srgb)
@stage vertex
[shader("vertex")] float4 main(float3 pos : POSITION) : SV_Position { return float4(pos, 1); }
@endstage
@stage fragment
[shader("fragment")] float4 main() : SV_Target0 { return material.tint * albedo.Sample(float2(0)); }
@endstage
@endphase
)");
    REQUIRE_EQ(program.phases.size(), 1u);
    const auto& phase = program.phases.front();
    REQUIRE_EQ(phase.material_ubo_layout.entries.size(), 1u);
    CHECK_EQ(phase.material_ubo_layout.entries.front().name, "tint");
    REQUIRE_EQ(phase.material_texture_resources.size(), 1u);
    CHECK_EQ(phase.material_texture_resources.front(), "albedo");

    const auto& fragment = phase.stages.at("fragment").source;
    const auto entry = fragment.find("[shader(\"fragment\")]");
    REQUIRE(entry != std::string::npos);
    CHECK(fragment.find("float4 tint;") < entry);
    CHECK(fragment.find("ConstantBuffer<MaterialParams> material;") < entry);
    CHECK(fragment.find("Sampler2D albedo;") < entry);
    CHECK(fragment.find("material.tint * albedo.Sample") != std::string::npos);
    CHECK(fragment.find("register(") == std::string::npos);
    CHECK(phase.stages.at("vertex").source.find("struct MaterialParams") == std::string::npos);
}

TEST_CASE("std140: a single scalar takes one block and ignores textures") {
    const auto layout = compute_std140_layout({mk("tex", "Texture"), mk("strength", "Float")});
    REQUIRE_EQ(layout.entries.size(), 1u);
    CHECK_EQ(layout.entries[0].name, "strength");
    CHECK_EQ(layout.entries[0].offset, 0u);
    CHECK_EQ(layout.entries[0].size, 4u);
    REQUIRE_EQ(layout.block_size, 16u);
    std::vector<uint8_t> buf(layout.block_size, 0xCD);
    std140_pack(layout, {mk("tex", "Texture"), mk_float("strength", 0.75)}, buf.data());
    CHECK_EQ(read_float_at(buf, 0), 0.75f);
    CHECK(std::all_of(buf.begin() + 4, buf.end(), [](auto byte) { return byte == 0xCD; }));
}

TEST_CASE("std140: a vec3 must start on a block boundary but can share its last slot with a float") {
    const auto color = mk_vec("color", "Vec3", {0.2, 0.4, 0.6});
    const auto strength = mk_float("strength", 0.9);
    for (const bool color_first : {true, false}) {
        const auto layout = color_first ? compute_std140_layout({color, strength})
                                        : compute_std140_layout({strength, color});
        REQUIRE_EQ(layout.block_size, color_first ? 16u : 32u);
        REQUIRE_EQ(layout.entries.size(), 2u);
        const uint32_t rgb = color_first ? 0u : 16u;
        const uint32_t scalar = color_first ? 12u : 0u;
        CHECK_EQ(layout.entries[0].offset, 0u);
        CHECK_EQ(layout.entries[1].offset, color_first ? scalar : rgb);
        std::vector<uint8_t> buf(layout.block_size, 0xCD);
        std140_pack(layout, {color, strength}, buf.data());
        CHECK_EQ(read_float_at(buf, rgb), 0.2f);
        CHECK_EQ(read_float_at(buf, rgb + 4), 0.4f);
        CHECK_EQ(read_float_at(buf, rgb + 8), 0.6f);
        CHECK_EQ(read_float_at(buf, scalar), 0.9f);
        if (!color_first) {
            for (size_t i = 4; i < 16; ++i)
                CHECK_EQ(buf[i], 0xCD);
            for (size_t i = 28; i < 32; ++i)
                CHECK_EQ(buf[i], 0xCD);
        }
    }
}

TEST_CASE("std140: PBR fields keep their offsets and only sRGB channels are decoded") {
    const std::vector<MaterialProperty> values = {
        mk_vec("albedo", "SrgbColor", {0.1, 0.2, 0.3, 0.6}),
        mk_float("metallic", 0.5),
        mk_float("roughness", 0.25),
        mk_float("ao", 1.0),
        mk_vec("emissive", "Vec3", {10, 20, 30}),
        mk_float("opacity", 0.8),
        mk_vec("radiance", "LinearColor", {4, 0.5, -2, 0.5}),
        mk_vec("numeric", "Vec4", {0.1, 0.2, 0.3, 0.6}),
    };
    const auto layout = compute_std140_layout(values);
    REQUIRE_EQ(layout.block_size, 80u);
    std::vector<uint8_t> buf(layout.block_size, 0);
    std140_pack(layout, values, buf.data());

    const auto albedo = termin::srgb_to_linear({0.1f, 0.2f, 0.3f, 0.6f});
    const float expected[] = {
        albedo.r, albedo.g, albedo.b, 0.6f,
        0.5f, 0.25f, 1.0f, 0.0f, // padding before emissive
        10, 20, 30, 0.8f,
        4, 0.5f, -2, 0.5f,
        0.1f, 0.2f, 0.3f, 0.6f,
    };
    for (size_t i = 0; i < std::size(expected); ++i) {
        if (read_float_at(buf, i * sizeof(float)) != expected[i])
            FAIL("Unexpected PBR value at byte " + std::to_string(i * sizeof(float)));
    }
}

TEST_CASE("std140: integer and boolean values occupy one 32-bit slot each") {
    const auto layout = compute_std140_layout({
        mk("count", "Int"), mk("enabled", "Bool"), mk("zero", "Bool"), mk("nonzero", "Bool")});
    REQUIRE_EQ(layout.block_size, 16u);
    std::vector<uint8_t> buf(layout.block_size, 0xCD);
    std140_pack(layout, {{"count", "Int", 42}, {"enabled", "Bool", true},
                         {"zero", "Int", 0}, {"nonzero", "Int", 7}}, buf.data());
    CHECK_EQ(read_int_at(buf, 0), 42);
    CHECK_EQ(read_int_at(buf, 4), 1);
    CHECK_EQ(read_int_at(buf, 8), 0);
    CHECK_EQ(read_int_at(buf, 12), 1);
}

TEST_CASE("std140: missing and wrongly typed values leave their slots untouched") {
    const auto layout = compute_std140_layout({
        mk("missing", "Float"), mk("wrong", "Float"), mk("valid", "Float"), mk("tint", "SrgbColor")});
    REQUIRE_EQ(layout.block_size, 32u);
    std::vector<uint8_t> buf(layout.block_size, 0xCD);
    std140_pack(layout, {mk_vec("wrong", "Vec3", {1, 2, 3}), mk_float("valid", 7),
                         mk_vec("tint", "Vec4", {1, 1, 1, 1})}, buf.data());
    CHECK_EQ(read_float_at(buf, 8), 7.0f);
    for (size_t i = 0; i < buf.size(); ++i) {
        if (i < 8 || i >= 12)
            CHECK_EQ(buf[i], 0xCD);
    }
}

TEST_CASE("std140: a column-major Mat4 occupies four slots followed immediately by Vec4") {
    const std::vector<double> columns{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    const std::vector<MaterialProperty> values = {
        mk_vec("view", "Mat4", columns), mk_vec("color", "Vec4", {17, 18, 19, 20})};
    const auto layout = compute_std140_layout(values);
    REQUIRE_EQ(layout.entries.size(), 2u);
    CHECK_EQ(layout.entries[0].size, 64u);
    CHECK_EQ(layout.entries[1].offset, 64u);
    REQUIRE_EQ(layout.block_size, 80u);

    std::vector<uint8_t> buf(layout.block_size, 0);
    std140_pack(layout, values, buf.data());
    for (uint32_t i = 0; i < 20; ++i)
        CHECK_EQ(read_float_at(buf, i * 4), static_cast<float>(i + 1));
}
