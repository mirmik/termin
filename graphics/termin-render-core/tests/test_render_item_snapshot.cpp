#include <cassert>
#include <memory>
#include <type_traits>

#include <termin/render/render_item_source.hpp>

namespace {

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
    test_mesh_capture();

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
