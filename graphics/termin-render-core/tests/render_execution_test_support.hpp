#pragma once

#include "guard_main.h"

#include <termin/render/render_item_source.hpp>

namespace termin::test {

    class InMemoryRenderItemSource final : public termin::RenderItemSource {
    private:
        size_t item_count_ = 0;

    protected:
        const char* source_name() const noexcept override {
            return "InMemoryRenderItemSource";
        }

        bool collect_items(const termin::RenderItemSourceRequest& request,
                           termin::RenderItemCollection& output,
                           termin::RenderItemSnapshotCounters& counters) override {
            last_view = request.view;
            last_layer_mask = request.layer_mask;
            last_render_category_mask = request.render_category_mask;
            for (size_t item_index = 0; item_index < item_count_; ++item_index) {
                tc_render_item item{};
                item.kind = TC_RENDER_ITEM_KIND_MESH;
                item.source.domain_id = 77;
                item.source.object_id = item_index + 1;
                output.items.push_back(item);
            }
            counters.source_traversals = 1;
            counters.producers = 1;
            return true;
        }

    public:
        const termin::RenderViewState* last_view = nullptr;
        uint64_t last_layer_mask = 0;
        uint64_t last_render_category_mask = 0;

        explicit InMemoryRenderItemSource(size_t item_count)
            : item_count_(item_count) {}

        void set_item_count(size_t item_count) {
            item_count_ = item_count;
        }
    };

    inline void publish_empty_snapshot(termin::RenderItemSnapshot& snapshot) {
        InMemoryRenderItemSource source(0);
        REQUIRE(source.publish(snapshot, {}));
    }

} // namespace termin::test
