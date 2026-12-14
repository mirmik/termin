#include <cassert>
#include <memory>
#include <type_traits>

#include <termin/render/render_item_source.hpp>

namespace {

    void test_source_snapshot_lifetime() {
        struct Probe {
            mutable unsigned releases = 0;
        } first, second;
        const auto release = +[](const void* data) { ++static_cast<const Probe*>(data)->releases; };
        using Read = termin::RenderItemCollection::SourceSnapshot;
        termin::RenderItemCollection source, destination;
        source.source_snapshot = Read{&first, release};
        destination.source_snapshot = Read{&second, release};
        destination = std::move(source);
        assert(second.releases == 1 && first.releases == 0);
        assert(destination.source_snapshot.get() == &first);
        destination.clear();
        destination.clear();
        assert(first.releases == 1 && second.releases == 1);
        assert(!destination.source_snapshot && !destination.source_snapshot.get_deleter());

        destination.source_snapshot = Read{nullptr, release};
        auto empty = std::move(destination);
        assert(!empty.source_snapshot && empty.source_snapshot.get_deleter() == release);
        empty.clear();
        assert(!empty.source_snapshot.get_deleter());
    }

    void test_mesh_capture() {
        tc_mesh_init();
        const auto h = tc_mesh_create("frame-mesh");
        const auto layout = tc_vertex_layout_pos();
        float vertices[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
        const uint32_t indices[3] = {0, 1, 2};
        assert(tc_mesh_set_data(h, vertices, 3, &layout, indices, 3, nullptr));
        termin::RenderItemCollection collection;
        auto producer = termin::TcMeshRead::read(h);
        assert(producer);
        tc_render_item first{};
        first.kind = TC_RENDER_ITEM_KIND_MESH;
        first.payload.mesh.mesh_handle = h;
        first.payload.mesh.geometry = producer.get();
        vertices[0] = 2;
        assert(tc_mesh_set_data(h, vertices, 3, &layout, indices, 3, nullptr));
        // The emitter still borrows v1 even when v2 is already current.
        assert(collection.retain_mesh(first.payload.mesh));
        collection.items.push_back(first);
        producer = {};
        tc_render_item second{};
        second.kind = TC_RENDER_ITEM_KIND_FOLIAGE_BATCH;
        second.payload.foliage_batch.prototype_mesh_handle = h;
        assert(collection.retain_mesh(second.payload.foliage_batch));
        collection.items.push_back(second);
        unsigned disposals = 0;
        const auto on_destroy = +[](tc_mesh_handle, uint32_t, void* data) {
            ++*static_cast<unsigned*>(data);
        };
        tc_mesh_registry_add_destroy_hook(on_destroy, &disposals);
        assert(tc_mesh_release(h));
        assert(!tc_mesh_is_valid(h));
        assert(disposals == 0);
        auto frame = std::move(collection);
        auto held = termin::read_render_item_mesh(frame.items[0].payload.mesh);
        assert(held && held->header.version == 1 && static_cast<const float*>(held->vertices)[0] == 1);
        assert(frame.items[1].payload.foliage_batch.geometry->header.version == 2);
        frame.clear();
        assert(disposals == 1);
        assert(static_cast<const float*>(held->vertices)[0] == 1);
        held = {};
        assert(disposals == 2);
        tc_mesh_registry_remove_destroy_hook(on_destroy, &disposals);
        tc_mesh_shutdown();
    }

    class MaterialSource final : public termin::RenderItemSource {
    public:
        tc_material_handle material;
        size_t index = 0;

        const char* source_name() const noexcept override { return "MaterialSource"; }
        bool collect_items(const termin::RenderItemSourceRequest&, termin::RenderItemCollection& collection,
                           termin::RenderItemSnapshotCounters&) override {
            tc_render_item item{};
            item.kind = TC_RENDER_ITEM_KIND_LINE_BATCH;
            item.material = material;
            item.material_phase_index = index;
            collection.items.push_back(item);
            return true;
        }
    };

    void test_material_capture() {
        tc_material_init();
        auto owner = termin::TcMaterial::create("source", "snapshot-material");
        auto edit = owner.edit();
        assert(edit.add_phase(tc_shader_handle_invalid(), "opaque", 0));
        auto* shadow = edit.add_phase(tc_shader_handle_invalid(), "shadow", 42);
        assert(shadow);
        const float strength = 3.5f;
        assert(tc_material_phase_set_uniform(shadow, "strength", TC_UNIFORM_FLOAT, &strength));
        assert(tc_material_phase_declare_texture_slot(shadow, "history"));
        assert(tc_material_set_texture_source(edit.get(), "history", "target", "Previous", "color"));
        assert(edit.commit());

        MaterialSource source;
        source.material = owner.handle;
        source.index = 1;
        termin::RenderItemSnapshot old_frame;
        assert(source.publish(old_frame, {}));
        assert(old_frame.storage().material_versions().size() == 1);
        auto producer = owner.read();
        const auto* old_phase = producer.get_phase(1);
        assert(old_frame.item(0)->material_phase == old_phase);
        assert(owner.set_uniform_float("strength", 4.5f));
        assert(tc_material_phase_find_uniform(old_frame.item(0)->material_phase, "strength")->data.f == 4.5f);

        auto replacement = termin::TcMaterial::create("new");
        auto next = replacement.edit();
        assert(next.add_phase(tc_shader_handle_invalid(), "transparent", 1));
        assert(next.commit());
        assert(owner.replace_content(replacement, owner.version()));
        assert(owner.set_uniform_float("strength", 6.0f));
        replacement = {};

        // An adapter emitting after replacement still owns the older version.
        termin::RenderItemCollection emitted;
        tc_render_item old_item{};
        old_item.material_phase = old_phase;
        assert(emitted.retain_material(old_item));
        assert(tc_material_handle_eq(old_item.material, owner.handle));
        assert(old_item.material_phase_index == 1);
        producer = {};
        tc_render_item new_item{};
        new_item.material = owner.handle;
        new_item.material_phase_index = 0;
        assert(emitted.retain_material(new_item));
        assert(new_item.material_phase->phase == TC_PHASE_TRANSPARENT);
        assert(emitted.material_versions().size() == 2);
        emitted.clear();

        source.index = 0;
        termin::RenderItemSnapshot new_frame;
        assert(source.publish(new_frame, {}));
        assert(new_frame.phase_item_indices(TC_PHASE_TRANSPARENT).size() == 1);
        assert(new_frame.phase_item_indices(TC_PHASE_SHADOW).empty());
        assert(tc_material_unpublish(owner.handle));
        owner = {};
        assert(!tc_material_is_valid(source.material));
        auto reused = termin::TcMaterial::create("reused", "snapshot-material");
        assert(reused.handle.index == source.material.index);
        assert(reused.handle.generation != source.material.generation);
        assert(old_frame.phase_item_indices(TC_PHASE_SHADOW).size() == 1);
        assert(termin::render_item_matches_phase(*old_frame.item(0), TC_PHASE_SHADOW));
        assert(old_phase->priority == 42 && old_phase->owner_phase_index == 1);
        assert(tc_material_phase_find_uniform(old_phase, "strength")->data.f == 4.5f);
        const auto* binding = tc_material_find_texture_source(old_phase->owner_version, "history");
        assert(binding && std::string(binding->source_name) == "Previous");
        assert(new_frame.item(0)->material_phase->priority == 1);
        new_frame.invalidate_keep_capacity();
        old_frame.invalidate_keep_capacity();
        reused = {};
        assert(tc_material_count() == 0);
        tc_material_shutdown();
    }

    void test_shader_capture() {
        tc_shader_init();
        tc_material_init();
        {
            termin::TcShaderCreateInfo info;
            info.sources.fragment = "void main() { /* first */ }";
            info.language = TC_SHADER_LANGUAGE_GLSL;
            info.uuid = "snapshot-shader";
            auto shader = termin::TcShader::from_sources(info);
            auto owner = termin::TcMaterial::create("source", "snapshot-shader-material");
            auto edit = owner.edit();
            assert(edit.add_phase(shader.handle, "opaque", 0));
            assert(edit.commit());

            termin::RenderItemCollection frame;
            tc_render_item first{};
            first.material = owner.handle;
            assert(frame.retain_material(first));
            assert(first.material_shader && first.material_shader->version == shader.version());
            assert(shader.set_sources("", "void main() { /* replacement */ }"));

            tc_render_item second{};
            second.material = owner.handle;
            assert(frame.retain_material(second));
            assert(first.material_phase == second.material_phase);
            assert(second.material_shader && second.material_shader->version == shader.version());
            assert(first.material_shader != second.material_shader);
            for (int i = 0; i < 128; ++i) {
                tc_render_item emitted = i % 2 ? first : second;
                assert(frame.retain_material(emitted));
            }
            assert(frame.shader_versions().size() == 2);

            termin::RenderItemCollection delayed;
            assert(delayed.retain_material(first));
            frame.clear();
            assert(frame.shader_versions().empty());
            assert(tc_shader_unpublish(shader.handle));
            shader = {};
            owner = {};
            assert(std::string(first.material_shader->fragment_source) == info.sources.fragment);
            assert(delayed.shader_versions().size() == 1);
        }
        tc_material_shutdown();
        tc_shader_shutdown();
    }

    void test_texture_capture() {
        tc_texture_init();
        tc_material_init();
        {
            auto texture = termin::TcTexture::adopt(tc_texture_create("snapshot-texture"));
            const auto handle = texture.handle;
            auto material = termin::TcMaterial::create("source", "snapshot-texture-material");
            auto edit = material.edit();
            auto* phase = edit.add_phase(tc_shader_handle_invalid(), "opaque", 0);
            assert(phase && tc_material_phase_set_texture(phase, "first", handle));
            assert(tc_material_phase_set_texture(phase, "second", handle));
            assert(edit.commit());

            termin::RenderItemCollection collection;
            for (uint8_t i = 0; i < 37; ++i) {
                assert(texture.set_data({&i, 1, 1, 1, 1}));
                tc_render_item item{};
                item.material = material.handle;
                assert(collection.retain_material(item));
                const auto* slots = item.material_textures;
                assert(slots && slots->slots[0] == slots->slots[1]);
                tc_render_item duplicate{};
                duplicate.material = material.handle;
                assert(collection.retain_material(duplicate));
                assert(duplicate.material_textures == slots);
                collection.items.push_back(item);
            }
            assert(collection.texture_versions().size() == 37);
            auto moved = std::move(collection);
            assert(tc_texture_unpublish(handle));
            texture = {};
            material = {};
            termin::RenderItemCollection delayed;
            for (size_t i = 0; i < moved.items.size(); ++i) {
                tc_render_item item = moved.items[i];
                assert(delayed.retain_material(item));
                delayed.items.push_back(item);
            }
            moved.clear();
            for (size_t i = 0; i < delayed.items.size(); ++i) {
                const auto* texture = delayed.items[i].material_textures->slots[0];
                assert(*static_cast<const uint8_t*>(texture->data) == i);
            }
            delayed.clear();
            assert(!tc_texture_is_valid(handle));
            assert(delayed.texture_versions().empty());
        }
        tc_material_shutdown();
        tc_texture_shutdown();
    }

    void test_material_batch_retention() {
        tc_material_init();
        {
            // Alternating draws exercise the table beyond its initial capacity.
            // One pin per distinct publication even across moves and warm reuse.
            std::vector<termin::TcMaterialRead> versions;
            for (int i = 0; i < 37; ++i) {
                auto material = termin::TcMaterial::create("batch");
                auto edit = material.edit();
                assert(edit.add_phase(tc_shader_handle_invalid(), "opaque", i));
                assert(edit.add_phase(tc_shader_handle_invalid(), "shadow", i));
                assert(edit.commit());
                versions.push_back(material.read());
            }
            termin::RenderItemCollection batch;
            size_t capacity = 0;
            for (int frame = 0; frame < 2; ++frame) {
                for (int i = 0; i < 8192; ++i) {
                    tc_render_item item{};
                    item.material_phase = versions[i % versions.size()].get_phase(i % 2);
                    assert(batch.retain_material(item));
                    batch.items.push_back(item);
                }
                assert(batch.material_versions().size() == versions.size());
                if (frame == 0)
                    capacity = batch.material_versions().capacity();
                assert(batch.material_versions().capacity() == capacity);
                assert(batch.items.back().material_phase->priority == 8191 % 37);
                batch.clear();
                assert(batch.material_versions().empty());
            }
        }
        tc_material_shutdown();
    }

    class SnapshotTestSource final : public termin::RenderItemSource {
    private:
        tc_material_phase phase_{};

    protected:
        const char* source_name() const noexcept override {
            return "SnapshotTestSource";
        }

        bool collect_items(const termin::RenderItemSourceRequest&,
                           termin::RenderItemCollection& collection,
                           termin::RenderItemSnapshotCounters& counters) override {
            tc_render_item item{};
            item.kind = TC_RENDER_ITEM_KIND_MESH;
            item.source.domain_id = 77;
            item.source.namespace_id = 12;
            item.source.object_id = 34;
            item.source.generation = 5;
            item.source.subobject_id = 6;
            auto payload = std::make_shared<const int>(42);
            last_payload = payload;
            item.source.adapter_data =
                reinterpret_cast<uintptr_t>(collection.retain_adapter_payload(std::move(payload)));
            item.material_phase = &phase_;
            collection.items.push_back(item);

            counters.source_traversals = 1;
            counters.producers = 1;
            return true;
        }

    public:
        std::weak_ptr<const int> last_payload;

        SnapshotTestSource() {
            phase_.phase = TC_PHASE_EDITOR_DEBUG;
        }
    };

} // namespace

int main() {
    static_assert(std::is_standard_layout_v<tc_render_item_source>);
    test_source_snapshot_lifetime();
    test_mesh_capture();
    test_material_capture();
    test_shader_capture();
    test_texture_capture();
    test_material_batch_retention();

    SnapshotTestSource source;
    termin::RenderItemSnapshot snapshot;
    assert(source.publish(snapshot, {}));

    assert(snapshot.valid());
    assert(snapshot.item_count() == 1);
    assert(snapshot.item(0)->source.domain_id == 77);
    assert(snapshot.item(0)->source.generation == 5);
    const auto* payload = reinterpret_cast<const int*>(snapshot.item(0)->source.adapter_data);
    assert(payload != nullptr);
    assert(*payload == 42);
    assert(!source.last_payload.expired());
    assert(snapshot.storage().adapter_payloads.size() == 1);
    const size_t adapter_payload_capacity = snapshot.storage().adapter_payloads.capacity();
    const auto routed = snapshot.phase_item_indices(TC_PHASE_EDITOR_DEBUG);
    assert(routed.size() == 1);
    assert(routed[0] == 0);

    snapshot.invalidate_keep_capacity();
    assert(!snapshot.valid());
    assert(snapshot.item_count() == 0);
    assert(source.last_payload.expired());
    assert(snapshot.storage().adapter_payloads.empty());
    assert(snapshot.storage().adapter_payloads.capacity() == adapter_payload_capacity);
    return 0;
}
