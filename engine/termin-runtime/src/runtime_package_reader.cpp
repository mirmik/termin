#include <termin/runtime/runtime_package.hpp>

#include "runtime_package_manifest.hpp"

#include <algorithm>
#include <new>
#include <array>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>

#include <tcbase/sha256.hpp>
#include <tcbase/trent/json.h>

namespace termin::runtime {
    namespace {

        constexpr std::array<std::uint8_t, 8> blob_magic{'T', 'R', 'P', 'K', 'G', '0', '1', '\n'};

        std::string validate_path(std::string_view path) {
            if (path.empty()) {
                throw std::runtime_error("runtime package path must not be empty");
            }
            if (path.front() == '/' || path.find('\\') != std::string_view::npos ||
                path.find(':') != std::string_view::npos) {
                throw std::runtime_error("runtime package path must be portable and relative: " + std::string(path));
            }
            std::size_t start = 0;
            while (start <= path.size()) {
                const std::size_t end = path.find('/', start);
                const std::string_view component =
                    path.substr(start, end == std::string_view::npos ? path.size() - start : end - start);
                if (component.empty() || component == "." || component == "..") {
                    throw std::runtime_error("runtime package path must not contain empty or dot segments: " +
                                             std::string(path));
                }
                if (end == std::string_view::npos)
                    break;
                start = end + 1;
            }
            return std::string(path);
        }

        bool contained(const std::filesystem::path& root, const std::filesystem::path& path) {
            auto root_it = root.begin();
            auto path_it = path.begin();
            for (; root_it != root.end(); ++root_it, ++path_it) {
                if (path_it == path.end() || *root_it != *path_it)
                    return false;
            }
            return true;
        }

        std::uint32_t read_u32_le(const std::uint8_t* data) {
            return static_cast<std::uint32_t>(data[0]) | (static_cast<std::uint32_t>(data[1]) << 8) |
                   (static_cast<std::uint32_t>(data[2]) << 16) | (static_cast<std::uint32_t>(data[3]) << 24);
        }

        const nos::trent* field(const nos::trent& object, const char* key) {
            return object.is_dict() ? object._get(key) : nullptr;
        }

        std::string required_string(const nos::trent& object, const char* key) {
            const nos::trent* value = field(object, key);
            if (!value || !value->is_string() || value->as_string().empty()) {
                throw std::runtime_error(std::string("runtime package blob entry requires '") + key + "'");
            }
            return value->as_string();
        }

        std::size_t required_size(const nos::trent& object, const char* key) {
            const nos::trent* value = field(object, key);
            if (!value || !value->is_numer()) {
                throw std::runtime_error(std::string("runtime package blob entry requires numeric '") + key + "'");
            }
            const double number = static_cast<double>(value->as_numer());
            if (number < 0 || number > static_cast<double>(std::numeric_limits<std::size_t>::max()) ||
                number != static_cast<double>(static_cast<std::size_t>(number))) {
                throw std::runtime_error(std::string("invalid runtime package blob '") + key + "'");
            }
            return static_cast<std::size_t>(number);
        }

        class DirectoryReader final : public RuntimePackageReader {
        public:
            explicit DirectoryReader(const std::string& root_path) {
                std::error_code error;
                root_ = std::filesystem::canonical(root_path, error);
                if (error || !std::filesystem::is_directory(root_)) {
                    throw std::runtime_error("runtime package root is not a directory: " + root_path);
                }
            }

            RuntimePackageBytes read(std::string_view path) const override {
                const std::filesystem::path resolved = resolve(path);
                std::ifstream input(resolved, std::ios::binary | std::ios::ate);
                if (!input)
                    throw std::runtime_error("failed to open file: " + resolved.string());
                const std::streampos end = input.tellg();
                if (end < 0)
                    throw std::runtime_error("failed to determine file size: " + resolved.string());
                auto bytes = std::make_shared<std::vector<std::uint8_t>>(static_cast<std::size_t>(end));
                input.seekg(0, std::ios::beg);
                if (!bytes->empty()) {
                    input.read(reinterpret_cast<char*>(bytes->data()), static_cast<std::streamsize>(bytes->size()));
                }
                if (!input)
                    throw std::runtime_error("failed to read file: " + resolved.string());
                return {bytes, bytes->data(), bytes->size()};
            }

            bool contains(std::string_view path) const override {
                try {
                    std::error_code error;
                    return std::filesystem::is_regular_file(resolve(path), error) && !error;
                } catch (...) {
                    return false;
                }
            }

            std::string describe(std::string_view path) const override {
                return resolve(path).string();
            }
            std::string materialized_path(std::string_view path) const override {
                return resolve(path).string();
            }

        private:
            std::filesystem::path resolve(std::string_view path) const {
                const std::string normalized = validate_path(path);
                std::error_code error;
                const std::filesystem::path result = std::filesystem::weakly_canonical(root_ / normalized, error);
                if (error || !contained(root_, result)) {
                    throw std::runtime_error("runtime package path escapes bundle root: " + normalized);
                }
                return result;
            }

            std::filesystem::path root_;
        };

        class BlobReader final : public RuntimePackageReader {
        public:
            BlobReader(std::shared_ptr<const std::vector<std::uint8_t>> blob, std::string label)
                : blob_(std::move(blob)),
                  label_(std::move(label)) {
                if (!blob_ || blob_->size() < blob_magic.size() + 4 ||
                    !std::equal(blob_magic.begin(), blob_magic.end(), blob_->begin())) {
                    throw std::runtime_error("invalid runtime package blob magic: " + label_);
                }
                const std::size_t header_size = read_u32_le(blob_->data() + blob_magic.size());
                const std::size_t header_offset = blob_magic.size() + 4;
                if (header_size == 0 || header_size > blob_->size() - header_offset) {
                    throw std::runtime_error("invalid runtime package blob header size: " + label_);
                }
                payload_offset_ = header_offset + header_size;
                const std::string header(reinterpret_cast<const char*>(blob_->data() + header_offset), header_size);
                const nos::trent index = nos::json::parse(header);
                const nos::trent* version = field(index, "version");
                const nos::trent* entries = field(index, "entries");
                if (!version || !version->is_numer() || version->as_numer() != 1 || !entries || !entries->is_list()) {
                    throw std::runtime_error("runtime package blob requires index version 1 and entries");
                }
                std::size_t expected_offset = 0;
                for (const nos::trent& value : entries->as_list()) {
                    const std::string path = validate_path(required_string(value, "path"));
                    const std::size_t offset = required_size(value, "offset");
                    const std::size_t size = required_size(value, "size");
                    const std::string digest = required_string(value, "sha256");
                    const std::size_t payload_size = blob_->size() - payload_offset_;
                    if (digest.size() != 64 || offset != expected_offset || offset > payload_size ||
                        size > payload_size - offset) {
                        throw std::runtime_error("invalid runtime package blob entry bounds: " + path);
                    }
                    if (!entries_.emplace(path, Entry{offset, size}).second) {
                        throw std::runtime_error("duplicate runtime package blob path: " + path);
                    }
                    const auto bytes = std::span<const std::uint8_t>(blob_->data() + payload_offset_ + offset, size);
                    if (tc::sha256_hex(bytes) != digest) {
                        throw std::runtime_error("runtime package blob hash mismatch: " + path);
                    }
                    expected_offset += size;
                }
                if (payload_offset_ + expected_offset != blob_->size()) {
                    throw std::runtime_error("runtime package blob has unindexed trailing data: " + label_);
                }
            }

            RuntimePackageBytes read(std::string_view path) const override {
                const std::string normalized = validate_path(path);
                const auto found = entries_.find(normalized);
                if (found == entries_.end()) {
                    throw std::runtime_error("runtime package blob entry not found: " + normalized);
                }
                return {blob_, blob_->data() + payload_offset_ + found->second.offset, found->second.size};
            }

            bool contains(std::string_view path) const override {
                try {
                    return entries_.contains(validate_path(path));
                } catch (...) {
                    return false;
                }
            }

            std::string describe(std::string_view path) const override {
                return label_ + "#" + validate_path(path);
            }

            std::string materialized_path(std::string_view) const override {
                return {};
            }

        private:
            struct Entry {
                std::size_t offset;
                std::size_t size;
            };
            std::shared_ptr<const std::vector<std::uint8_t>> blob_;
            std::string label_;
            std::size_t payload_offset_ = 0;
            std::unordered_map<std::string, Entry> entries_;
        };

    } // namespace

    std::vector<std::string> RuntimePackageLoader::compatible_backends(const RuntimePackageReader& reader,
                                                                       std::string_view os,
                                                                       std::string_view arch,
                                                                       std::vector<std::string> candidates) {
        if (candidates.empty())
            throw std::invalid_argument("runtime package preflight requires at least one host backend");
        const auto bytes = reader.read("manifest.json");
        const auto manifest = nos::json::parse(std::string(reinterpret_cast<const char*>(bytes.data), bytes.size));
        if (!manifest.is_dict())
            throw std::runtime_error("runtime package manifest must be an object");
        const auto* requirements = field(manifest, "target_requirements");
        if (!requirements)
            return candidates;
        if (!requirements->is_dict())
            throw std::runtime_error("manifest target_requirements must be an object");
        if (const auto* platform = field(*requirements, "platform")) {
            const auto* target_os = field(*platform, "os");
            const auto* target_arch = field(*platform, "arch");
            if (!target_os || !target_os->is_string() || target_os->as_string().empty() ||
                !target_arch || !target_arch->is_string() || target_arch->as_string().empty()) {
                throw std::runtime_error("manifest target_requirements.platform requires non-empty os and arch");
            }
            if (target_os->as_string() != os || target_arch->as_string() != arch) {
                throw std::runtime_error("incompatible target_requirements.platform: package " +
                                         target_os->as_string() + "/" + target_arch->as_string() +
                                         ", host " + std::string(os) + "/" + std::string(arch));
            }
        }
        const auto* backends = field(*requirements, "backends");
        if (!backends || !backends->is_list() || backends->as_list().empty())
            throw std::runtime_error("manifest target_requirements.backends must be a non-empty list");
        std::unordered_set<std::string> supported;
        std::string names;
        for (const auto& backend : backends->as_list()) {
            if (!backend.is_string() || backend.as_string().empty() || !supported.insert(backend.as_string()).second)
                throw std::runtime_error("manifest target_requirements.backends requires distinct non-empty strings");
            if (!names.empty())
                names += ", ";
            names += backend.as_string();
        }
        std::erase_if(candidates, [&](const auto& name) { return !supported.contains(name); });
        if (candidates.empty()) {
            throw std::runtime_error("incompatible target_requirements.backends: package [" + names +
                                     "], no matching backend for " + std::string(os) + "/" + std::string(arch));
        }
        return candidates;
    }

    namespace {
        using SceneReader = std::shared_ptr<RuntimePackageReader>;
        constexpr auto reader_slot = TC_SCENE_EXT_TYPE_RUNTIME_PACKAGE;
    }

    void detail::attach_package_reader(tc_scene_handle scene, const SceneReader& reader) {
        if (!tc_scene_ext_is_registered(reader_slot)) {
            tc_scene_ext_vtable table{};
            table.create = [](tc_scene_handle, void*) -> void* { return new (std::nothrow) SceneReader; };
            table.destroy = [](void* instance, void*) { delete static_cast<SceneReader*>(instance); };
            if (!tc_scene_ext_register(reader_slot, "runtime_package", "", &table, nullptr))
                throw std::runtime_error("failed to register runtime package scene extension");
        }
        if (!tc_scene_ext_attach(scene, reader_slot))
            throw std::runtime_error("failed to attach runtime package reader");
        *static_cast<SceneReader*>(tc_scene_ext_get(scene, reader_slot)) = reader;
    }

    std::shared_ptr<RuntimePackageReader> scene_package_reader(tc_scene_handle scene) {
        const auto* reader = static_cast<const SceneReader*>(tc_scene_ext_get(scene, reader_slot));
        return reader ? *reader : nullptr;
    }

    std::shared_ptr<RuntimePackageReader> open_runtime_package_directory(const std::string& root_path) {
        return std::make_shared<DirectoryReader>(root_path);
    }

    std::shared_ptr<RuntimePackageReader>
    open_runtime_package_blob(std::shared_ptr<const std::vector<std::uint8_t>> blob, std::string label) {
        return std::make_shared<BlobReader>(std::move(blob), std::move(label));
    }

} // namespace termin::runtime
