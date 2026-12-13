#include <tgfx/resources/tc_mesh_registry.h>

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>

// "Ship" serves as a short UUID in this isolated registry.
static void report(const char *action, tc_mesh_handle first) {
    const tc_mesh_handle hit = tc_mesh_find("Ship");
    const tc_mesh *a = tc_mesh_is_valid(first) ? tc_mesh_get(first) : NULL;
    printf("%-12s count=%zu UUID=", action, tc_mesh_count());
    if (tc_mesh_is_valid(hit))
        printf("(%" PRIu32 ", %" PRIu32 ")", hit.index, hit.generation);
    else
        printf("-");
    if (a)
        printf(" A=(%" PRIu32 ", %" PRIu32 ") version=%" PRIu32 " loaded=%d refs=%" PRIu32 "\n",
               first.index, first.generation, a->header.version,
               a->header.is_loaded, a->header.ref_count);
    else
        printf(" A=-\n");
}

static bool publish_twice(void) {
    const tc_mesh_handle a = tc_mesh_declare("Ship", "Ship");
    if (!tc_mesh_is_valid(a))
        return false;
    tc_mesh_add_ref(tc_mesh_get(a));
    report("declare A", a);

    const uint32_t indices[] = {0, 1, 2};
    const tc_vertex_layout layout = tc_vertex_layout_pos();
    float vertices[] = {0, 0, 0, 1, 0, 0, 0, 1, 0};
    for (int n = 1; n <= 2; ++n) {
        vertices[3] = (float)n;
        if (!tc_mesh_set_data(tc_mesh_get(a), vertices, 3, &layout, indices, 3, "Ship"))
            return false;
        report("set_data A", a);
    }

    if (!tc_mesh_unpublish(a) || tc_mesh_is_valid(tc_mesh_find("Ship")))
        return false;
    report("unpublish A", a);
    const tc_mesh_handle b = tc_mesh_declare("Ship", "Ship");
    if (!tc_mesh_is_valid(b) || tc_handle_eq(a, b) || !tc_mesh_is_loaded(a))
        return false;
    tc_mesh_add_ref(tc_mesh_get(b));
    report("declare B", a);

    if (!tc_mesh_release(tc_mesh_get(a)))
        return false;
    report("release A", a);
    if (tc_mesh_is_valid(a) || !tc_handle_eq(b, tc_mesh_find("Ship")))
        return false;
    if (!tc_mesh_release(tc_mesh_get(b)))
        return false;
    report("release B", a);
    return tc_mesh_count() == 0;
}

int main(void) {
    tc_mesh_init();
    const bool ok = publish_twice();
    tc_mesh_shutdown();
    if (!ok) {
        fputs("Unexpected mesh registry state\n", stderr);
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}
