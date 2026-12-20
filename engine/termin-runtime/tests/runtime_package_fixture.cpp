#include "runtime_package_fixture.hpp"

#include "guard_main.h"

#include <fstream>
#include <sstream>

#include <termin/image/image_decode.hpp>
#include <tgfx/resources/tc_texture_registry.h>

namespace runtime_package_fixture {

    std::filesystem::path make_package_root() {
        std::filesystem::path root = std::filesystem::temp_directory_path() / "termin-runtime-package-loader-test";
        std::filesystem::remove_all(root);
        std::filesystem::create_directories(root / "shaders");
        std::filesystem::create_directories(root / "materials");
        std::filesystem::create_directories(root / "meshes");
        std::filesystem::create_directories(root / "textures");
        std::filesystem::create_directories(root / "pipelines");
        return root;
    }

    void write_binary(const std::filesystem::path& path, const std::vector<std::uint8_t>& bytes) {
        std::ofstream out(path, std::ios::binary);
        REQUIRE(static_cast<bool>(out));
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        REQUIRE(static_cast<bool>(out));
    }

    void write_text(const std::filesystem::path& path, const std::string& text) {
        std::ofstream out(path, std::ios::binary);
        REQUIRE(static_cast<bool>(out));
        out << text;
        REQUIRE(static_cast<bool>(out));
    }

    static std::string shader_fragment_source() {
        return R"(
#version 330 core
uniform sampler2D u_albedo_texture;
uniform sampler2D u_normal_texture;
layout(std140) uniform MaterialParams {
    vec4 u_vec4;
    vec4 u_srgb_color;
    vec4 u_linear_color;
    float u_roughness;
    vec3 u_emissive;
    int u_enabled;
};
out vec4 FragColor;
void main() {
    FragColor = u_vec4 + u_srgb_color + u_linear_color;
}
)";
    }

    static std::string json_string(const std::string& value) {
        std::string result = "\"";
        for (const char character : value) {
            switch (character) {
            case '\\':
                result += "\\\\";
                break;
            case '"':
                result += "\\\"";
                break;
            case '\n':
                result += "\\n";
                break;
            case '\r':
                result += "\\r";
                break;
            case '\t':
                result += "\\t";
                break;
            default:
                result += character;
                break;
            }
        }
        result += '"';
        return result;
    }

    std::string shader_spec() {
        std::ostringstream out;
        out << "{\n"
            << "  \"uuid\": \"" << kShaderUuid << "\",\n"
            << "  \"name\": \"RuntimeLoaderTestShader\",\n"
            << "  \"language\": \"glsl\",\n"
            << "  \"fragment_source_path\": \"shaders/test.frag\",\n"
            << "  \"features\": 1,\n"
            << "  \"shader_contract\": {\"schema_version\": 1, "
               "\"debug_name\": \"RuntimeLoaderTestShader\", \"vertex_inputs\": ["
               "{\"semantic\": \"position\", \"type\": 3, \"required\": true}, "
               "{\"semantic\": \"color\", \"type\": 3, \"required\": true}]},\n"
            << "  \"surface_producer\": {\n"
            << "    \"schema_version\": 1,\n"
            << "    \"contract_id\": \"termin.surface.standard-pbr\",\n"
            << "    \"contract_version\": 1,\n"
            << "    \"surface_type_name\": \"TerminStandardSurfaceV1\",\n"
            << "    \"evaluator_entry\": \"main\",\n"
            << "    \"evaluator_source\": " << json_string(shader_fragment_source()) << ",\n"
            << "    \"source_identity\": \"runtime-loader-test-surface\",\n"
            << "    \"fragment_inputs\": [{\"semantic\": \"world_pos\", \"type\": 3}],\n"
            << "    \"resources\": [{\"name\": \"material\", \"kind\": 1, "
               "\"scope\": 3, \"stage_mask\": 2, \"size\": 16, "
               "\"element_stride\": 0, \"fields\": [{\"name\": \"u_srgb_color\", "
               "\"type\": \"SrgbColor\", \"offset\": 0, \"size\": 16}]}]\n"
            << "  }\n"
            << "}\n";
        return out.str();
    }

    std::string shader_program_spec() {
        std::ostringstream out;
        out << "{\n"
            << "  \"schema_version\": 1,\n"
            << "  \"uuid\": \"" << kProgramUuid << "\",\n"
            << "  \"name\": \"RuntimeLoaderTestProgram\",\n"
            << "  \"source_path\": \"packaged-test\",\n"
            << "  \"language\": \"glsl\",\n"
            << "  \"features\": 1,\n"
            << "  \"properties\": [\n"
            << "    {\"name\": \"u_vec4\", \"property_type\": \"Vec4\", "
               "\"default\": [0.1, 0.2, 0.3, 0.4]},\n"
            << "    {\"name\": \"u_srgb_color\", \"property_type\": \"SrgbColor\", "
               "\"default\": [1.0, 0.5, 0.25, 1.0]},\n"
            << "    {\"name\": \"u_linear_color\", \"property_type\": \"LinearColor\", "
               "\"default\": [2.0, 1.5, 0.5, 0.75]},\n"
            << "    {\"name\": \"u_albedo_texture\", \"property_type\": \"Texture\", "
               "\"expected_encoding\": \"srgb\", \"default\": \"white\"},\n"
            << "    {\"name\": \"u_normal_texture\", \"property_type\": \"Texture\", "
               "\"expected_encoding\": \"linear\", \"default\": \"normal\"}\n"
            << "  ],\n"
            << "  \"phases\": [\n"
            << "    {\"phase_mark\": \"opaque\", \"priority\": 0, \"shader\": \"" << kShaderUuid
            << "\", \"state\": {\"polygon_mode\": 0, \"cull\": true, "
               "\"depth_test\": true, \"depth_write\": true, \"blend\": false, "
               "\"blend_src\": 1, \"blend_dst\": 0, \"depth_func\": 0}, "
               "\"alternatives\": [{\"phase_mark\": \"transparent\", \"priority\": 47, "
               "\"state\": {\"polygon_mode\": 0, \"cull\": true, "
               "\"depth_test\": true, \"depth_write\": false, \"blend\": true, "
               "\"blend_src\": 2, \"blend_dst\": 3, \"depth_func\": 0}}]}\n"
            << "  ]\n"
            << "}\n";
        return out.str();
    }

    static std::string mesh_spec() {
        return R"({
  "uuid": "runtime-loader-test-mesh",
  "name": "RuntimeLoaderTestMesh",
  "draw_mode": "triangles",
  "layout": [
    {"name": "position", "type": "float32", "components": 3, "location": 0}
  ],
  "vertices": [
    0.0, 0.0, 0.0,
    1.0, 0.0, 0.0,
    0.0, 1.0, 0.0
  ],
  "indices": [0, 1, 2]
}
)";
    }

    std::string material_spec() {
        std::ostringstream out;
        out << "{\n"
            << "  \"uuid\": \"" << kMaterialUuid << "\",\n"
            << "  \"name\": \"RuntimeLoaderTestMaterial\",\n"
            << "  \"shader_program\": \"" << kProgramUuid << "\",\n"
            << "  \"phases\": [\n"
            << "    {\"shader\": \"" << kShaderUuid << "\", \"mark\": \"transparent\"}\n"
            << "  ],\n"
            << "  \"uniforms\": {\n"
            << "    \"u_vec4\": [0.1, 0.2, 0.3, 0.4],\n"
            << "    \"u_srgb_color\": [0.25, 0.5, 0.75, 1.0],\n"
            << "    \"u_linear_color\": [2.0, 1.5, 0.5, 0.75],\n"
            << "    \"u_roughness\": 0.42,\n"
            << "    \"u_emissive\": [0.1, 0.2, 0.3],\n"
            << "    \"u_enabled\": true\n"
            << "  },\n"
            << "  \"textures\": {\n"
            << "    \"u_albedo_texture\": {\"kind\": \"builtin\", \"name\": \"white\"},\n"
            << "    \"u_normal_texture\": {\"kind\": \"builtin\", \"name\": \"normal\"}\n"
            << "  }\n"
            << "}\n";
        return out.str();
    }

    std::string with_entity_classification(std::string manifest_text) {
        std::ostringstream classification;
        classification << "  \"entity_classification\": {\n";
        for (const char* field : {"layer_names", "flag_names"}) {
            classification << "    \"" << field << "\": [";
            for (std::size_t index = 0; index < 64; ++index) {
                if (index != 0) classification << ", ";
                classification << "\"\"";
            }
            classification << "]" << (std::string(field) == "layer_names" ? "," : "") << "\n";
        }
        classification << "  },\n";
        const std::string marker = "  \"world_controller\": null,\n";
        const std::size_t offset = manifest_text.find(marker);
        REQUIRE(offset != std::string::npos);
        manifest_text.insert(offset + marker.size(), classification.str());
        return manifest_text;
    }

    std::string manifest() {
        return with_entity_classification(R"({
  "version": 4,
  "world_controller": null,
  "entry_scene": "Scenes/Main.scene",
  "scenes": [
    {"identity": "Scenes/Main.scene", "path": "scene.json"}
  ],
  "resources": [
    {"type": "shader", "uuid": "shader-phase-12beb2a809af29f7", "path": "shaders/test.shader.json"},
    {"type": "shader_program", "uuid": "runtime-loader-test-program", "path": "shaders/test.shader-program.json"},
    {"type": "material", "uuid": "runtime-loader-test-material", "path": "materials/test.tmat.json"},
    {"type": "mesh", "uuid": "runtime-loader-test-mesh", "path": "meshes/test.tmesh.json"}
  ]
}
)");
    }

    std::string replace_once(std::string text, const std::string& needle, const std::string& replacement) {
        const size_t offset = text.find(needle);
        REQUIRE(offset != std::string::npos);
        text.replace(offset, needle.size(), replacement);
        return text;
    }

    std::string texture_spec(const std::string& source_path) {
        std::ostringstream out;
        out << "{\n"
            << "  \"uuid\": \"" << kTextureUuid << "\",\n"
            << "  \"name\": \"" << kTextureName << "\",\n"
            << "  \"source_path\": \"" << source_path << "\",\n"
            << "  \"import_settings\": {\"flip_x\": true, \"flip_y\": false, "
               "\"transpose\": true, \"encoding\": \"srgb\"}\n"
            << "}\n";
        return out.str();
    }

    static std::string material_spec_with_asset_texture() {
        return replace_once(material_spec(),
                            "{\"kind\": \"builtin\", \"name\": \"white\"}",
                            std::string("{\"kind\": \"asset\", \"uuid\": \"") + kTextureUuid + "\"}");
    }

    std::string manifest_with_packaged_texture() {
        return with_entity_classification(R"({
  "version": 4,
  "world_controller": null,
  "entry_scene": "Scenes/Main.scene",
  "scenes": [
    {"identity": "Scenes/Main.scene", "path": "scene.json"}
  ],
  "resources": [
    {"type": "material", "uuid": "runtime-loader-test-material", "path": "materials/test.tmat.json"},
    {"type": "texture", "uuid": "runtime-loader-test-texture", "name": "RuntimeLoaderTestTexture", "path": "textures/test.texture.json"},
    {"type": "mesh", "uuid": "runtime-loader-test-mesh", "name": "RuntimeLoaderTestMesh", "path": "meshes/test.tmesh.json"},
    {"type": "shader", "uuid": "shader-phase-12beb2a809af29f7", "program_uuid": "runtime-loader-test-program", "path": "shaders/test.shader.json"},
    {"type": "shader_program", "uuid": "runtime-loader-test-program", "path": "shaders/test.shader-program.json"}
  ]
}
)");
    }

    static std::string scene_json() {
        return R"({
  "uuid": "runtime-loader-test-scene",
  "entities": [
    {
      "uuid": "runtime-loader-test-entity",
      "name": "RuntimeLoaderTestEntity",
      "visible": true,
      "enabled": true,
      "pose": {
        "position": [0.0, 0.0, 0.0],
        "rotation": [0.0, 0.0, 0.0, 1.0]
      },
      "scale": [1.0, 1.0, 1.0],
      "components": [
        {
          "type": "MeshComponent",
          "data": {
            "enabled": true,
            "mesh": {
              "uuid": "runtime-loader-test-mesh",
              "name": "RuntimeLoaderTestMesh",
              "type": "uuid"
            },
            "mesh_offset_enabled": false,
            "mesh_offset_position": [0.0, 0.0, 0.0],
            "mesh_offset_euler": [0.0, 0.0, 0.0],
            "mesh_offset_scale": [1.0, 1.0, 1.0]
          }
        },
        {
          "type": "MeshRenderer",
          "data": {
            "enabled": true,
            "material": {
              "uuid": "runtime-loader-test-material",
              "name": "RuntimeLoaderTestMaterial",
              "type": "uuid"
            },
            "cast_shadow": true,
            "mesh_offset_enabled": false,
            "mesh_offset_position": [0.0, 0.0, 0.0],
            "mesh_offset_euler": [0.0, 0.0, 0.0],
            "mesh_offset_scale": [1.0, 1.0, 1.0],
            "_override_material": false
          }
        }
      ]
    },
    {
      "uuid": "runtime-loader-test-light",
      "name": "RuntimeLoaderTestLight",
      "visible": true,
      "enabled": true,
      "pose": {
        "position": [0.0, 2.0, 3.0],
        "rotation": [0.0, 0.0, 0.0, 1.0]
      },
      "scale": [1.0, 1.0, 1.0],
      "components": [
        {
          "type": "LightComponent",
          "data": {
            "light_type": "directional",
            "color": [0.8, 0.9, 1.0],
            "intensity": 3.5,
            "shadows_enabled": true,
            "shadows_bias": 0.002,
            "shadows_normal_bias": 0.1,
            "shadows_map_resolution": 1024,
            "cascade_count": 2,
            "max_distance": 50.0,
            "split_lambda": 0.4,
            "cascade_blend": true
          }
        }
      ]
    }
  ],
  "extensions": {
    "render_state": {
      "background_color": [0.05, 0.06, 0.07, 1.0],
      "lighting": {
        "ambient_color": [0.7, 0.8, 0.9],
        "ambient_intensity": 0.33,
        "shadow_settings": {
          "method": 1,
          "softness": 0.75,
          "bias": 0.003
        }
      }
    }
  }
}
)";
    }

    void write_test_package(const std::filesystem::path& root) {
        write_text(root / "manifest.json", manifest());
        write_text(root / "scene.json", scene_json());
        write_text(root / "shaders" / "test.shader.json", shader_spec());
        write_text(root / "shaders" / "test.shader-program.json", shader_program_spec());
        write_text(root / "shaders" / "test.frag", shader_fragment_source());
        write_text(root / "materials" / "test.tmat.json", material_spec());
        write_text(root / "meshes" / "test.tmesh.json", mesh_spec());
    }

    void write_test_package_with_texture(const std::filesystem::path& root) {
        write_test_package(root);
        write_text(root / "manifest.json", manifest_with_packaged_texture());
        write_text(root / "materials" / "test.tmat.json", material_spec_with_asset_texture());
        write_text(root / "textures" / "test.texture.json", texture_spec());
        const std::vector<std::uint8_t> rgba = {
            0x10,
            0x20,
            0x30,
            0x40,
            0x50,
            0x60,
            0x70,
            0x80,
        };
        write_binary(root / "textures" / "albedo.png", termin::image::encode_png_rgba8(rgba, 2, 1));
    }

    termin::runtime::RuntimePackageLoadResult open_on_demand(const std::shared_ptr<CountingReader>& reader) {
        termin::runtime::RuntimePackageLoadOptions options;
        options.on_demand = true;
        return termin::runtime::RuntimePackageLoader{}.load(reader, options);
    }

    const tc_material_texture* require_texture(const tc_material_phase* phase, const char* name) {
        REQUIRE(phase != nullptr);
        const tc_material_texture* texture = tc_material_phase_find_texture(phase, name);
        REQUIRE(texture != nullptr);
        CHECK(tc_texture_is_valid(texture->texture));
        return texture;
    }

} // namespace runtime_package_fixture
