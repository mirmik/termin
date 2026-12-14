#include <tgfx/resources/tc_mesh_registry.h>

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>

// "Ship" serves as a short UUID in this isolated registry.
static void report(const char *action, tc_mesh_handle first) {
    const tc_mesh_handle hit = tc_mesh_find("Ship");
    tc_mesh_info info;
    const tc_mesh_info *a = tc_mesh_get_info(first, &info) ? &info : NULL;
    printf("%-12s count=%zu UUID=", action, tc_mesh_count());
    if (tc_mesh_is_valid(hit))
        printf("(%" PRIu32 ", %" PRIu32 ")", hit.index, hit.generation);
    else
        printf("-");
    if (a)
        printf(" A=(%" PRIu32 ", %" PRIu32 ") version=%" PRIu32 " loaded=%d refs=%" PRIu32 "\n",
               first.index, first.generation, a->version,
               a->is_loaded, a->ref_count);
    else
        printf(" A=-\n");
}

static bool publish_twice(void) {
    const tc_mesh_handle a = tc_mesh_declare("Ship", "Ship");
    if (!tc_mesh_is_valid(a))
        return false;
    report("declare A", a);

    const uint32_t indices[] = {0, 1, 2};
    const tc_vertex_layout layout = tc_vertex_layout_pos();
    float vertices[] = {0, 0, 0, 1, 0, 0, 0, 1, 0};
    const tc_mesh *held = NULL;
    for (int n = 1; n <= 2; ++n) {
        vertices[3] = (float)n;
        if (!tc_mesh_set_data(a, vertices, 3, &layout, indices, 3, "Ship"))
            return false;
        if (n == 1)
            held = tc_mesh_read(a);
        report("set_data A", a);
    }

    if (!tc_mesh_unpublish(a) || tc_mesh_is_valid(tc_mesh_find("Ship")))
        return false;
    report("unpublish A", a);
    const tc_mesh_handle b = tc_mesh_declare("Ship", "Ship");
    if (!tc_mesh_is_valid(b) || tc_handle_eq(a, b) || !tc_mesh_is_loaded(a))
        return false;
    report("declare B", a);

    if (!tc_mesh_release(a))
        return false;
    report("release A", a);
    bool retained = held && ((const float*)held->vertices)[3] == 1;
    tc_mesh_read_release(held);
    if (!retained)
        return false;
    if (tc_mesh_is_valid(a) || !tc_handle_eq(b, tc_mesh_find("Ship")))
        return false;
    if (!tc_mesh_release(b))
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
