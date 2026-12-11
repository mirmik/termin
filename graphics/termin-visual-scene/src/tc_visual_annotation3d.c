#include "termin_visual_scene/tc_visual_annotation3d.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include <tcbase/tc_log.h>

typedef struct tc_annotation_item {
    tc_visual_item3d item;
    tc_visual_annotation3d* commands;
    size_t count;
    tc_visual_annotation_text3d* labels;
    size_t label_count;
    char* utf8;
} tc_annotation_item;

static void destroy_annotation(tc_visual_item3d* base) {
    tc_annotation_item* item = base->body;
    free(item->commands);
    free(item->labels);
    free(item->utf8);
    free(item);
}

static bool submit_geometry(
    const tc_annotation_item* item, size_t start, size_t end, tc_visual_item_paint_context3d* context) {
    if (start == end)
        return true;
    const tc_visual_annotation_packet3d packet = {item->commands + start, end - start};
    return tc_visual_item_paint_context3d_submit(context, TC_VISUAL_ANNOTATION_PROTOCOL_3D, &packet, sizeof(packet));
}

static bool paint_annotation(const tc_visual_item3d* base, tc_visual_item_paint_context3d* context) {
    const tc_annotation_item* item = base->body;
    size_t drawn_shapes = 0;
    for (size_t i = 0; i < item->label_count; ++i) {
        const tc_visual_annotation_text3d* label = &item->labels[i];
        if (!submit_geometry(item, drawn_shapes, label->before_shape, context))
            return false;
        drawn_shapes = label->before_shape;
        const tc_visual_annotation_text_packet3d packet = {*label, item->utf8 + label->utf8_offset};
        if (!tc_visual_item_paint_context3d_submit(
                context, TC_VISUAL_ANNOTATION_TEXT_PROTOCOL_3D, &packet, sizeof(packet)))
            return false;
    }
    return submit_geometry(item, drawn_shapes, item->count, context);
}

static const tc_visual_item3d_vtable annotation_vtable = {
    .type_name = "termin.visual.Annotation3D",
    .paint = paint_annotation,
};

tc_visual_item3d_handle tc_visual_annotation_item3d_create(tc_visual_scene3d_handle scene) {
    if (!tc_visual_scene3d_is_valid(scene)) {
        tc_log_error("Cannot create annotation item in an invalid visual scene");
        return tc_visual_item3d_handle_invalid();
    }
    tc_annotation_item* item = calloc(1, sizeof(*item));
    if (!item) {
        tc_log_error("Cannot allocate annotation item");
        return tc_visual_item3d_handle_invalid();
    }
    tc_visual_item3d_init_unowned(&item->item, &annotation_vtable, TC_LANGUAGE_C, item);
    return tc_visual_scene3d_adopt_item(scene, &item->item, destroy_annotation);
}

static bool positive_finite(float value) {
    return isfinite(value) && value > 0.0f;
}

static bool valid_annotation(const tc_visual_annotation3d* command) {
    int anchors;
    switch (command->kind) {
    case TC_VISUAL_ANNOTATION_LINE:
    case TC_VISUAL_ANNOTATION_ARROW:
        if (!positive_finite(command->width_dip) ||
            (command->kind == TC_VISUAL_ANNOTATION_ARROW && !positive_finite(command->head_dip)))
            return false;
        anchors = 2;
        break;
    case TC_VISUAL_ANNOTATION_DISC:
    case TC_VISUAL_ANNOTATION_RING:
        if (!positive_finite(command->radius_dip) ||
            (command->kind == TC_VISUAL_ANNOTATION_RING && !positive_finite(command->width_dip)))
            return false;
        anchors = 1;
        break;
    case TC_VISUAL_ANNOTATION_QUAD:
        anchors = 4;
        break;
    default:
        return false;
    }
    for (int i = 0; i < anchors; ++i) {
        for (int axis = 0; axis < 3; ++axis) {
            if (!isfinite(command->points[i][axis]))
                return false;
        }
    }
    return true;
}

bool tc_visual_annotation_item3d_set(tc_visual_scene3d_handle scene,
                                     tc_visual_item3d_handle handle,
                                     const tc_visual_annotation3d* commands,
                                     size_t count) {
    return tc_visual_annotation_item3d_set_with_text(scene, handle, commands, count, NULL, 0, NULL, 0);
}

bool tc_visual_annotation_item3d_set_with_text(tc_visual_scene3d_handle scene,
                                                tc_visual_item3d_handle handle,
                                                const tc_visual_annotation3d* commands,
                                                size_t count,
                                                const tc_visual_annotation_text3d* labels,
                                                size_t label_count,
                                                const char* utf8,
                                                size_t utf8_size) {
    tc_visual_item3d* base = tc_visual_scene3d_resolve_item(scene, handle);
    if (!base || base->vtable != &annotation_vtable || (!commands && count) ||
        (!labels && label_count) || (!utf8 && utf8_size) || count > SIZE_MAX / sizeof(*commands) ||
        label_count > SIZE_MAX / sizeof(*labels)) {
        tc_log_error("Cannot replace annotation batch: invalid item or command array");
        return false;
    }
    for (size_t i = 0; i < count; ++i) {
        if (!valid_annotation(&commands[i])) {
            tc_log_error("Invalid visual annotation at index %zu", i);
            return false;
        }
    }
    size_t previous = 0;
    for (size_t i = 0; i < label_count; ++i) {
        const tc_visual_annotation_text3d* label = &labels[i];
        if (label->before_shape < previous || label->before_shape > count ||
            label->utf8_offset > utf8_size || !label->utf8_length ||
            label->utf8_length > utf8_size - label->utf8_offset ||
            !positive_finite(label->font_size_dip) ||
            !isfinite(label->anchor[0]) || !isfinite(label->anchor[1]) || !isfinite(label->anchor[2]) ||
            !isfinite(label->offset_dip[0]) || !isfinite(label->offset_dip[1])) {
            tc_log_error("Invalid visual annotation label at index %zu", i);
            return false;
        }
        previous = label->before_shape;
    }

    tc_visual_annotation3d* geometry_copy = count ? malloc(count * sizeof(*commands)) : NULL;
    tc_visual_annotation_text3d* label_copy = label_count ? malloc(label_count * sizeof(*labels)) : NULL;
    char* text_copy = utf8_size ? malloc(utf8_size) : NULL;
    if ((count && !geometry_copy) || (label_count && !label_copy) || (utf8_size && !text_copy)) {
        tc_log_error("Cannot allocate annotation batch of %zu shapes and %zu labels", count, label_count);
        free(geometry_copy);
        free(label_copy);
        free(text_copy);
        return false;
    }
    if (count)
        memcpy(geometry_copy, commands, count * sizeof(*commands));
    if (label_count)
        memcpy(label_copy, labels, label_count * sizeof(*labels));
    if (utf8_size)
        memcpy(text_copy, utf8, utf8_size);

    tc_annotation_item* item = base->body;
    free(item->commands);
    free(item->labels);
    free(item->utf8);
    item->commands = geometry_copy;
    item->count = count;
    item->labels = label_copy;
    item->label_count = label_count;
    item->utf8 = text_copy;
    return true;
}
