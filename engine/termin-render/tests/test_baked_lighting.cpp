#include <termin/render/baked_lighting.hpp>
#include <termin/render/lighting_pixels.hpp>

#include <core/tc_scene.h>
#include <core/tc_scene_render_state.h>
#include <tcbase/sha256.hpp>
#include <termin_scene/internal/tc_scene_extension_registry.h>
#include <zlib.h>

#include <array>
#include <barrier>
#include <bit>
#include <cassert>
#include <filesystem>
#include <fstream>
#include <limits>
#include <thread>
#include <vector>

using termin::BakedLighting;
using termin::BakedLightingRead;

namespace {
    BakedLighting make_field(uint8_t value) {
        tc_sky_visibility field{};
        field.values = &value;
        field.size_x = field.size_y = field.size_z = 1;
        field.spacing = 1;
        return BakedLighting::adopt(tc_baked_lighting_create(&field, nullptr, 0));
    }

    void ownership_and_epochs() {
        auto owner = make_field(37);
        const auto weak = owner.handle;
        tc_resource_record_info info{};
        assert(tc_baked_lighting_info(weak, &info) && info.owners == 1);
        auto version = owner.read();
        auto retained = version;
        const auto revision = version.field()->revision;
        {
            auto acquired = BakedLighting(weak);
            auto copy = acquired;
            auto moved = std::move(copy);
            assert(!copy.valid() && moved.valid());
            assert(tc_baked_lighting_info(weak, &info) && info.owners == 3);
            std::vector<BakedLighting> growth;
            for (int i = 0; i < 512; ++i)
                growth.push_back(make_field(99));
            assert(tc_baked_lighting_count() == 513);
            size_t visited = 0;
            tc_baked_lighting_inspect(
                [](const tc_resource_record_info* entry, void* user) {
                    assert(entry->resident && entry->version == 1);
                    assert(tc_baked_lighting_count() == 513); // Reentry must not deadlock.
                    ++*static_cast<size_t*>(user);
                },
                &visited);
            assert(visited == 513);
            assert(version.field()->values[0] == 37);
        }
        owner = {};
        assert(!BakedLighting(weak).valid() && tc_baked_lighting_count() == 0);
        auto other = make_field(90);
        assert(other.handle.index == weak.index && other.handle.generation != weak.generation);
        assert(!tc_baked_lighting_read(weak));
        tc_baked_lighting_shutdown();
        tc_baked_lighting_init();
        auto next = make_field(2);
        auto current = next.read();
        assert(!other.valid() && !BakedLighting(other.handle).valid());
        other = {};
        assert(next.valid() && current.field()->revision != revision);
        version = {};
        assert(retained.field()->values[0] == 37);
    }

    void write_file(const std::string& path, unsigned version, const std::string& payload) {
        tc::Sha256 hash;
        hash.update({reinterpret_cast<const uint8_t*>(payload.data()), payload.size()});
        const auto digest = hash.digest();
        std::ofstream out(path, std::ios::binary);
        out << "TERMIN-LIGHTING " << version << '\n';
        out.write(reinterpret_cast<const char*>(digest.data()), digest.size());
        if (version >= 5) {
            const auto begin = payload.find('\n') + 1;
            const auto size = static_cast<uLong>(payload.size() - begin);
            uLongf compressed = compressBound(size);
            std::vector<Bytef> bytes(compressed);
            const auto* data = reinterpret_cast<const Bytef*>(payload.data() + begin);
            const auto status = compress(bytes.data(), &compressed, data, size);
            assert(status == Z_OK);
            out.write(payload.data(), begin);
            out.write(reinterpret_cast<const char*>(bytes.data()), compressed);
        } else {
            out << payload;
        }
        out.close();
        assert(out);
    }

    void write_probes(const std::string& path, uint8_t sample) {
        std::string payload = R"({"grid":{"size":[1,1,1],"origin":[0,0,0],"spacing":1,"probes":1}})";
        payload.push_back('\n');
        payload.push_back(static_cast<char>(sample));
        write_file(path, 1, payload);
    }

    void append_word(std::string& bytes, uint32_t word) {
        for (int shift = 0; shift < 32; shift += 8)
            bytes.push_back(static_cast<char>(word >> shift));
    }

    void check_bsp(const std::string& path) {
        std::string bytes =
            R"({"grid":{"size":[2,2,2],"origin":[0,0,0],"spacing":1,"probes":8},"scale":[1,1,1],"bsp_nodes":1})";
        bytes += '\n';
        bytes.append(8 * (1 + 12 * 2), '\0');
        append_word(bytes, 256);
        for (int i = 1; i < 8; ++i)
            append_word(bytes, 255);
        for (float v : {1.f, 0.f, 0.f, -0.5f})
            append_word(bytes, std::bit_cast<uint32_t>(v));
        append_word(bytes, 0x55);
        append_word(bytes, 0xaa);
        auto load = [&] {
            write_file(path, 6, bytes);
            return BakedLighting::adopt(tc_baked_lighting_load_file(path.c_str(), nullptr));
        };
        auto owner = load();
        auto read = owner.read();
        assert(read && read.field()->bsp_node_count == 1 && !read.field()->lightmap);
        const auto& node = read.field()->bsp_nodes[0];
        assert(read.field()->bsp_roots[0] == 256 && node.plane[3] == -0.5f);
        assert(node.negative == 0x55 && node.positive == 0xaa);

        bytes.resize(bytes.size() - 4);
        assert(!load().valid()); // Truncated node with a matching checksum.
        append_word(bytes, 256);
        assert(!load().valid()); // Self-reference.
        auto current = owner.read();
        assert(current.get() == read.get());

        tc_sky_visibility field = *read.field();
        uint32_t roots[] = {271, 255, 255, 255, 255, 255, 255, 255};
        tc_probe_bsp_node nodes[17];
        for (uint32_t i = 0; i < 17; ++i)
            nodes[i] = {{1, 0, 0, -0.5f}, 255 + i, 0xaa};
        field.bsp_roots = roots;
        field.bsp_nodes = nodes;
        field.bsp_node_count = 16;
        auto create = [&] {
            return BakedLighting::adopt(tc_baked_lighting_create(&field, nullptr, 0));
        };
        auto copy = create().read();
        assert(copy);
        roots[0] = 272;
        assert(!create().valid()); // Out-of-range root.
        field.bsp_node_count = 17;
        assert(!create().valid()); // Too deep.
        field.bsp_node_count = 16;
        roots[0] = 271;
        roots[1] = 0;
        assert(!create().valid()); // Unused boundary.
        roots[1] = 255;
        nodes[0].plane[0] = std::numeric_limits<float>::infinity();
        assert(!create().valid());
        roots[0] = 0;
        assert(copy.field()->bsp_roots[0] == 271 && copy.field()->bsp_nodes[0].plane[0] == 1);
    }

    void check_local_grid(const std::string& path) {
        const std::string grid =
            R"("grid":{"size":[2,2,2],"origin":[0,0,0],"spacing":1,"probes":8},"scale":[1,1,1],"bsp_nodes":0)";
        const std::string local = "{" + grid +
            R"(,"bounds":{"min":[0.25,0.25,0.25],"max":[0.75,0.75,0.75]},"blend_distance":0.25})";
        const std::string header = "{" + grid + ",\"volumes\":[" + local + "]}\n";
        std::string payload;
        for (char sky : {char(11), char(92)}) {
            payload.append(8, sky);
            payload.append(8 * 12 * 2, '\0');
            for (int i = 0; i < 8; ++i)
                append_word(payload, 255);
        }
        auto load = [&](const std::string& data) {
            write_file(path, 7, data);
            return BakedLighting::adopt(tc_baked_lighting_load_file(path.c_str(), nullptr));
        };
        auto owner = load(header + payload);
        auto read = owner.read();
        assert(read && read.field()->volume_count == 1 && read.field()->values[0] == 11);
        const auto& volume = read.field()->volumes[0];
        assert(volume.grid.values[0] == 92 && volume.grid.bsp_roots[0] == 255);
        assert(volume.blend_distance == 0.25f && volume.upper[1] == 0.75f);
        assert(!load(header + payload.substr(0, payload.size() - 1)).valid());
        std::string bad = header;
        bad.replace(bad.find("0.75"), 4, "0.91");
        assert(!load(bad + payload).valid()); // transition extends past local grid
        const auto current = owner.read();
        assert(current.get() == read.get());

        auto field = *read.field();
        auto copy = BakedLighting::adopt(tc_baked_lighting_create(&field, nullptr, 0)).read();
        assert(copy && copy.field()->volumes != field.volumes);
        const auto& child = copy.field()->volumes[0].grid;
        assert(child.values != volume.grid.values && child.values[0] == 92);
        assert(child.bsp_roots != volume.grid.bsp_roots && child.sh != volume.grid.sh);
        auto invalid = volume;
        field.volumes = &invalid;
        invalid.grid.volume_count = 1;
        assert(!BakedLighting::adopt(tc_baked_lighting_create(&field, nullptr, 0)).valid());
        invalid = volume;
        invalid.blend_distance = 0;
        assert(!BakedLighting::adopt(tc_baked_lighting_create(&field, nullptr, 0)).valid());
        field.volume_count = TC_MAX_LIGHT_PROBE_VOLUMES + 1;
        assert(!BakedLighting::adopt(tc_baked_lighting_create(&field, nullptr, 0)).valid());

        termin::ProbeAtlasLayout layout{};
        assert(termin::plan_probe_atlas(*copy.field(), 8, layout));
        assert(layout.height * layout.width == 64 && layout.grids[1].first_row == 4);
        assert(!termin::plan_probe_atlas(*copy.field(), 7, layout));
        assert(!termin::prepare_lighting_pixels(copy.get(), 7, {}));
        assert(termin::prepare_lighting_pixels(copy.get(), 8, {}));
        const auto prepared = termin::prepared_lighting_pixels(copy.get(), 8);
        assert(prepared && prepared->sky.size() == 64 * 8 && prepared->sky_params.local.count == 1);
        assert(prepared->sky_params.local.volumes[0].first_row == 4);
    }

    void check_atlas(const std::string& path, unsigned version) {
        // JSON order is deliberately opposite to the UV stream's UUID order.
        std::string bytes =
            R"({"grid":{"size":[1,1,1],"origin":[-3,2,1],"spacing":0.5,"probes":1},"scale":[2,4,8],)"
            R"("lightmap":{"size":[1,1],"charts":2,"texels":1,"scale":[1,8,4,2]},)"
            R"("objects":{"z":{"triangles":1,"sections":[[3,0,1]]},"a":{"triangles":1,"sections":[[0,0,1]]}}})";
        if (version == 6)
            bytes.insert(1, R"("bsp_nodes":0,)");
        bytes += "\n@"; // One probe, 64/255 sky visibility. SH starts unaligned.
        auto half = [&](uint16_t bits) {
            bytes.push_back(static_cast<char>(bits));
            bytes.push_back(static_cast<char>(bits >> 8));
        };
        for (int i = 0; i < 12; ++i)
            half(i < 3 ? 0x3c00 : 0xbc00); // +1 DC, -1 directional
        if (version == 6)
            append_word(bytes, 255);
        for (float uv : {0.25f, 0.75f}) {
            for (int i = 0; i < 6; ++i)
                append_word(bytes, std::bit_cast<uint32_t>(uv));
        }
        for (int i = 0; i < 4; ++i)
            half(0x3800); // 0.5
        write_file(path, version, bytes);
        auto owner = BakedLighting::adopt(tc_baked_lighting_load_file(path.c_str(), nullptr));
        auto read = owner.read();
        assert(read);
        owner = {};
        const auto* field = read.field();
        assert(!field->bsp_node_count && !field->bsp_nodes);
        assert(version == 6 ? field->bsp_roots && field->bsp_roots[0] == 255 : !field->bsp_roots);
        assert(field->values[0] == 64 && field->spacing == 0.5f && field->origin[0] == -3);
        assert(field->sh[0] == 2 && field->sh[1] == 4 && field->sh[11] == -8);
        assert(field->lightmap[0] == 0.5f && field->lightmap[1] == 4 && field->lightmap[3] == 1);
        size_t count = 0;
        const auto* bindings = tc_baked_lighting_bindings(read.get(), &count);
        assert(count == 2 && std::string(bindings[0].entity_uuid) == "a");
        assert(bindings[0].uvs[0] == 0.25f && bindings[1].uvs[5] == 0.75f);
    }

    void shared_file() {
        char uuid[TC_UUID_SIZE];
        assert(tc_generate_uuid(uuid));
        const auto path = std::string(uuid) + ".scene.lighting";
        for (unsigned version : {4u, 5u, 6u})
            check_atlas(path, version);
        check_bsp(path);
        check_local_grid(path);
        write_probes(path, 42);
        std::array<BakedLighting, 4> owners;
        std::barrier start(static_cast<ptrdiff_t>(owners.size()));
        std::vector<std::thread> readers;
        for (auto& owner : owners) {
            readers.emplace_back([&owner, &start, &path] {
                start.arrive_and_wait();
                owner = BakedLighting::adopt(tc_baked_lighting_load_file(path.c_str(), nullptr));
            });
        }
        for (auto& reader : readers)
            reader.join();
        const auto h = owners[0].handle;
        tc_resource_record_info info{};
        assert(tc_baked_lighting_info(h, &info) && info.version == 1 && info.owners == owners.size());
        for (const auto& owner : owners)
            assert(tc_handle_eq(owner.handle, h));

        auto a = tc_scene_new_named("a");
        auto b = tc_scene_new_named("b");
        assert(tc_scene_set_baked_lighting(a, h));
        assert(tc_scene_set_baked_lighting(b, h));
        assert(tc_scene_get_sky_visibility(a) == tc_scene_get_sky_visibility(b));
        auto old = BakedLightingRead::adopt(tc_scene_baked_lighting_read(b));
        auto held = owners[0].read();
        assert(held.get() == old.get());

        std::barrier ready(2);
        std::thread writer([&] {
            ready.arrive_and_wait();
            write_probes(path, 97);
            auto replacement = BakedLighting::adopt(tc_baked_lighting_load_file(path.c_str(), nullptr));
            assert(tc_handle_eq(replacement.handle, h));
            ready.arrive_and_wait();
        });
        ready.arrive_and_wait();
        for (int i = 0; i < 256; ++i) {
            const auto view = owners[1].read();
            assert(view && (view.field()->values[0] == 42 || view.field()->values[0] == 97));
            assert(old.field()->values[0] == 42);
        }
        ready.arrive_and_wait();
        writer.join();
        assert(tc_baked_lighting_info(h, &info) && info.version == 2);
        assert(tc_scene_get_sky_visibility(a) == old.field());
        assert(tc_scene_set_baked_lighting(a, h));
        assert(tc_scene_get_sky_visibility(a)->values[0] == 97);
        assert(tc_scene_get_sky_visibility(b) == old.field());

        // The on-disk header still matches, but the bytes no longer do.
        std::ofstream(path, std::ios::binary | std::ios::app).put('x');
        assert(tc_handle_is_invalid(tc_baked_lighting_load_file(path.c_str(), nullptr)));
        assert(tc_baked_lighting_info(h, &info) && info.version == 2);
        assert(std::filesystem::remove(path));
        owners = {};
        tc_scene_free(a);
        tc_scene_free(b);
        assert(tc_baked_lighting_count() == 0);
        assert(old.field()->values[0] == 42);
    }
} // namespace

int main() {
    tc_scene_ext_registry_init();
    tc_scene_render_state_extension_init();
    ownership_and_epochs();
    assert(tc_baked_lighting_count() == 0);
    shared_file();
    tc_scene_pool_shutdown();
    tc_scene_ext_registry_shutdown();
    tc_baked_lighting_shutdown();
}
