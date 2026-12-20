#include "tc_baked_lighting_file.h"

#include <tcbase/sha256.hpp>
#include <tcbase/tc_log.h>
#include <tcbase/trent/json.h>
#include <termin/render/lighting_pixels.hpp>
#include <tgfx2/float16.hpp>
#include <zlib.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <new>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {
    using Json = nos::trent;
    constexpr size_t header_limit = 16 * 1024 * 1024;
    constexpr uint32_t atlas_limit = 4096;
    constexpr uint32_t triangle_limit = 4194304;
    constexpr uint32_t bsp_leaves = 256;
    constexpr uint32_t bsp_node_limit = 4194304 - bsp_leaves;
    static_assert(sizeof(float) == 4 && sizeof(tc_probe_bsp_node) == 24);

    void require(bool valid, const char* message) {
        if (!valid)
            throw std::runtime_error(message);
    }

    template <class T> T* allocate(size_t count) {
        if (count > SIZE_MAX / sizeof(T))
            throw std::bad_alloc();
        auto* data = static_cast<T*>(std::malloc(count * sizeof(T)));
        if (!data)
            throw std::bad_alloc();
        return data;
    }

    const Json& member(const Json& object, const char* name) {
        const auto* value = object.is_dict() ? object._get(name) : nullptr;
        if (!value)
            throw std::runtime_error(std::string("missing lighting header field '") + name + "'");
        return *value;
    }

    const Json::list_type& array(const Json& value, size_t count) {
        require(value.is_list() && value.as_list().size() == count, "invalid header array length");
        return value.as_list();
    }

    uint32_t integer(const Json& value, uint32_t min_value, uint32_t max_value) {
        require(value.is_integer() && value.as_integer() >= min_value && value.as_integer() <= max_value,
                "invalid lighting count or index");
        return static_cast<uint32_t>(value.as_integer());
    }

    float number(const Json& value) {
        require(value.is_numer() && std::abs(value.as_numer()) <= std::numeric_limits<float>::max(),
                "invalid floating point metadata");
        return static_cast<float>(value.as_numer());
    }

    // The general trent reader accepts comments and recursive documents.
    // Sidecars contain one bounded, shallow JSON object per header line.
    Json parse_header(const std::string& line) {
        int depth = 0;
        bool quoted = false, escaped = false, complete = false;
        for (char c : line) {
            if (quoted) {
                if (escaped)
                    escaped = false;
                else if (c == '\\')
                    escaped = true;
                else if (c == '"')
                    quoted = false;
                continue;
            }
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
                continue;
            require(!complete && c != '/' && c != '\'' && c != '\0', "invalid JSON header");
            if (c == '"')
                quoted = true;
            if (c == '[' || c == '{')
                require(++depth <= 32, "lighting header is nested too deeply");
            if (c == ']' || c == '}')
                complete = --depth == 0;
        }
        require(complete && !quoted && depth == 0, "incomplete JSON header");
        return nos::json::parse(line);
    }

    // Hash uncompressed bytes as they are consumed. Even a maximum-sized atlas
    // needs only a small input window in addition to its final float arrays.
    class Payload {
        std::ifstream& input_;
        tc::Sha256 hash_, disk_;
        z_stream stream_{};
        std::array<uint8_t, 32768> buffer_;
        size_t remaining_;
        bool compressed_;
        bool ended_ = false;

        size_t decompress(uint8_t* output, size_t size) {
            stream_.avail_out = static_cast<uInt>(size);
            while (stream_.avail_out && !ended_) {
                if (!stream_.avail_in) {
                    const auto n = std::min(buffer_.size(), remaining_);
                    read_disk(buffer_.data(), n);
                    stream_.next_in = buffer_.data();
                    stream_.avail_in = static_cast<uInt>(n);
                }
                // Borrow the caller's buffer only during inflate. In particular,
                // finish() checks the end marker with a one-byte stack buffer.
                stream_.next_out = output + (size - stream_.avail_out);
                const int code = inflate(&stream_, Z_NO_FLUSH);
                stream_.next_out = nullptr;
                require(code == Z_OK || code == Z_STREAM_END, "invalid compressed lighting");
                ended_ = code == Z_STREAM_END;
            }
            return size - stream_.avail_out;
        }

        void read_disk(uint8_t* output, size_t count) {
            require(count && count <= remaining_, "truncated lighting payload");
            input_.read(reinterpret_cast<char*>(output), static_cast<std::streamsize>(count));
            require(bool(input_), "cannot read lighting payload");
            remaining_ -= count;
            disk_.update({output, count});
        }

    public:
        Payload(std::ifstream& input,
                std::span<const uint8_t> prefix,
                const std::string& header,
                size_t remaining,
                bool compressed)
            : input_(input),
              remaining_(remaining),
              compressed_(compressed) {
            const std::span<const uint8_t> line{reinterpret_cast<const uint8_t*>(header.data()), header.size()};
            disk_.update(prefix);
            disk_.update(line);
            hash_.update(line);
            if (compressed_)
                require(inflateInit(&stream_) == Z_OK, "cannot initialize lighting decompressor");
        }
        Payload(const Payload&) = delete;
        Payload& operator=(const Payload&) = delete;
        ~Payload() {
            if (compressed_)
                inflateEnd(&stream_);
        }

        void read(void* output, size_t bytes) {
            auto* data = static_cast<uint8_t*>(output);
            if (compressed_) {
                require(decompress(data, bytes) == bytes, "truncated lighting payload");
            } else {
                read_disk(data, bytes);
            }
            hash_.update({data, bytes});
        }

        // All words in UVs and BSP records are little-endian uint32 or float32.
        void read_words(void* output, size_t bytes) {
            read(output, bytes);
            if constexpr (std::endian::native == std::endian::big) {
                auto* data = static_cast<uint8_t*>(output);
                for (size_t i = 0; i < bytes; i += 4)
                    std::reverse(data + i, data + i + 4);
            }
        }

        void finish(const uint8_t* expected, unsigned char* digest) {
            if (compressed_) {
                uint8_t extra;
                require(decompress(&extra, 1) == 0 && ended_ && !stream_.avail_in,
                        "unexpected data after compressed lighting");
            }
            require(!remaining_ && input_.peek() == std::char_traits<char>::eof() && !input_.bad(),
                    "trailing lighting data");
            const auto actual = hash_.digest();
            require(std::equal(actual.begin(), actual.end(), expected), "lighting checksum mismatch");
            const auto bytes = disk_.digest();
            std::copy(bytes.begin(), bytes.end(), digest);
        }
    };

    size_t read_grid(const Json& root, tc_sky_visibility& field, bool directional) {
        const auto& grid = member(root, "grid");
        const auto& size = array(member(grid, "size"), 3);
        field.size_x = integer(size[0], 1, atlas_limit);
        field.size_y = integer(size[1], 1, atlas_limit);
        // XY slices are packed into a 4096² texture, with four layers per SH probe.
        const auto layers = (atlas_limit / field.size_x) * (atlas_limit / field.size_y);
        field.size_z = integer(size[2], 1, layers / (directional ? 4 : 1));
        const size_t count = size_t(field.size_x) * field.size_y * field.size_z;
        require(integer(member(grid, "probes"), 1, atlas_limit * atlas_limit) == count,
                "inconsistent lighting grid size");
        const auto& origin = array(member(grid, "origin"), 3);
        for (size_t i = 0; i < 3; ++i)
            field.origin[i] = number(origin[i]);
        field.spacing = number(member(grid, "spacing"));
        require(field.spacing >= std::numeric_limits<float>::min(), "invalid grid spacing");
        return count;
    }

    enum class Channels {
        rgb,
        directional,
        atlas
    };

    void read_half(Payload& payload, const Json& header, Channels channels, float* output, size_t count) {
        const size_t stride = channels == Channels::atlas ? 4 : 3;
        float scale[] = {1, 1, 1, 1};
        if (channels != Channels::rgb) {
            const auto& values = array(member(header, "scale"), stride);
            for (size_t i = 0; i < stride; ++i) {
                scale[i] = number(values[i]);
                require(scale[i] >= 1, "invalid lighting scale");
            }
            if (channels == Channels::atlas)
                require(scale[0] == 1, "lightmap visibility must have unit scale");
        }
        // The visibility grid can have an odd byte count. Decode explicitly
        // from little-endian bytes without aligned half-float loads.
        std::array<uint8_t, 24576> bytes;
        for (size_t offset = 0; offset < count;) {
            const size_t n = std::min(count - offset, bytes.size() / 2);
            payload.read(bytes.data(), n * 2);
            for (size_t i = 0; i < n; ++i) {
                const uint16_t bits = bytes[2 * i] | (uint16_t(bytes[2 * i + 1]) << 8);
                const size_t index = offset + i;
                const float value = tgfx::half_to_float(bits) * scale[index % stride];
                const bool signed_coefficient = channels == Channels::directional && index % 12 >= 3;
                require(std::isfinite(value) && (signed_coefficient || value >= 0), "invalid baked lighting sample");
                if (channels == Channels::atlas && index % 4 == 0)
                    require(value <= 1, "lightmap visibility outside [0,1]");
                output[index] = value;
            }
            offset += n;
        }
    }

    void read_bsp(Payload& payload, const Json& root, tc_sky_visibility& field, size_t count) {
        field.bsp_node_count = integer(member(root, "bsp_nodes"), 0, bsp_node_limit);
        auto* roots = allocate<uint32_t>(count);
        field.bsp_roots = roots;
        payload.read_words(roots, count * sizeof(*roots));
        if (field.bsp_node_count) {
            auto* nodes = allocate<tc_probe_bsp_node>(field.bsp_node_count);
            field.bsp_nodes = nodes;
            payload.read_words(nodes, field.bsp_node_count * sizeof(*nodes));
        }
        require(tc_baked_lighting_valid_bsp(&field), "invalid probe BSP");
    }

    void read_samples(Payload& payload, const Json& header, tc_sky_visibility& field,
                      bool directional, bool rgb, bool bsp) {
        const size_t count = size_t(field.size_x) * field.size_y * field.size_z;
        auto* values = allocate<uint8_t>(count);
        field.values = values;
        payload.read(values, count);
        if (directional || rgb) {
            const size_t components = count * (directional ? 12 : 3);
            auto* light = allocate<float>(components);
            (directional ? field.sh : field.indirect) = light;
            read_half(payload, header, directional ? Channels::directional : Channels::rgb, light, components);
        }
        if (bsp)
            read_bsp(payload, header, field, count);
    }

    // Validate the aggregate budget from the small header before allocating
    // any local probe arrays. Each independent grid can fit while their sum cannot.
    void read_volumes(Payload& payload, const Json& entries, tc_sky_visibility& field) {
        require(entries.is_list() && !entries.as_list().empty() &&
                    entries.as_list().size() <= TC_MAX_LIGHT_PROBE_VOLUMES,
                "invalid number of local probe volumes");
        const auto count = static_cast<uint32_t>(entries.as_list().size());
        auto* volumes = allocate<tc_probe_volume>(count);
        std::fill_n(volumes, count, tc_probe_volume{});
        field.volumes = volumes;
        field.volume_count = count;
        termin::ProbeAtlasGrid grids[TC_MAX_LIGHT_PROBE_VOLUMES + 1]{};
        grids[0] = {field.size_x, field.size_y, field.size_z * 4, field.bsp_node_count};
        for (uint32_t i = 0; i < count; ++i) {
            auto& volume = volumes[i];
            const auto& entry = entries.as_list()[i];
            auto& g = volume.grid;
            read_grid(entry, g, true);
            const auto& bounds = member(entry, "bounds");
            const auto& lower = array(member(bounds, "min"), 3);
            const auto& upper = array(member(bounds, "max"), 3);
            for (size_t j = 0; j < 3; ++j) {
                volume.lower[j] = number(lower[j]);
                volume.upper[j] = number(upper[j]);
            }
            volume.blend_distance = number(member(entry, "blend_distance"));
            require(tc_baked_lighting_valid_volume_bounds(&volume), "invalid probe volume bounds or blend distance");
            require(!i || volumes[i - 1].grid.spacing <= g.spacing, "local grids must be ordered finest first");
            grids[i + 1] = {g.size_x, g.size_y, g.size_z * 4, integer(member(entry, "bsp_nodes"), 0, bsp_node_limit)};
        }
        termin::ProbeAtlasLayout layout{};
        require(termin::plan_probe_atlas({grids, count + 1}, atlas_limit, layout),
                "combined probe grids exceed the 4096 x 4096 atlas");
        for (uint32_t i = 0; i < count; ++i)
            read_samples(payload, entries.as_list()[i], volumes[i].grid, true, false, true);
    }

    struct Receiver {
        std::string_view uuid;
        uint32_t triangles;
    };

    std::vector<Receiver> receivers(const Json& objects, bool scaled) {
        require(objects.is_dict() && !objects.as_dict().empty(), "missing lightmap receivers");
        std::vector<Receiver> result;
        result.reserve(objects.as_dict().size());
        uint32_t remaining = triangle_limit;
        for (const auto& [uuid, object] : objects.as_dict()) {
            require(!uuid.empty() && uuid.find('\0') == std::string::npos, "invalid receiver UUID");
            const auto count = integer(member(object, "triangles"), 1, remaining);
            remaining -= count;
            const auto& sections = member(object, "sections");
            require(sections.is_list(), "missing receiver sections");
            int64_t previous = -1;
            uint32_t unassigned = count;
            for (const auto& section : sections.as_list()) {
                const auto& tuple = array(section, 3);
                const auto index = integer(tuple[0], 0, UINT32_MAX);
                require(index > previous, "unordered lightmap section indices");
                previous = index;
                integer(tuple[1], 0, UINT32_MAX);
                unassigned -= integer(tuple[2], 1, unassigned);
            }
            require(!unassigned, "inconsistent receiver triangle count");
            if (const auto* scale = object._get("lightmap_scale")) {
                require(scaled && number(*scale) >= 0, "invalid lightmap scale on static mesh");
                if (scale->as_numer() == 0)
                    continue;
            }
            result.push_back({uuid, count});
        }
        require(!result.empty(), "lightmap has no receiving meshes");
        // The serialized UV stream follows UUID order of the receivers only.
        std::sort(result.begin(), result.end(), [](const Receiver& a, const Receiver& b) { return a.uuid < b.uuid; });
        return result;
    }

    void read_lightmap(Payload& payload, const Json& root, tc_baked_lighting_file& file, bool scaled) {
        const auto& header = member(root, "lightmap");
        const auto& size = array(member(header, "size"), 2);
        auto& field = file.field;
        field.lightmap_width = integer(size[0], 1, atlas_limit);
        field.lightmap_height = integer(size[1], 1, atlas_limit);
        const uint32_t pixels = field.lightmap_width * field.lightmap_height;
        integer(member(header, "texels"), 1, pixels);

        const auto entries = receivers(member(root, "objects"), scaled);
        file.bindings = allocate<tc_lightmap_binding>(entries.size());
        uint32_t triangles = 0;
        for (const auto& [uuid, count] : entries) {
            triangles += count;
            auto& dst = file.bindings[file.binding_count++];
            dst = {};
            auto* name = allocate<char>(uuid.size() + 1);
            dst.entity_uuid = name;
            std::memcpy(name, uuid.data(), uuid.size());
            name[uuid.size()] = '\0';
            dst.corner_count = size_t(count) * 3;
            const size_t components = dst.corner_count * 2;
            auto* values = allocate<float>(components);
            dst.uvs = values;
            payload.read_words(values, components * sizeof(float));
            for (size_t i = 0; i < components; ++i) {
                require(values[i] >= 0 && values[i] <= 1, "lightmap UV outside [0,1]");
            }
        }
        integer(member(header, "charts"), 1, triangles);
        auto* lightmap = allocate<float>(size_t(pixels) * 4);
        field.lightmap = lightmap;
        read_half(payload, header, Channels::atlas, lightmap, size_t(pixels) * 4);
    }

    constexpr std::string_view magic = "TERMIN-LIGHTING ";
    constexpr size_t prefix_size = magic.size() + 2 + 32;
    constexpr size_t atlas_pixels = size_t(atlas_limit) * atlas_limit;
    constexpr size_t max_payload = atlas_pixels * (7 + 8) + triangle_limit * 24;
    constexpr size_t max_bsp_payload =
        max_payload + atlas_pixels / 4 * sizeof(uint32_t) + bsp_node_limit * sizeof(tc_probe_bsp_node);
    constexpr size_t max_file = prefix_size + header_limit + max_bsp_payload + max_bsp_payload / 100;

    bool same_file(std::ifstream& input, size_t size, const unsigned char* previous) {
        tc::Sha256 hash;
        std::array<uint8_t, 32768> buffer;
        while (size) {
            const size_t count = std::min(buffer.size(), size);
            input.read(reinterpret_cast<char*>(buffer.data()), count);
            require(bool(input), "cannot read lighting file");
            hash.update({buffer.data(), count});
            size -= count;
        }
        require(input.peek() == std::char_traits<char>::eof() && !input.bad(), "lighting file changed while reading");
        const auto digest = hash.digest();
        return std::equal(digest.begin(), digest.end(), previous);
    }

    void decode(std::ifstream& input, size_t length, tc_baked_lighting_file& file) {
        std::array<uint8_t, prefix_size> prefix;
        input.read(reinterpret_cast<char*>(prefix.data()), prefix.size());
        require(input && std::equal(magic.begin(), magic.end(), prefix.begin()) && prefix[magic.size() + 1] == '\n',
                "invalid lighting magic");
        const int version = prefix[magic.size()] - '0';
        require(version >= 1 && version <= 7, "unsupported lighting version");
        std::string line;
        char c;
        do {
            require(line.size() < header_limit && input.get(c), "missing or oversized lighting header");
            line.push_back(c);
        } while (c != '\n');

        const bool compressed = version >= 5;
        const bool bsp = version >= 6;
        const size_t limit = bsp ? max_bsp_payload : version >= 4 ? max_payload : atlas_pixels * (version == 1 ? 1 : 7);
        const size_t offset = prefix.size() + line.size();
        require(length >= offset && length - offset <= limit + (compressed ? limit / 100 : 0),
                "lighting payload exceeds format limits");

        const auto header = parse_header(line);
        const bool directional = version >= 3;
        // V2 stores both sky-only files and the old isotropic RGB representation.
        const bool rgb = version == 2 && integer(member(member(header, "settings"), "bounces"), 0, 4) != 0;
        auto& field = file.field;
        read_grid(header, field, directional);
        Payload payload(input, prefix, line, length - offset, compressed);
        read_samples(payload, header, field, directional, rgb, bsp);
        if (const auto* volumes = header._get("volumes")) {
            require(version >= 7, "local probe volumes require lighting version 7");
            read_volumes(payload, *volumes, field);
        }
        if (bsp ? header._get("lightmap") != nullptr : version >= 4)
            read_lightmap(payload, header, file, version >= 7);
        payload.finish(prefix.data() + magic.size() + 2, file.digest);
    }
} // namespace

bool tc_baked_lighting_valid_volume_bounds(const tc_probe_volume* volume) {
    const auto& grid = volume->grid;
    const uint32_t size[] = {grid.size_x, grid.size_y, grid.size_z};
    const double fade = volume->blend_distance;
    if (!std::isfinite(fade) || fade <= 0)
        return false;
    for (size_t i = 0; i < 3; ++i) {
        const double lo = volume->lower[i], hi = volume->upper[i];
        const double last = grid.origin[i] + double(grid.spacing) * (size[i] - 1.0);
        if (!std::isfinite(lo) || !std::isfinite(hi) || !(lo < hi) ||
            grid.origin[i] > lo - fade || last < hi + fade)
            return false;
    }
    return true;
}

bool tc_baked_lighting_valid_bsp(const tc_sky_visibility* field) {
    const uint32_t count = field->bsp_node_count;
    if (!field->bsp_roots)
        return !count && !field->bsp_nodes;
    if (!field->sh || count > bsp_node_limit || (count != 0) != (field->bsp_nodes != nullptr))
        return false;
    const uint32_t columns = atlas_limit / field->size_x;
    const uint32_t rows = (4 * field->size_z + columns - 1) / columns;
    if (3 * count > (atlas_limit - rows * field->size_y) * atlas_limit)
        return false;
    // Postorder makes validation linear even for shared subtrees. Leaves have depth zero.
    if (count) {
        std::unique_ptr<uint8_t[]> depths(new (std::nothrow) uint8_t[count + bsp_leaves]);
        if (!depths)
            return false;
        std::fill_n(depths.get(), bsp_leaves, 0);
        for (uint32_t i = 0; i < count; ++i) {
            const auto& node = field->bsp_nodes[i];
            for (float v : node.plane)
                if (!std::isfinite(v))
                    return false;
            const uint32_t ref = bsp_leaves + i;
            if (node.negative >= ref || node.positive >= ref)
                return false;
            depths[ref] = 1 + std::max(depths[node.negative], depths[node.positive]);
            if (depths[ref] > 16)
                return false;
        }
    }
    const auto* root = field->bsp_roots;
    for (uint32_t z = 0; z < field->size_z; ++z) {
        for (uint32_t y = 0; y < field->size_y; ++y) {
            for (uint32_t x = 0; x < field->size_x; ++x, ++root) {
                const bool unused = (field->size_x > 1 && x + 1 == field->size_x) ||
                                    (field->size_y > 1 && y + 1 == field->size_y) ||
                                    (field->size_z > 1 && z + 1 == field->size_z);
                if (*root >= bsp_leaves + count || (unused && *root != 255))
                    return false;
            }
        }
    }
    return true;
}

static void free_grid(const tc_sky_visibility& grid) {
    std::free(const_cast<uint8_t*>(grid.values));
    std::free(const_cast<float*>(grid.indirect));
    std::free(const_cast<float*>(grid.sh));
    std::free(const_cast<uint32_t*>(grid.bsp_roots));
    std::free(const_cast<tc_probe_bsp_node*>(grid.bsp_nodes));
}

void tc_baked_lighting_file_free(tc_baked_lighting_file* file) {
    if (!file)
        return;
    free_grid(file->field);
    for (uint32_t i = 0; i < file->field.volume_count; ++i)
        free_grid(file->field.volumes[i].grid);
    std::free(const_cast<tc_probe_volume*>(file->field.volumes));
    std::free(const_cast<float*>(file->field.lightmap));
    for (size_t i = 0; i < file->binding_count; ++i) {
        std::free(const_cast<char*>(file->bindings[i].entity_uuid));
        std::free(const_cast<float*>(file->bindings[i].uvs));
    }
    std::free(file->bindings);
    *file = {};
}

bool tc_baked_lighting_file_read(const char* path, tc_baked_lighting_file* out, const unsigned char* previous_digest) {
    if (out)
        *out = {};
    if (!out || !path || !*path) {
        tc_log_error("[baked_lighting] A file path and destination are required");
        return false;
    }
    try {
        const auto source = std::filesystem::path(reinterpret_cast<const char8_t*>(path));
        std::ifstream input(source, std::ios::binary | std::ios::ate);
        require(bool(input), "cannot open lighting file");
        const std::streamoff size = input.tellg();
        require(size > 0 && static_cast<uint64_t>(size) <= max_file, "invalid lighting file size");
        input.seekg(0);
        if (previous_digest) {
            if (same_file(input, static_cast<size_t>(size), previous_digest)) {
                return true;
            }
            // Decode from the same open stream. Recompute the on-disk digest
            // over the bytes actually decoded, even after an in-place rewrite.
            input.clear();
            input.seekg(0);
        }
        decode(input, static_cast<size_t>(size), *out);
        return true;
    } catch (const std::exception& error) {
        tc_log_error("[baked_lighting] Cannot read '%s': %s", path, error.what());
    } catch (...) {
        tc_log_error("[baked_lighting] Cannot read '%s': unknown decoder error", path);
    }
    tc_baked_lighting_file_free(out);
    return false;
}
