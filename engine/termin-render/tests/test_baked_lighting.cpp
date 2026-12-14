#include <termin/render/baked_lighting.hpp>

#include <core/tc_scene.h>
#include <core/tc_scene_render_state.h>
#include <tcbase/sha256.hpp>
#include <termin_scene/internal/tc_scene_extension_registry.h>

#include <array>
#include <barrier>
#include <bit>
#include <cassert>
#include <filesystem>
#include <fstream>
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
        out << payload;
        out.close();
        assert(out);
    }

    void write_probes(const std::string& path, uint8_t sample) {
        std::string payload = R"({"grid":{"size":[1,1,1],"origin":[0,0,0],"spacing":1,"probes":1}})";
        payload.push_back('\n');
        payload.push_back(static_cast<char>(sample));
        write_file(path, 1, payload);
    }

    void check_atlas(const std::string& path) {
        // JSON order is deliberately opposite to the UV stream's UUID order.
        std::string bytes =
            R"({"grid":{"size":[1,1,1],"origin":[-3,2,1],"spacing":0.5,"probes":1},"scale":[2,4,8],)"
            R"("lightmap":{"size":[1,1],"charts":2,"texels":1,"scale":[1,8,4,2]},)"
            R"("objects":{"z":{"triangles":1,"sections":[[3,0,1]]},"a":{"triangles":1,"sections":[[0,0,1]]}}})";
        bytes += "\n@"; // One probe, 64/255 sky visibility. SH starts unaligned.
        auto half = [&](uint16_t bits) {
            bytes.push_back(static_cast<char>(bits));
            bytes.push_back(static_cast<char>(bits >> 8));
        };
        for (int i = 0; i < 12; ++i)
            half(i < 3 ? 0x3c00 : 0xbc00); // +1 DC, -1 directional
        for (float uv : {0.25f, 0.75f}) {
            const auto bits = std::bit_cast<uint32_t>(uv);
            for (int i = 0; i < 6; ++i)
                for (int shift = 0; shift < 32; shift += 8)
                    bytes.push_back(static_cast<char>(bits >> shift));
        }
        for (int i = 0; i < 4; ++i)
            half(0x3800); // 0.5
        write_file(path, 4, bytes);
        auto owner = BakedLighting::adopt(tc_baked_lighting_load_file(path.c_str(), nullptr));
        auto read = owner.read();
        assert(read);
        owner = {};
        const auto* field = read.field();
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
        check_atlas(path);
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
