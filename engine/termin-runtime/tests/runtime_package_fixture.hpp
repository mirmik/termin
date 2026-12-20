#pragma once

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include <termin/runtime/runtime_package.hpp>
#include <tgfx/resources/tc_material.h>

namespace runtime_package_fixture {

    inline constexpr const char* kProgramUuid = "runtime-loader-test-program";
    inline constexpr const char* kShaderUuid = "shader-phase-12beb2a809af29f7";
    inline constexpr const char* kMaterialUuid = "runtime-loader-test-material";
    inline constexpr const char* kMeshUuid = "runtime-loader-test-mesh";
    inline constexpr const char* kMeshName = "RuntimeLoaderTestMesh";
    inline constexpr const char* kTextureUuid = "runtime-loader-test-texture";
    inline constexpr const char* kTextureName = "RuntimeLoaderTestTexture";

    std::filesystem::path make_package_root();
    void write_binary(const std::filesystem::path& path, const std::vector<std::uint8_t>& bytes);
    void write_text(const std::filesystem::path& path, const std::string& text);
    std::string replace_once(std::string text, const std::string& needle, const std::string& replacement);

    std::string shader_spec();
    std::string shader_program_spec();
    std::string material_spec();
    std::string texture_spec(const std::string& source_path = "textures/albedo.png");
    std::string with_entity_classification(std::string manifest_text);
    std::string manifest();
    std::string manifest_with_packaged_texture();
    void write_test_package(const std::filesystem::path& root);
    void write_test_package_with_texture(const std::filesystem::path& root);

    class CountingReader final : public termin::runtime::RuntimePackageReader {
        std::shared_ptr<RuntimePackageReader> directory_;
        mutable std::mutex mutex_;
        mutable std::vector<std::string> reads_;

    public:
        explicit CountingReader(const std::filesystem::path& root)
            : directory_(termin::runtime::open_runtime_package_directory(root.string())) {}

        termin::runtime::RuntimePackageBytes read(std::string_view path) const override {
            {
                std::lock_guard lock(mutex_);
                reads_.emplace_back(path);
            }
            return directory_->read(path);
        }
        bool contains(std::string_view path) const override {
            return directory_->contains(path);
        }
        std::string describe(std::string_view path) const override {
            return directory_->describe(path);
        }
        std::string materialized_path(std::string_view path) const override {
            return directory_->materialized_path(path);
        }
        size_t count(std::string_view path) const {
            std::lock_guard lock(mutex_);
            return std::count(reads_.begin(), reads_.end(), path);
        }
    };

    termin::runtime::RuntimePackageLoadResult open_on_demand(const std::shared_ptr<CountingReader>& reader);
    const tc_material_texture* require_texture(const tc_material_phase* phase, const char* name);

} // namespace runtime_package_fixture
