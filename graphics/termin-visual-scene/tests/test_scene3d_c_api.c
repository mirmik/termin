#include <assert.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "termin_visual_scene/tc_visual_annotation3d.h"
#include "termin_visual_scene/tc_visual_scene3d.h"

typedef struct test_item3d {
    tc_visual_item3d item;
    int* deletes;
    double hit_distance;
    uint64_t hit_part;
} test_item3d;

static void delete_item(tc_visual_item3d* item) {
    test_item3d* value = (test_item3d*)item->body;
    *value->deletes += 1;
    free(value);
}

static bool
hit_item(const tc_visual_item3d* item, const tc_visual_hit_test_context3d* context, tc_visual_hit_candidate3d* out) {
    const test_item3d* value = (const test_item3d*)item->body;
    assert(context->world_ray.direction.x == 1.0);
    if (value->hit_distance <= 0.0)
        return false;
    out->distance = value->hit_distance;
    out->part = value->hit_part;
    return true;
}

static const tc_visual_item3d_vtable item_vtable = {
    .type_name = "termin.visual.test.CItem3D",
    .hit_test = hit_item,
};

static test_item3d* make_item(int* deletes) {
    test_item3d* result = (test_item3d*)calloc(1, sizeof(test_item3d));
    assert(result != NULL);
    result->deletes = deletes;
    tc_visual_item3d_init_unowned(&result->item, &item_vtable, TC_LANGUAGE_C, result);
    return result;
}

static bool begin_batch(const tc_visual_view3d* view, void* data) {
    (void)view;
    *(size_t*)data = 0;
    return true;
}

static bool collect_annotations(const tc_visual_draw_submission3d* submission, void* data) {
    assert(strcmp(submission->packet.protocol, TC_VISUAL_ANNOTATION_PROTOCOL_3D) == 0);
    assert(submission->packet.payload_size == sizeof(tc_visual_annotation_packet3d));
    const tc_visual_annotation_packet3d* batch = submission->packet.payload;
    assert(batch->count == 2);
    assert(batch->commands[0].kind == TC_VISUAL_ANNOTATION_ARROW);
    assert(batch->commands[0].head_dip == 8);
    assert(batch->commands[1].kind == TC_VISUAL_ANNOTATION_RING);
    assert(batch->commands[1].radius_dip == 6);
    *(size_t*)data += batch->count;
    return true;
}

static bool end_batch(void* data) {
    (void)data;
    return true;
}

static bool collect_mixed_annotations(const tc_visual_draw_submission3d* submission, void* data) {
    size_t index = (*(size_t*)data)++;
    if (index == 1) {
        assert(strcmp(submission->packet.protocol, TC_VISUAL_ANNOTATION_TEXT_PROTOCOL_3D) == 0);
        assert(submission->packet.payload_size == sizeof(tc_visual_annotation_text_packet3d));
        const tc_visual_annotation_text_packet3d* label = submission->packet.payload;
        assert(label->command.font_size_dip == 12);
        assert(label->command.offset_dip[0] == 8 && label->command.offset_dip[1] == -17);
        assert(label->command.utf8_length == 3 && memcmp(label->text, "P\xd0\xaf", 3) == 0);
    } else {
        assert(index == 0 || index == 2);
        assert(strcmp(submission->packet.protocol, TC_VISUAL_ANNOTATION_PROTOCOL_3D) == 0);
        const tc_visual_annotation_packet3d* batch = submission->packet.payload;
        assert(batch->count == 1);
        assert(batch->commands[0].kind == (index == 0 ? TC_VISUAL_ANNOTATION_ARROW : TC_VISUAL_ANNOTATION_RING));
    }
    return true;
}

static void abort_batch(void* data) {
    (void)data;
    assert(0 && "annotation batch aborted");
}

static void test_annotations(void) {
    tc_visual_scene3d_handle scene = tc_visual_scene3d_create();
    tc_visual_item3d_handle item = tc_visual_annotation_item3d_create(scene);
    assert(!tc_visual_item3d_handle_is_invalid(item));
    tc_visual_annotation3d commands[] = {
        {.kind = TC_VISUAL_ANNOTATION_ARROW, .width_dip = 2, .head_dip = 8},
        {.kind = TC_VISUAL_ANNOTATION_RING, .width_dip = 1.5f, .radius_dip = 6},
    };
    assert(tc_visual_annotation_item3d_set(scene, item, commands, 2));
    commands[1].radius_dip = NAN;
    assert(!tc_visual_annotation_item3d_set(scene, item, commands, 2));
    size_t count = 0;
    tc_visual_view3d view = {.viewport_width = 32, .viewport_height = 32};
    tc_visual_draw_sink3d sink = {begin_batch, collect_annotations, end_batch, abort_batch, &count};
    assert(tc_visual_scene3d_paint(scene, &view, &sink) && count == 2);

    commands[1].radius_dip = 6;
    char text[] = "P\xd0\xaf";
    tc_visual_annotation_text3d label = {
        .font_size_dip = 12, .offset_dip = {8, -17}, .before_shape = 1, .utf8_length = sizeof(text) - 1,
    };
    assert(tc_visual_annotation_item3d_set_with_text(scene, item, commands, 2, &label, 1, text, sizeof(text) - 1));
    memset(text, 0, sizeof(text));
    label.utf8_offset = 100;
    assert(!tc_visual_annotation_item3d_set_with_text(scene, item, commands, 2, &label, 1, text, sizeof(text) - 1));
    sink.submit = collect_mixed_annotations;
    assert(tc_visual_scene3d_paint(scene, &view, &sink) && count == 3);

    assert(tc_visual_annotation_item3d_set(scene, item, NULL, 0));
    assert(tc_visual_scene3d_paint(scene, &view, &sink) && count == 0);
    tc_visual_scene3d_destroy(scene);
    assert(!tc_visual_annotation_item3d_set(scene, item, NULL, 0));
}

int main(void) {
    test_annotations();
    int deletes = 0;
    tc_visual_scene3d_handle scene = tc_visual_scene3d_create();
    assert(tc_visual_scene3d_is_valid(scene));

    test_item3d* root = make_item(&deletes);
    test_item3d* first = make_item(&deletes);
    test_item3d* second = make_item(&deletes);
    tc_visual_item3d_handle root_handle = tc_visual_scene3d_adopt_item(scene, &root->item, delete_item);
    tc_visual_item3d_handle first_handle = tc_visual_scene3d_adopt_item(scene, &first->item, delete_item);
    tc_visual_item3d_handle second_handle = tc_visual_scene3d_adopt_item(scene, &second->item, delete_item);
    assert(!tc_visual_item3d_handle_is_invalid(root_handle));
    assert(tc_visual_item3d_set_parent_in_scene(scene, first_handle, root_handle, 0));
    assert(tc_visual_item3d_set_parent_in_scene(scene, second_handle, root_handle, 1));
    assert(tc_visual_item3d_set_parent_in_scene(scene, first_handle, root_handle, 2));
    assert(tc_visual_item3d_child_count_in_scene(scene, root_handle) == 2);
    assert(tc_visual_item3d_handle_eq(tc_visual_item3d_child_at_in_scene(scene, root_handle, 1), first_handle));

    root->hit_distance = 5.0;
    first->hit_distance = 2.0;
    first->hit_part = 42;
    second->hit_distance = 3.0;
    tc_visual_hit_result3d hit;
    assert(tc_visual_scene3d_hit_test(scene, (tc_ray3){.origin = {0.0, 0.0, 0.0}, .direction = {5.0, 0.0, 0.0}}, &hit));
    assert(tc_visual_item3d_handle_eq(hit.item, first_handle));
    assert(hit.distance == 2.0 && hit.part == 42 && hit.world_point.x == 2.0);

    tc_affine3d transform = tc_affine3d_translation(2.0, 3.0, 4.0);
    assert(tc_visual_item3d_set_local_transform(scene, first_handle, transform));
    tc_affine3d returned = tc_affine3d_identity();
    assert(tc_visual_item3d_get_local_transform(scene, first_handle, &returned));
    assert(returned.translation.x == 2.0);
    transform.translation.x = NAN;
    assert(!tc_visual_item3d_set_local_transform(scene, first_handle, transform));

    tc_visual_scene3d_handle foreign = tc_visual_scene3d_create();
    assert(!tc_visual_item3d_is_valid(foreign, first_handle));
    tc_visual_scene3d_destroy(foreign);

    assert(tc_visual_scene3d_destroy_item(scene, root_handle));
    assert(deletes == 3);
    assert(!tc_visual_item3d_is_valid(scene, first_handle));
    tc_visual_scene3d_destroy(scene);
    return 0;
}
