#include <cassert>
#include <chrono>
#include <cstdio>

#include "termin_visual_scene/scene2d.hpp"

namespace {

    struct Payload {
        tc_graphic_item item{};
        int value = 0;
        int* deletes = nullptr;
        int* destroys = nullptr;
    };

    void on_destroy(tc_graphic_item* item, tc_visual_scene* scene) {
        auto* payload = static_cast<Payload*>(item->body);
        assert(payload);
        assert(scene);
        assert(item->scene == nullptr);
        assert(tc_graphic_item_handle_is_invalid(item->handle));
        ++*payload->destroys;
    }

    const tc_graphic_item_vtable kPayloadVtable{
        .type_name = "termin.visual.test.Payload",
        .local_bounds = nullptr,
        .hit_test = nullptr,
        .paint = nullptr,
        .composition_clip = nullptr,
        .on_destroy = on_destroy,
    };

    void delete_payload(tc_graphic_item* item) {
        auto* payload = static_cast<Payload*>(item->body);
        ++*payload->deletes;
        delete payload;
    }

    Payload* make_payload(int value, int& deletes, int& destroys) {
        auto* result = new Payload{};
        result->value = value;
        result->deletes = &deletes;
        result->destroys = &destroys;
        tc_graphic_item_init_unowned(&result->item, &kPayloadVtable, TC_LANGUAGE_CXX, result);
        return result;
    }

    void check_enumeration(size_t capacity, size_t count) {
        int deletes = 0;
        int destroys = 0;
        termin::visual::TcVisualScene scene{tc_visual_scene_create()};
        const auto add = [&] {
            auto handle = scene.adopt(&make_payload(0, deletes, destroys)->item, delete_payload);
            assert(handle);
            return *handle;
        };
        std::vector<tc_graphic_item_handle> expected;
        for (size_t i = 0; i < capacity; ++i) {
            const auto handle = add();
            expected.push_back(handle);
        }
        for (size_t i = 0; i < capacity - count; ++i)
            assert(scene.destroy(expected[i]));
        expected.erase(expected.begin(), expected.begin() + (capacity - count));
        for (const size_t index : {count - 1, count / 2, size_t{0}}) {
            const auto old = expected[index];
            assert(scene.destroy(old));
            expected.erase(expected.begin() + index);
            expected.push_back(add());
            assert(expected.back().index == old.index && expected.back().generation != old.generation);
            assert(!scene.contains(old));
        }
        auto* replacement = make_payload(1, deletes, destroys);
        assert(scene.replace(expected[0], &replacement->item, delete_payload));
        tc_graphic_item* first = nullptr;
        assert(tc_visual_scene_copy_items(scene.handle(), &first, 1) == count);
        assert(first == &replacement->item);
        assert(tc_visual_scene_copy_item_handles(scene.handle(), nullptr, 0) == count);
        std::vector<tc_graphic_item_handle> handles(count);
        std::vector<tc_graphic_item*> items(count);
        constexpr int repeats = 16;
        const auto start = std::chrono::steady_clock::now();
        for (int i = 0; i < repeats; ++i) {
            assert(tc_visual_scene_copy_items(scene.handle(), items.data(), count) == count);
            assert(tc_visual_scene_copy_item_handles(scene.handle(), handles.data(), count) == count);
        }
        const auto elapsed = std::chrono::steady_clock::now() - start;
        std::printf("VisualScene2D: %zu of %zu live, both copies %.2f us\n", count, capacity,
                    std::chrono::duration<double, std::micro>(elapsed).count() / repeats);
        for (size_t i = 0; i < count; ++i) {
            assert(items[i] == scene.resolve(expected[i]));
            assert(items[i] == scene.resolve(handles[i]));
        }
        const auto revision = tc_visual_scene_order_revision(scene.handle());
        scene.clear();
        assert(tc_visual_scene_order_revision(scene.handle()) != revision);
        assert(scene.items().empty());
        assert(deletes == static_cast<int>(capacity) + 4 && destroys == deletes);
        tc_visual_scene_destroy(scene.handle());
    }

} // namespace

int main() {
    using termin::visual::TcVisualScene;

    for (size_t count : {128, 256, 512, 1024, 2048})
        check_enumeration(count, count);
    check_enumeration(16384, 128);

    int deletes = 0;
    int destroys = 0;
    const auto scene_handle = tc_visual_scene_create();
    TcVisualScene scene{scene_handle};

    auto* root = make_payload(1, deletes, destroys);
    const auto root_result = scene.adopt(&root->item, delete_payload);
    assert(root_result);
    const auto root_handle = *root_result;
    auto* child = make_payload(2, deletes, destroys);
    const auto child_result = scene.adopt(&child->item, delete_payload);
    assert(child_result);
    const auto child_handle = *child_result;
    auto* grandchild = make_payload(3, deletes, destroys);
    const auto grandchild_result = scene.adopt(&grandchild->item, delete_payload);
    assert(grandchild_result);
    const auto grandchild_handle = *grandchild_result;
    assert(!tc_graphic_item_handle_is_invalid(root_handle));
    assert(scene.size() == 3);

    assert(tc_graphic_item_append_child(&root->item, &child->item));
    assert(tc_graphic_item_append_child(&child->item, &grandchild->item));
    assert(root->item.child_count == 1);
    assert(child->item.parent == &root->item);
    assert(grandchild->item.parent == &child->item);

    child->item.local_transform = tc_affine2f_translation(12.0f, -3.0f);
    child->item.visible = false;
    child->item.opacity = 0.5f;
    child->item.z_order = 17;

    auto* replacement = make_payload(20, deletes, destroys);
    assert(scene.replace(child_handle, &replacement->item, delete_payload));
    assert(deletes == 1);
    assert(destroys == 1);
    assert(scene.resolve(child_handle) == &replacement->item);
    assert(replacement->item.parent == &root->item);
    assert(replacement->item.child_count == 1);
    assert(replacement->item.children[0] == &grandchild->item);
    assert(grandchild->item.parent == &replacement->item);
    assert(replacement->item.local_transform.tx == 12.0f);
    assert(!replacement->item.visible);
    assert(replacement->item.opacity == 0.5f);
    assert(replacement->item.z_order == 17);

    assert(scene.destroy(child_handle));
    assert(deletes == 3);
    assert(destroys == 3);
    assert(scene.resolve(child_handle) == nullptr);
    assert(scene.resolve(grandchild_handle) == nullptr);
    assert(root->item.child_count == 0);

    auto* reused = make_payload(4, deletes, destroys);
    const auto reused_result = scene.adopt(&reused->item, delete_payload);
    assert(reused_result);
    const auto reused_handle = *reused_result;
    assert(scene.resolve(child_handle) == nullptr);
    if (reused_handle.index == child_handle.index) {
        assert(reused_handle.generation != child_handle.generation);
    }

    const auto foreign_handle = tc_visual_scene_create();
    TcVisualScene foreign{foreign_handle};
    auto* foreign_item = make_payload(5, deletes, destroys);
    foreign.adopt(&foreign_item->item, delete_payload);
    assert(!tc_graphic_item_append_child(&root->item, &foreign_item->item));

    scene.clear();
    foreign.clear();
    assert(deletes == 6);
    assert(destroys == 6);
    tc_visual_scene_destroy(foreign_handle);
    tc_visual_scene_destroy(scene_handle);
}
