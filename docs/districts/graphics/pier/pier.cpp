#include <termin/render/render_item_source.hpp>
#include <iostream>

struct Harbor : termin::RenderItemSource {
    bool ready = true;

    const char* source_name() const noexcept override { return "Harbor"; }
    bool collect_items(const termin::RenderItemSourceRequest&,
                       termin::RenderItemCollection&,
                       termin::RenderItemSnapshotCounters& counters) override {
        ++counters.source_traversals;
        return ready;
    }
};

int main() {
    Harbor source;
    termin::RenderItemSnapshot view;
    for (bool ready : {true, false}) {
        source.ready = ready;
        const bool ok = source.publish(view, {.debug_name = "Pier"});
        std::cout << ok << ' ' << view.valid() << ' ' << view.item_count() << '\n';
    }
}
